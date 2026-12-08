#pragma once

#include "esphome/core/defines.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::kauf_hlw8012 {


enum HLW8012SensorModels {
  HLW8012_SENSOR_MODEL_HLW8012 = 0,
  HLW8012_SENSOR_MODEL_CSE7759,
  HLW8012_SENSOR_MODEL_BL0937
};

// Counts rising edges on CF / CF1 in an ISR.  The main loop never does arithmetic between
// micros() and an ISR-written timestamp without taking an atomic snapshot first.  The old code
// computed "micros() - last_rise_" unprotected; if an edge landed between the two reads the
// subtraction underflowed to ~4.29e9 us, which looked like a timeout and produced a false 0 W.
// The faster the pulses (i.e., the higher the load), the more often that happened.
class Kauf_HLWSensorStore {
 public:
  struct Snapshot {
    uint32_t count;      // total rising edges accepted
    uint32_t last_rise;  // micros() of last accepted rising edge
    uint32_t now;        // micros() read after last_rise, so (now - last_rise) can never underflow
    uint32_t next_rise;  // micros() of the first edge after the last mark; only valid once count has passed the mark
#ifdef USE_KAUF_HLW8012_DEBUG
    uint32_t glitches;   // edges rejected as too close to the previous one
#endif
  };

  void setup(InternalGPIOPin *pin);
  static void gpio_intr(Kauf_HLWSensorStore *arg);
  // snapshot(true) also marks this point, so a later snapshot's next_rise says when the pulse in progress here ended
  Snapshot snapshot(bool mark = false);

 protected:
  ISRInternalGPIOPin pin_;
  volatile uint32_t count_{0};
  volatile uint32_t last_rise_{0};
  volatile uint32_t mark_count_{0};
  volatile uint32_t next_rise_{0};
#ifdef USE_KAUF_HLW8012_DEBUG
  volatile uint32_t glitches_{0};
#endif
};


class Kauf_HLW8012Component final : public PollingComponent {
  SUB_SENSOR(voltage)
  SUB_SENSOR(current)
  SUB_SENSOR(power)
  SUB_SENSOR(average_power)

  public:
  void setup() override;
  void dump_config() override;
  void update() override;

  void set_sensor_model(HLW8012SensorModels sensor_model) { sensor_model_ = sensor_model; }
  void set_current_resistor(float current_resistor) { current_resistor_ = current_resistor; }
  void set_voltage_divider(float voltage_divider) { voltage_divider_ = voltage_divider; }
  void set_sel_pin(GPIOPin *sel_pin) { sel_pin_ = sel_pin; }
  void set_cf_pin(InternalGPIOPin *cf_pin) { cf_pin_ = cf_pin; }
  void set_cf1_pin(InternalGPIOPin *cf1_pin) { cf1_pin_ = cf1_pin; }
  void set_timeout(uint32_t timeout) { timeout_us_ = timeout * 1000; }

  void set_early_publish_percent(float percent_in);
  void set_early_publish_percent_min_power(float min_power_in);
  void set_early_publish_absolute(float absolute_in);

  // tuning knobs for the sampling / confirmation logic
  void set_sample_interval(uint32_t ms) { sample_interval_us_ = ms * 1000; }
  void set_confirm_time(uint32_t ms) { confirm_ms_ = ms; }
  void set_confirm_samples(uint8_t n) { confirm_samples_ = n; }
  void set_confirm_tolerance(float percent) { confirm_tol_ = percent / 100.0f; }
  void set_cf1_settle(uint32_t ms) { cf1_settle_us_ = ms * 1000; }
  void set_min_interval(uint32_t ms) { min_interval_ms_ = ms; }

  void enable_early_publish()  { this->enable_early_publish_ = true; }
  void disable_early_publish() { this->enable_early_publish_ = false; }

 protected:
  void loop() override;

  void loop_power_();
  void loop_cf1_();
  void check_early_publish_();
  bool change_triggers_(float value) const;
  void clear_pending_() { this->pending_ = false; }
  float window_pulses_(const Kauf_HLWSensorStore::Snapshot &s) const;
  void start_window_();

  float hz_(uint32_t edges, uint32_t span_us) const {
    return span_us == 0 ? 0.0f : (float) edges * 1000000.0f / (float) span_us;
  }
  void change_mode();
  void actually_publish(const char *reason);

  uint32_t nth_value_{0};
  float current_resistor_{0.001};
  float voltage_divider_{2351};
  HLW8012SensorModels sensor_model_{HLW8012_SENSOR_MODEL_HLW8012};
  GPIOPin *sel_pin_;
  InternalGPIOPin *cf_pin_;
  Kauf_HLWSensorStore cf_store_;
  InternalGPIOPin *cf1_pin_;
  Kauf_HLWSensorStore cf1_store_;

