#include "kauf_hlw8012.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <cmath>

namespace esphome::kauf_hlw8012 {

ESPHOME_LOG_TAG(TAG, "kauf_hlw8012");

// Highest real CF/CF1 frequency on PLF10/PLF12 at 15 A is ~1.3 kHz (~770 us period).  Anything
// closer together than this is noise/ringing, not a real pulse.
static const uint32_t MIN_EDGE_GAP_US = 150;

#ifdef USE_KAUF_HLW8012_DEBUG
static const uint32_t DIAG_INTERVAL_MS = 10000;
#endif


///////////////////////
// ISR / edge store  //
///////////////////////

void IRAM_ATTR Kauf_HLWSensorStore::gpio_intr(Kauf_HLWSensorStore *arg) {
  const uint32_t now = micros();
  if ((now - arg->last_rise_) < MIN_EDGE_GAP_US) {
#ifdef USE_KAUF_HLW8012_DEBUG
    arg->glitches_ = arg->glitches_ + 1;
#endif
    return;
  }
  arg->last_rise_ = now;
  if (arg->count_ == arg->mark_count_)
    arg->next_rise_ = now;
  arg->count_ = arg->count_ + 1;
}

void Kauf_HLWSensorStore::setup(InternalGPIOPin *pin) {
  pin->setup();
  this->pin_ = pin->to_isr();
  this->last_rise_ = micros();
  pin->attach_interrupt(&Kauf_HLWSensorStore::gpio_intr, this, gpio::INTERRUPT_RISING_EDGE);
}

Kauf_HLWSensorStore::Snapshot Kauf_HLWSensorStore::snapshot(bool mark) {
  Snapshot s;
  InterruptLock lock;
  s.count = this->count_;
  s.last_rise = this->last_rise_;
  s.next_rise = this->next_rise_;
#ifdef USE_KAUF_HLW8012_DEBUG
  s.glitches = this->glitches_;
#endif
  s.now = micros();
  if (mark)
    this->mark_count_ = s.count;
  return s;
}


////////////////////
// setup / config //
////////////////////

// valid for HLW8012 and CSE7759
static const uint32_t HLW8012_CLOCK_FREQUENCY = 3579000;

void Kauf_HLW8012Component::setup() {
  float reference_voltage = 0;
  this->sel_pin_->setup();
  this->sel_pin_->digital_write(this->current_mode_);
  this->cf1_mode_start_us_ = micros();
  this->cf_store_.setup(this->cf_pin_);
  this->cf1_store_.setup(this->cf1_pin_);
  // the first Average Power interval starts here (the Power window starts at the first update(), see there)
  const auto s = this->cf_store_.snapshot();
  this->avg_ref_count_ = s.count;
  this->avg_ref_us_ = s.now;

  // Initialize multipliers
  if (this->sensor_model_ == HLW8012_SENSOR_MODEL_BL0937) {
    reference_voltage = 1.218f;
    this->power_multiplier_ =
        reference_voltage * reference_voltage * this->voltage_divider_ / this->current_resistor_ / 1721506.0f;
    this->current_multiplier_ = reference_voltage / this->current_resistor_ / 94638.0f;
    this->voltage_multiplier_ = reference_voltage * this->voltage_divider_ / 15397.0f;
  } else {
    // HLW8012 and CSE7759 have same reference specs
    reference_voltage = 2.43f;
    this->power_multiplier_ = reference_voltage * reference_voltage * this->voltage_divider_ / this->current_resistor_ *
                              64.0f / 24.0f / HLW8012_CLOCK_FREQUENCY;
    this->current_multiplier_ = reference_voltage / this->current_resistor_ * 512.0f / 24.0f / HLW8012_CLOCK_FREQUENCY;
    this->voltage_multiplier_ = reference_voltage * this->voltage_divider_ * 256.0f / HLW8012_CLOCK_FREQUENCY;
  }
}

void Kauf_HLW8012Component::dump_config() {
  ESP_LOGCONFIG(TAG, "Kauf HLW8012:");
  LOG_PIN(" SEL: ", this->sel_pin_);
  LOG_PIN("  CF: ", this->cf_pin_);
  LOG_PIN(" CF1: ", this->cf1_pin_);
  LOG_UPDATE_INTERVAL(this);
  ESP_LOGCONFIG(TAG,
                "  Sample interval: %u ms\n"
                "  Confirm: %u samples / %u ms / %.0f%%\n"
                "  CF1 settle: %u ms\n"
                "  Timeout: %u ms",
                (unsigned) (this->sample_interval_us_ / 1000), this->confirm_samples_, (unsigned) this->confirm_ms_,
                this->confirm_tol_ * 100.0f, (unsigned) (this->cf1_settle_us_ / 1000),
                (unsigned) (this->timeout_us_ / 1000));
#ifdef USE_KAUF_HLW8012_DEBUG
  ESP_LOGCONFIG(TAG, "  Debug logging: compiled in");
#endif
  LOG_SENSOR("  ", "Voltage", this->voltage_sensor_);
  LOG_SENSOR("  ", "Current", this->current_sensor_);
  LOG_SENSOR("  ", "Power", this->power_sensor_);
  LOG_SENSOR("  ", "Average Power", this->average_power_sensor_);
}


//////////
// loop //
//////////

void Kauf_HLW8012Component::loop() {
  this->loop_cf1_();
  this->loop_power_();
  this->check_early_publish_();

#ifdef USE_KAUF_HLW8012_DEBUG
  if ((millis() - this->last_diag_ms_) > DIAG_INTERVAL_MS) {
    this->last_diag_ms_ = millis();
    auto p = this->cf_store_.snapshot();
    auto c = this->cf1_store_.snapshot();
    ESP_LOGD(TAG, "diag: P edges=%u glitch=%u | CF1 edges=%u glitch=%u | rejected=%u", (unsigned) p.count,
             (unsigned) p.glitches, (unsigned) c.count, (unsigned) c.glitches, (unsigned) this->rejected_candidates_);
  }
#endif
}

void Kauf_HLW8012Component::loop_power_() {
  const auto s = this->cf_store_.snapshot();
  const uint32_t elapsed = s.now - s.last_rise;

  // new sample?
  if (!this->pw_ref_valid_) {
    // first edge after boot or timeout only becomes the reference point
    if (s.count != this->pw_ref_count_) {
      this->pw_ref_valid_ = true;
      this->pw_ref_count_ = s.count;
      this->pw_ref_rise_ = s.last_rise;
    }
  } else if (s.count != this->pw_ref_count_ && (s.last_rise - this->pw_ref_rise_) >= this->sample_interval_us_) {
    const uint32_t edges = s.count - this->pw_ref_count_;
    const uint32_t span = s.last_rise - this->pw_ref_rise_;
    this->last_sensed_power_ = this->hz_(edges, span) * this->power_multiplier_;
    this->pw_avg_period_us_ = span / edges;
    this->pw_state_ = PW_SAMPLE;
    this->bound_published_ = false;
    this->pw_sample_seq_++;
    this->pw_ref_count_ = s.count;
    this->pw_ref_rise_ = s.last_rise;
#ifdef USE_KAUF_HLW8012_DEBUG
    ESP_LOGD(TAG, "P sample %4u edges / %7u us = %8.2f raw", (unsigned) edges, (unsigned) span,
             this->last_sensed_power_);
#endif
  }

  // no edges for the full timeout: power is zero.
  if (elapsed > this->timeout_us_) {
    if (this->pw_state_ != PW_TIMEOUT) {
      this->pw_state_ = PW_TIMEOUT;
      this->last_sensed_power_ = 0.0f;
#ifdef USE_KAUF_HLW8012_DEBUG
      ESP_LOGD(TAG, "P timeout (%u ms since last edge)", (unsigned) (elapsed / 1000));
#endif
    }
    // A sample can't span a gap longer than the timeout.  This also drops a reference taken from an edge seen while
    // already timed out, so a lone pulse every few seconds stays 0 instead of turning into a sample.
    this->pw_ref_valid_ = false;
    this->pw_ref_count_ = s.count;

  // Going quiet for well over the recent period means power has dropped.  Since an edge hasn't
  // arrived in `elapsed`, power can be at most one pulse per `elapsed`.  Use that as a falling bound.
  } else if (this->pw_state_ != PW_TIMEOUT && this->pw_avg_period_us_ != 0 &&
             elapsed > 2 * this->pw_avg_period_us_ && elapsed > this->sample_interval_us_) {
    const float bound = this->hz_(1, elapsed) * this->power_multiplier_;
    if (bound < this->last_sensed_power_) {
#ifdef USE_KAUF_HLW8012_DEBUG
      if (this->pw_state_ != PW_BOUND) {
        ESP_LOGD(TAG, "P going quiet, bounding (last period %u us, %u us since edge)",
                 (unsigned) this->pw_avg_period_us_, (unsigned) elapsed);
      }
#endif
      this->last_sensed_power_ = bound;
      this->pw_state_ = PW_BOUND;
    }
  }
}

void Kauf_HLW8012Component::loop_cf1_() {
  // a new update window wants its voltage reading.  An unfinished current sample is just left out of the average.
  if (this->voltage_due_ && this->current_mode_) {
    this->change_mode();
    return;
  }

  const auto s = this->cf1_store_.snapshot();
  const uint32_t in_mode = s.now - this->cf1_mode_start_us_;

  // ignore everything right after switching SEL; the chip needs a moment to settle.
  if (!this->cf1_settled_) {
    if (in_mode < this->cf1_settle_us_) return;
    this->cf1_settled_ = true;
    this->cf1_settle_count_ = s.count;
    this->cf1_ref_valid_ = false;
    this->cf1_wait_start_us_ = s.now;
  }

  if (!this->cf1_ref_valid_) {
    if (s.count != this->cf1_settle_count_) {
      this->cf1_ref_valid_ = true;
      this->cf1_ref_count_ = s.count;
      this->cf1_ref_rise_ = s.last_rise;
      this->cf1_wait_start_us_ = s.last_rise;
    }
  } else if (s.count != this->cf1_ref_count_ && (s.last_rise - this->cf1_ref_rise_) >= this->sample_interval_us_) {
    const uint32_t edges = s.count - this->cf1_ref_count_;
    const uint32_t span = s.last_rise - this->cf1_ref_rise_;
    const float hz = this->hz_(edges, span);
    if (this->current_mode_) {
      // stay on current: this sample's end is the next one's start
      this->last_sensed_current_ = hz * this->current_multiplier_;
      this->cur_period_us_ = span / edges;
      this->cur_edges_ += edges;
      this->cur_span_us_ += span;
      this->cf1_ref_count_ = s.count;
      this->cf1_ref_rise_ = s.last_rise;
      this->cf1_wait_start_us_ = s.last_rise;
#ifdef USE_KAUF_HLW8012_DEBUG
      ESP_LOGD(TAG, "I sample %.3f raw", this->last_sensed_current_);
#endif
    } else {
      this->last_sensed_voltage_ = hz * this->voltage_multiplier_;
#ifdef USE_KAUF_HLW8012_DEBUG
      ESP_LOGD(TAG, "V sample %.3f raw", this->last_sensed_voltage_);
#endif
      PUBLISH_STATE(this->voltage_sensor_, this->last_sensed_voltage_);
      this->voltage_due_ = false;
      this->change_mode();
    }
    return;
  }

  if (this->current_mode_) {
    // Going quiet for well over the recent period means current has dropped, same as power: with no edge in
    // `quiet`, current is at most one pulse per `quiet`.  Keeps an early "falling" publish from carrying the old
    // current until the timeout.
    const uint32_t quiet = this->cf1_ref_valid_ ? (s.now - s.last_rise) : (s.now - this->cf1_wait_start_us_);
    if (this->cur_period_us_ != 0 && quiet > 2 * this->cur_period_us_ && quiet > this->sample_interval_us_) {
      const float bound = this->hz_(1, quiet) * this->current_multiplier_;
      if (bound < this->last_sensed_current_) this->last_sensed_current_ = bound;
    }

    // no current sample for the full timeout: current is 0, and that time counts as 0 in the average
    if ((s.now - this->cf1_wait_start_us_) > this->timeout_us_) {
      this->last_sensed_current_ = 0.0f;
      this->cur_span_us_ += s.now - this->cf1_wait_start_us_;
      this->cf1_ref_valid_ = false;
      this->cf1_settle_count_ = s.count;
      this->cf1_wait_start_us_ = s.now;
#ifdef USE_KAUF_HLW8012_DEBUG
      ESP_LOGD(TAG, "I timeout");
#endif
    }
  } else if (in_mode > this->timeout_us_) {
    // didn't get a voltage sample in time: treat as zero
    this->last_sensed_voltage_ = 0.0f;
#ifdef USE_KAUF_HLW8012_DEBUG
    ESP_LOGD(TAG, "V timeout");
#endif
    PUBLISH_STATE(this->voltage_sensor_, 0.0f);
    this->voltage_due_ = false;
    this->change_mode();
  }
}


///////////////////
// early publish //
///////////////////

bool Kauf_HLW8012Component::change_triggers_(float value) const {
  // The absolute threshold is a floor under the percent threshold, not an alternative to it.
  // With "either one" semantics a ~3 W absolute threshold fires on ordinary noise at 1000 W and
  // early publish ends up reporting 20+ times a second.
  if (!this->do_early_publish_percent_ && !this->do_early_publish_absolute_) return false;

  const float last = this->last_published_power_;
  float threshold = 0.0f;

  if (this->do_early_publish_percent_) {
    // without an absolute floor, keep tiny loads from chattering.  Either side counts, so turning a load on from 0
    // still triggers.  (Raw values, like the absolute threshold; the published state has the scale filter applied.)
    if (!this->do_early_publish_absolute_ && std::max(last, value) < this->early_publish_percent_min_power_)
      return false;
    threshold = last * this->early_publish_percent_;
  }
  if (this->do_early_publish_absolute_) threshold = std::max(threshold, this->early_publish_absolute_);

  return std::fabs(value - last) > threshold;
}

void Kauf_HLW8012Component::check_early_publish_() {
  const bool new_sample = (this->pw_sample_seq_ != this->pw_checked_seq_);
  this->pw_checked_seq_ = this->pw_sample_seq_;

  if (!this->enable_early_publish_ || this->power_sensor_ == nullptr) {
    this->clear_pending_();
    return;
  }

  const float v = this->last_sensed_power_;
  const uint32_t now = millis();
  // a timeout to 0 always counts, however small the value it drops from: after a regular publish of the falling
  // bound, that can be under the early publish threshold, and the 0 would wait for the next regular publish
  const bool triggers = (this->pw_state_ == PW_TIMEOUT && this->last_published_power_ != 0.0f) ||
                        this->change_triggers_(v);

  // after an early publish, hold off on more until the readings stay put for a whole update interval.  A timeout
  // to 0 is a real state change and always goes out.
  if (this->hold_) {
    if (triggers) {
      this->hold_quiet_start_ms_ = now;
      // the load moved again after the early publish, so an instant reading at the next regular publish could land
      // anywhere; send the average instead.  (A timeout 0 publishes below and sets instant again.)
      this->instant_next_ = false;
    } else if ((now - this->hold_quiet_start_ms_) >= this->get_update_interval()) {
      this->hold_ = false;
    }
    if (this->hold_ && !(triggers && this->pw_state_ == PW_TIMEOUT)) {
      this->clear_pending_();
      return;
    }
  }

  if (!triggers) {
    if (this->pending_ && (new_sample || this->pw_state_ != PW_SAMPLE)) {
#ifdef USE_KAUF_HLW8012_DEBUG
      this->rejected_candidates_++;
      ESP_LOGD(TAG, "candidate %.2f dropped, back to %.2f (published %.2f)", this->pending_ref_, v,
               this->last_published_power_);
#endif
      this->clear_pending_();
    }
    return;
  }

  // minimum gap between publishes.  A candidate that is ready inside the gap waits; it isn't dropped.
  const bool gap_ok = (now - this->last_publish_ms_) >= this->min_interval_ms_;

  // A real timeout already means no edges for the whole timeout period; that's confirmation enough.
  if (this->pw_state_ == PW_TIMEOUT) {
    if (gap_ok) this->actually_publish("timeout");
    return;
  }

  // Falling bound: there have been no edges for a while.  Require it to stay that way for
  // confirm_time before publishing.
  if (this->pw_state_ == PW_BOUND) {
    if (this->bound_published_) return;
    if (!this->pending_ || !this->pending_bound_) {
      this->pending_ = true;
      this->pending_bound_ = true;
      this->pending_start_ms_ = now;
      this->pending_samples_ = 0;
      this->pending_ref_ = v;
    }
    if (gap_ok && (now - this->pending_start_ms_) >= this->confirm_ms_) {
      this->actually_publish("falling");
    }
    return;
  }

  // PW_SAMPLE
  if (this->pending_ && this->pending_bound_) {
    // was going quiet but pulses came back.  start over on real samples.
    this->pending_ = false;
  }

  if (new_sample) {
    if (!this->pending_) {
      this->pending_ = true;
      this->pending_bound_ = false;
      this->pending_start_ms_ = now;
      this->pending_samples_ = 1;
      this->pending_ref_ = v;
#ifdef USE_KAUF_HLW8012_DEBUG
      ESP_LOGD(TAG, "candidate %.2f (published %.2f)", v, this->last_published_power_);
#endif
    } else {
      const float tol = std::max(this->pending_ref_ * this->confirm_tol_, this->early_publish_absolute_);
      if (std::fabs(v - this->pending_ref_) > tol) {
        // samples disagree with each other.  restart confirmation from this one.
#ifdef USE_KAUF_HLW8012_DEBUG
        this->rejected_candidates_++;
        ESP_LOGD(TAG, "candidate %.2f inconsistent with %.2f after %u samples, restarting", v, this->pending_ref_,
                 this->pending_samples_);
#endif
        this->pending_start_ms_ = now;
        this->pending_samples_ = 1;
        this->pending_ref_ = v;
      } else if (this->pending_samples_ < 255) {
        this->pending_samples_++;
      }
    }
  }

  if (gap_ok && this->pending_ && this->pending_samples_ >= this->confirm_samples_ &&
      (now - this->pending_start_ms_) >= this->confirm_ms_) {
    this->actually_publish("confirmed");
  }
}


/////////////
// publish //
/////////////

void Kauf_HLW8012Component::update() {

  // interval-average power, published every update regardless of early publish
  if (this->average_power_sensor_ != nullptr) {
    const auto s = this->cf_store_.snapshot();
    const float avg = this->hz_(s.count - this->avg_ref_count_, s.now - this->avg_ref_us_) * this->power_multiplier_;
    this->average_power_sensor_->publish_state(avg);
    this->avg_ref_count_ = s.count;
    this->avg_ref_us_ = s.now;
  }

  // ESPHome runs the first update() at a random 0..interval/2 offset after boot, often before any
  // pulses have been measured.  Skip it so a reboot doesn't publish a bogus 0 W / 0 A, and start the
  // first averaging window here.
  if (this->nth_value_ == 0) {
    this->nth_value_++;
    this->start_window_();
    return;
  }

  this->actually_publish(nullptr);
}

// Pulses in the Power window: whole pulses, plus how far the pulse in progress at the end had gotten, minus how far
// the one in progress at the start had.
//  - End: time since the last edge over the pulse's length, taken as the latest sample's average period, or the time
//    since the last edge once that's longer (if the load dropped, the next edge is late, and this caps the fraction
//    at 1).  0 when there's no sample yet or power has timed out.
//  - Start: worked out now, not when the window started, since by now more is known.  If that pulse has finished, its
//    length is known exactly.  If it's still in progress, it's the same pulse as at the end, so it uses the same
//    length, and the window reads at most one pulse per time since the last edge.
// So a window doesn't inherit the previous window's guess: after a load drops, the window that ends on a guess can
// still read high, but the next one reads right instead of making up for it.
float Kauf_HLW8012Component::window_pulses_(const Kauf_HLWSensorStore::Snapshot &s) const {
  float length = 0.0f;
  if (this->pw_state_ != PW_TIMEOUT && this->pw_avg_period_us_ != 0)
    length = std::max((float) this->pw_avg_period_us_, (float) (s.now - s.last_rise));
  const float end = length > 0.0f ? (float) (s.now - s.last_rise) / length : 0.0f;

  float start = 0.0f;
  if (this->win_ref_valid_) {
    if (s.count != this->win_ref_count_)
      start = (float) (this->win_ref_us_ - this->win_ref_rise_) / (float) (s.next_rise - this->win_ref_rise_);
    else if (length > 0.0f)
      start = (float) (this->win_ref_us_ - this->win_ref_rise_) / length;
  }
  return (float) (s.count - this->win_ref_count_) + end - std::min(start, 1.0f);
}

void Kauf_HLW8012Component::start_window_() {
  const auto s = this->cf_store_.snapshot(true);
  this->win_ref_count_ = s.count;
  this->win_ref_rise_ = s.last_rise;
  this->win_ref_us_ = s.now;
  this->win_ref_valid_ = s.count != 0 && this->pw_state_ != PW_TIMEOUT;
  this->cur_edges_ = 0;
  this->cur_span_us_ = 0;
}

// reason == nullptr: regular publish (averages, unless right after an early publish).  Otherwise an early publish
// of the latest readings.  Voltage isn't published here; it goes out when it's measured (see loop_cf1_).
void Kauf_HLW8012Component::actually_publish(const char *reason) {
  float power = this->last_sensed_power_;
  float current = this->last_sensed_current_;

  if (reason != nullptr) {
    ESP_LOGD(TAG, "Pub early (%s): %.2f -> %.2f raw", reason, this->last_published_power_, power);
    // start the hold.  Not after a timeout, so a load turned back on is reported right away.
    this->hold_ = (this->pw_state_ != PW_TIMEOUT);
    this->hold_quiet_start_ms_ = millis();
  } else if (!this->instant_next_) {
    // energy-based power over the window
    const auto s = this->cf_store_.snapshot();
    if (this->pw_state_ == PW_BOUND) {
      // pulses have stopped but the timeout hasn't passed: report the bound, and the latest current, as initialized
      // above.  A window with no pulses yet would average to 0 before the timeout says so, and one that still includes
      // the old load would read high.  (Energy keeps its own pulse count, unaffected.)
    } else if (this->pw_state_ == PW_TIMEOUT) {
      power = 0.0f;
    } else if (s.now != this->win_ref_us_) {
      const float pulses = this->window_pulses_(s);
      power = this->hz_(1, s.now - this->win_ref_us_) * std::max(pulses, 0.0f) * this->power_multiplier_;
#ifdef USE_KAUF_HLW8012_DEBUG
      ESP_LOGD(TAG, "P window %.2f pulses / %u ms = %.2f raw (latest sample %.2f)", pulses,
               (unsigned) ((s.now - this->win_ref_us_) / 1000), power, this->last_sensed_power_);
#endif
    }
    if (this->cur_span_us_ != 0 && this->pw_state_ != PW_BOUND)
      current = this->hz_(this->cur_edges_, this->cur_span_us_) * this->current_multiplier_;
  }

  // if power has fully timed out, report zero current too so the values are consistent.
  if (this->pw_state_ == PW_TIMEOUT) current = 0.0f;

  PUBLISH_STATE(this->power_sensor_, power);
  PUBLISH_STATE(this->current_sensor_, current);

  this->last_published_power_ = power;
  this->last_publish_ms_ = millis();
  this->bound_published_ = (this->pw_state_ == PW_BOUND);
  this->start_window_();
  if (reason != nullptr) {
    this->clear_pending_();
    this->instant_next_ = true;
  } else {
    // a pending early publish candidate carries on: the regular publish doesn't wait for it, and if it confirms it
    // still goes out early.  If the new published value has caught up with it, the next reading drops it.
    this->instant_next_ = false;
    this->voltage_due_ = true;  // a new window: take its voltage reading
  }
}

void Kauf_HLW8012Component::change_mode() {
  this->current_mode_ = !this->current_mode_;
  this->sel_pin_->digital_write(this->current_mode_);
  this->cf1_mode_start_us_ = micros();
  this->cf1_settled_ = false;
  this->cf1_ref_valid_ = false;
}

void Kauf_HLW8012Component::set_early_publish_percent(float percent_in){
  this->do_early_publish_percent_ = true;
  this->enable_early_publish_ = true;
  this->early_publish_percent_ = percent_in/100.0f;
}

void Kauf_HLW8012Component::set_early_publish_percent_min_power(float min_power_in){
  this->early_publish_percent_min_power_ = min_power_in;
}

void Kauf_HLW8012Component::set_early_publish_absolute(float absolute_in) {
  this->do_early_publish_absolute_ = true;
  this->enable_early_publish_ = true;
  this->early_publish_absolute_ = absolute_in;
}


}  // namespace esphome::kauf_hlw8012
