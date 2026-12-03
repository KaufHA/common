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

// If early publish keeps getting deferred by an unconfirmed candidate, let the periodic update
// publish anyway after this long so a noisy load can't starve publishing entirely.
static const uint32_t MAX_DEFER_MS = 2000;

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
  arg->count_ = arg->count_ + 1;
}

void Kauf_HLWSensorStore::setup(InternalGPIOPin *pin) {
  pin->setup();
  this->pin_ = pin->to_isr();
  this->last_rise_ = micros();
  pin->attach_interrupt(&Kauf_HLWSensorStore::gpio_intr, this, gpio::INTERRUPT_RISING_EDGE);
}

Kauf_HLWSensorStore::Snapshot Kauf_HLWSensorStore::snapshot() {
  Snapshot s;
  InterruptLock lock;
  s.count = this->count_;
  s.last_rise = this->last_rise_;
#ifdef USE_KAUF_HLW8012_DEBUG
  s.glitches = this->glitches_;
#endif
  s.now = micros();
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

  // a periodic publish that update() held back for a pending candidate goes out as soon as the
  // candidate resolves (confirmed publishes clear this), or after MAX_DEFER_MS regardless.
  if (this->periodic_due_ && (!this->pending_ || (millis() - this->periodic_due_ms_) >= MAX_DEFER_MS)) {
    this->actually_publish(nullptr);
  }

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
      this->pw_ref_valid_ = false;
      this->pw_ref_count_ = s.count;
#ifdef USE_KAUF_HLW8012_DEBUG
      ESP_LOGD(TAG, "P timeout (%u ms since last edge)", (unsigned) (elapsed / 1000));
#endif
    }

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
  const auto s = this->cf1_store_.snapshot();
  const uint32_t in_mode = s.now - this->cf1_mode_start_us_;

  // ignore everything right after switching SEL; the chip needs a moment to settle.
  if (!this->cf1_settled_) {
    if (in_mode < this->cf1_settle_us_) return;
    this->cf1_settled_ = true;
    this->cf1_settle_count_ = s.count;
    this->cf1_ref_valid_ = false;
  }

  if (!this->cf1_ref_valid_) {
    if (s.count != this->cf1_settle_count_) {
      this->cf1_ref_valid_ = true;
      this->cf1_ref_count_ = s.count;
      this->cf1_ref_rise_ = s.last_rise;
    }
  } else if (s.count != this->cf1_ref_count_ && (s.last_rise - this->cf1_ref_rise_) >= this->sample_interval_us_) {
    const float hz = this->hz_(s.count - this->cf1_ref_count_, s.last_rise - this->cf1_ref_rise_);
    if (this->current_mode_) {
      this->last_sensed_current_ = hz * this->current_multiplier_;
    } else {
      this->last_sensed_voltage_ = hz * this->voltage_multiplier_;
    }
#ifdef USE_KAUF_HLW8012_DEBUG
    ESP_LOGD(TAG, "%s sample %.3f raw", this->current_mode_ ? "I" : "V",
             this->current_mode_ ? this->last_sensed_current_ : this->last_sensed_voltage_);
#endif
    this->change_mode();
    return;
  }

  // didn't get a full sample in time: treat as zero
  if (in_mode > this->timeout_us_) {
    if (this->current_mode_) {
      this->last_sensed_current_ = 0.0f;
    } else {
      this->last_sensed_voltage_ = 0.0f;
    }
#ifdef USE_KAUF_HLW8012_DEBUG
    ESP_LOGD(TAG, "%s timeout", this->current_mode_ ? "I" : "V");
#endif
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
    // without an absolute floor, keep the old minimum power gate so tiny loads don't chatter
    if (!this->do_early_publish_absolute_ && this->power_sensor_->state < this->early_publish_percent_min_power_) {
      return false;
    }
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

  if (!this->change_triggers_(v)) {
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

  const uint32_t now = millis();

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

  // interval-average power, published every update regardless of early publish or deferral
  if (this->average_power_sensor_ != nullptr) {
    const auto s = this->cf_store_.snapshot();
    if (this->avg_ref_valid_) {
      const float avg = this->hz_(s.count - this->avg_ref_count_, s.now - this->avg_ref_us_) * this->power_multiplier_;
      this->average_power_sensor_->publish_state(avg);
    }
    this->avg_ref_valid_ = true;
    this->avg_ref_count_ = s.count;
    this->avg_ref_us_ = s.now;
  }

  // ESPHome runs the first update() at a random 0..interval/2 offset after boot, often before any
  // pulses have been measured.  Skip it so a reboot doesn't publish a bogus 0 W / 0 A / 0 V.
  // A better way to do this would be to hold off publishing until there is a real measurement (a
  // power sample or a genuine timeout, plus one current and one voltage reading) instead of
  // skipping the first call, which also throws away the first update when it happens to land late.
  if (this->nth_value_ == 0) {
    this->nth_value_++;
    return;
  }

  // let an in-progress early publish confirmation finish rather than publishing a value that is
  // about to be either confirmed or thrown out.  This only delays the periodic publish (loop()
  // sends it once the candidate resolves, at most MAX_DEFER_MS later); it never skips one.
  if (this->enable_early_publish_ && this->pending_) {
#ifdef USE_KAUF_HLW8012_DEBUG
    ESP_LOGD(TAG, "periodic publish deferred, candidate pending");
#endif
    if (!this->periodic_due_) this->periodic_due_ms_ = millis();
    this->periodic_due_ = true;
    return;
  }

  this->actually_publish(nullptr);
}

void Kauf_HLW8012Component::actually_publish(const char *reason) {

  // if power has fully timed out, report zero current too so the three values are consistent.
  if (this->pw_state_ == PW_TIMEOUT) this->last_sensed_current_ = 0.0f;

  if (reason != nullptr) {
    ESP_LOGD(TAG, "Pub early (%s): %.2f -> %.2f raw", reason, this->last_published_power_, this->last_sensed_power_);
  }

  PUBLISH_STATE(this->power_sensor_, this->last_sensed_power_);
  PUBLISH_STATE(this->current_sensor_, this->last_sensed_current_);
  PUBLISH_STATE(this->voltage_sensor_, this->last_sensed_voltage_);

  this->last_published_power_ = this->last_sensed_power_;
  this->last_publish_ms_ = millis();
  this->bound_published_ = (this->pw_state_ == PW_BOUND);
  this->clear_pending_();
  this->periodic_due_ = false;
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