  float voltage_multiplier_{0.0f};
  float current_multiplier_{0.0f};
  float power_multiplier_{0.0f};

  // average_power: pulses counted between consecutive update() calls.  Never early-published, so
  // a consumer integrating it with the "right" method (total_daily_energy's default) gets exactly
  // pulse count x energy per pulse.  The N vs N+1 edge quantization this has is invisible there.
  uint32_t avg_ref_count_{0};
  uint32_t avg_ref_us_{0};

  // Power (regular publish): energy-based average over the publish window.  Whole CF pulses counted, plus the
  // fraction of the pulse in progress at each end of the window (see window_pulses_()), so it doesn't step by a whole
  // pulse at low loads and is right for a load that changes within the window.
  uint32_t win_ref_count_{0};
  uint32_t win_ref_rise_{0};    // the last edge before the window started
  uint32_t win_ref_us_{0};      // when the window started
  bool win_ref_valid_{false};   // a pulse was in progress at the start (there had been an edge, and power hadn't timed out)
  // after an early publish, the next regular publish sends the latest readings too, not an average
  bool instant_next_{false};

  // hold: after an early publish, don't early publish again until a whole update interval goes by without a reading
  // that would trigger one.  A load that keeps stepping up and down (a blinking light) then only gets regular
  // publishes, which are averages, instead of an early publish for every step.  A timeout to 0 still goes out.
  bool hold_{false};
  uint32_t hold_quiet_start_ms_{0};

  float last_published_power_{0.0f};
  float last_sensed_power_{0.0f};
  float last_sensed_current_{0.0f};
  float last_sensed_voltage_{0.0f};

  // power (CF) sampling.  A sample is the average pulse rate between two rising edges that are at
  // least sample_interval apart, so one late/missed edge is diluted across the whole window.
  bool pw_ref_valid_{false};
  uint32_t pw_ref_count_{0};
  uint32_t pw_ref_rise_{0};
  uint32_t pw_avg_period_us_{0};   // average period of the most recent sample
  uint32_t pw_sample_seq_{0};      // increments on every new sample
  uint32_t pw_checked_seq_{0};     // last sample seq looked at by early publish
  enum PowerState : uint8_t { PW_SAMPLE, PW_BOUND, PW_TIMEOUT } pw_state_{PW_TIMEOUT};

  // current/voltage (CF1) sampling, same idea but per SEL mode.  Voltage barely changes, so it gets one reading at
  // the start of each update window (published as soon as it's taken), and CF1 stays on current for the rest of the
  // window.  Back-to-back current samples add up to an average over nearly the whole window.
  bool current_mode_{false};   // boot starts on voltage
  bool voltage_due_{true};
  uint32_t cf1_wait_start_us_{0};  // start of the current sample in progress, for the timeout
  uint32_t cur_edges_{0};          // current pulses and time covered by current samples this window
  uint32_t cur_span_us_{0};
  uint32_t cur_period_us_{0};      // average current pulse period of the latest sample, for the falling bound
  uint32_t cf1_mode_start_us_{0};
  bool cf1_settled_{false};
  uint32_t cf1_settle_count_{0};
  bool cf1_ref_valid_{false};
  uint32_t cf1_ref_count_{0};
  uint32_t cf1_ref_rise_{0};

  // early publish confirmation
  bool pending_{false};
  bool pending_bound_{false};
  bool bound_published_{false};   // one falling-bound publish per quiet period; then wait for timeout
  uint32_t pending_start_ms_{0};
  uint8_t pending_samples_{0};
  float pending_ref_{0.0f};

  bool do_early_publish_percent_{false};
  float early_publish_percent_{0};
  float early_publish_percent_min_power_{0.5};
  bool do_early_publish_absolute_{false};
  float early_publish_absolute_{0};
  bool enable_early_publish_{false};

  // defaults for the YAML options; sensor.py has no schema defaults, so these are the only copy
  uint32_t timeout_us_{3000000};   // 3 s, same as sub_hlw_timeout in the kauf-plugs packages
  uint32_t sample_interval_us_{200000};
  uint32_t confirm_ms_{400};
  uint8_t confirm_samples_{3};
  float confirm_tol_{0.15f};
  uint32_t cf1_settle_us_{20000};
  uint32_t min_interval_ms_{1000};
  uint32_t last_publish_ms_{0};

#ifdef USE_KAUF_HLW8012_DEBUG
  // diagnostics, compiled in only with `debug: true`
  uint32_t rejected_candidates_{0};
  uint32_t last_diag_ms_{0};
#endif
};

}  // namespace esphome::kauf_hlw8012
