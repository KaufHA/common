#pragma once

#if defined(USE_ARDUINO) || defined(USE_ESP32)

#include "esphome/core/component.h"
#include "esphome/components/light/addressable_light.h"
#include "esphome/components/light/esp_color_correction.h"
#include "esphome/components/light/light_state.h"
#include "esphome/components/switch/switch.h"

namespace esphome {
namespace binary_sensor {
class BinarySensor;
}  // namespace binary_sensor
}  // namespace esphome

namespace esphome {
namespace ddp {

class DDPComponent;

enum DDPScalingMode {
  DDP_NO_SCALING = 0,
  DDP_SCALE_PIXEL = 1,
  DDP_SCALE_STRIP = 2,
  DDP_SCALE_PACKET = 3,
  DDP_SCALE_MULTIPLY = 4,
};

class DDPLightTarget {
 public:
  void set_light(light::LightState *state, bool is_addressable) {
    this->state_ = state;
    this->is_addressable_ = is_addressable;
  }
  void set_timeout(uint32_t timeout_ms) { this->timeout_ = timeout_ms; }
  void set_disable_gamma(bool disable_gamma) { this->disable_gamma_ = disable_gamma; }
  void set_scaling_mode(DDPScalingMode scaling_mode) { this->scaling_mode_ = scaling_mode; }
  void set_enabled(bool enabled);

#ifdef USE_BINARY_SENSOR
  void set_active_sensor(binary_sensor::BinarySensor *sensor);
#endif

  void check_timeout();

 protected:
  uint16_t process_(const uint8_t *payload, uint16_t size, uint16_t used);
  uint16_t process_addressable_(const uint8_t *payload, uint16_t size, uint16_t used);
  uint16_t process_rgb_(const uint8_t *payload, uint16_t size, uint16_t used);
  void begin_stream_();
  void restore_light_();

  light::AddressableLight *get_addressable_() const;
  float scan_packet_and_return_multiplier_(const uint8_t *payload, uint16_t start, uint16_t end);
  float multiplier_from_max_val_(uint8_t max_val);
  void set_max_brightness_();
  void set_active_(bool active);

  light::LightState *state_{nullptr};
  bool is_addressable_{false};

  uint32_t timeout_{10000};
  uint32_t last_ddp_time_ms_{0};

  bool disable_gamma_{true};
#ifdef USE_LIGHT_GAMMA_LUT
  const light::GammaTable *gamma_table_backup_{nullptr};
#endif
  bool next_packet_will_be_first_{true};
  bool ddp_active_{false};
  bool was_on_{false};
  bool enabled_{true};

  DDPScalingMode scaling_mode_{DDP_NO_SCALING};

#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *active_sensor_{nullptr};
#endif

  friend class DDPComponent;
};

class DDPEnabledSwitch : public switch_::Switch, public Component {
 public:
  void set_parent(DDPLightTarget *parent) { this->parent_ = parent; }
  void setup() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

 protected:
  void write_state(bool state) override;
  DDPLightTarget *parent_{nullptr};
};

}  // namespace ddp
}  // namespace esphome

#endif  // USE_ARDUINO || USE_ESP32
