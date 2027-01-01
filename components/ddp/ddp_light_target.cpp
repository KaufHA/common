#if defined(USE_ARDUINO) || defined(USE_ESP32)

#include "ddp.h"
#include "ddp_light_target.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

#include <algorithm>

namespace esphome {
namespace ddp {

ESPHOME_LOG_TAG(TAG, "ddp.light");

light::AddressableLight *DDPLightTarget::get_addressable_() const {
  if (!this->is_addressable_ || this->state_ == nullptr) {
    return nullptr;
  }
  return static_cast<light::AddressableLight *>(this->state_->get_output());
}

#ifdef USE_BINARY_SENSOR
void DDPLightTarget::set_active_sensor(binary_sensor::BinarySensor *sensor) {
  this->active_sensor_ = sensor;
  PUBLISH_STATE(this->active_sensor_, false);
}
#endif

void DDPLightTarget::set_enabled(bool enabled) {
  this->enabled_ = enabled;
  if (!enabled && this->ddp_active_) {
    this->restore_light_();
  }
}

void DDPLightTarget::set_active_(bool active) {
  this->ddp_active_ = active;
  if (auto *it = this->get_addressable_(); it != nullptr) {
    it->set_effect_active(active);
  }
#ifdef USE_BINARY_SENSOR
  PUBLISH_STATE(this->active_sensor_, active);
#endif
}

void DDPLightTarget::begin_stream_() {
  if (!this->next_packet_will_be_first_ || this->state_ == nullptr) {
    return;
  }

  this->was_on_ = this->state_->remote_values.is_on();

#ifdef USE_LIGHT_GAMMA_LUT
  this->gamma_table_backup_ = reinterpret_cast<const light::GammaTable *>(this->state_->get_gamma_table());
  if (this->disable_gamma_) {
    this->state_->set_gamma_table(nullptr);
  }
#endif

  if (auto *it = this->get_addressable_(); it != nullptr) {
    it->setup_state(this->state_);
  }

  if (!this->was_on_) {
    auto call = this->state_->turn_on();
    call.set_transition_length_if_supported(0);
    call.set_publish(true);
    call.set_save(false);
    call.perform();
  }

  this->next_packet_will_be_first_ = false;
  this->set_active_(true);
  ESP_LOGD(TAG, "DDP stream started for '%s' (was %s)", LOG_STR_ARG(this->state_->get_log_name()),
           this->was_on_ ? "ON" : "OFF");
}

void DDPLightTarget::restore_light_() {
  if (this->state_ == nullptr) {
    return;
  }

  this->next_packet_will_be_first_ = true;

#ifdef USE_LIGHT_GAMMA_LUT
  this->state_->set_gamma_table(this->gamma_table_backup_);
#endif

  if (auto *it = this->get_addressable_(); it != nullptr) {
    it->setup_state(this->state_);
  }

  // Must clear active BEFORE call.perform(), otherwise AddressableLight::update_state()
  // returns early and leaves the last DDP pixel frame frozen on the strip.
  this->set_active_(false);

  if (!this->was_on_) {
    auto call = this->state_->turn_off();
    call.set_transition_length_if_supported(0);
    call.set_publish(true);
    call.set_save(false);
    call.perform();
  } else {
    auto call = this->state_->turn_on();
    call.set_color_mode_if_supported(this->state_->remote_values.get_color_mode());
    call.set_red_if_supported(this->state_->remote_values.get_red());
    call.set_green_if_supported(this->state_->remote_values.get_green());
    call.set_blue_if_supported(this->state_->remote_values.get_blue());
    call.set_brightness_if_supported(this->state_->remote_values.get_brightness());
    call.set_color_brightness_if_supported(this->state_->remote_values.get_color_brightness());
    call.set_white_if_supported(this->state_->remote_values.get_white());
    call.set_cold_white_if_supported(this->state_->remote_values.get_cold_white());
    call.set_warm_white_if_supported(this->state_->remote_values.get_warm_white());
    call.set_transition_length_if_supported(0);
    call.set_publish(false);
    call.set_save(false);
    call.perform();
  }
}

void DDPLightTarget::check_timeout() {
  if (this->timeout_ == 0 || this->next_packet_will_be_first_ || !this->ddp_active_) {
    return;
  }
  if ((millis() - this->last_ddp_time_ms_) <= this->timeout_) {
    return;
  }

  ESP_LOGD(TAG, "DDP stream for '%s' timed out, restoring (%s)", LOG_STR_ARG(this->state_->get_log_name()),
           this->was_on_ ? "ON" : "OFF");
  this->restore_light_();
}

uint16_t DDPLightTarget::process_(const uint8_t *payload, uint16_t size, uint16_t used) {
  if (this->state_ == nullptr) {
    return 0;
  }
  if (!this->enabled_) {
    // Advance past this target's slice so other enabled targets still receive their data
    if (auto *it = this->get_addressable_(); it != nullptr) {
      return std::min<int>(it->size(), (size - used) / 3) * 3;
    }
    return (size >= (used + 3)) ? 3 : 0;
  }

  if (this->is_addressable_) {
    return this->process_addressable_(payload, size, used);
  }
  return this->process_rgb_(payload, size, used);
}

uint16_t DDPLightTarget::process_addressable_(const uint8_t *payload, uint16_t size, uint16_t used) {
  auto *it = this->get_addressable_();
  if (it == nullptr) {
    return 0;
  }

  uint16_t num_pixels = std::min<int>(it->size(), (size - used) / 3);
  if (num_pixels < 1) {
    return 0;
  }

  this->begin_stream_();
  this->last_ddp_time_ms_ = millis();

  float multiplier = 1.0f;

  switch (this->scaling_mode_) {
    case DDP_SCALE_PACKET:
      multiplier = this->scan_packet_and_return_multiplier_(payload, 10, size);
      this->set_max_brightness_();
      break;
    case DDP_SCALE_STRIP:
      multiplier = this->scan_packet_and_return_multiplier_(payload, used, used + (num_pixels * 3));
      this->set_max_brightness_();
      break;
    case DDP_NO_SCALING:
    case DDP_SCALE_PIXEL:
      this->set_max_brightness_();
      break;
    default:
      break;
  }

  for (uint16_t i = used; i < used + (num_pixels * 3); i += 3) {
    uint8_t red = payload[i];
    uint8_t green = payload[i + 1];
    uint8_t blue = payload[i + 2];

    if (this->scaling_mode_ == DDP_SCALE_PIXEL) {
      uint8_t max_val = std::max(red, std::max(green, blue));
      multiplier = this->multiplier_from_max_val_(max_val);
    }

    switch (this->scaling_mode_) {
      case DDP_SCALE_PACKET:
      case DDP_SCALE_STRIP:
      case DDP_SCALE_PIXEL:
        if (multiplier != 1.0f) {
          red = static_cast<uint8_t>(static_cast<float>(red) * multiplier);
          green = static_cast<uint8_t>(static_cast<float>(green) * multiplier);
          blue = static_cast<uint8_t>(static_cast<float>(blue) * multiplier);
        }
        break;
      default:
        break;
    }

    auto output = (*it)[(i - used) / 3];
    output.set_rgbw(red, green, blue, 0);
  }

  it->schedule_show();
  return num_pixels * 3;
}

uint16_t DDPLightTarget::process_rgb_(const uint8_t *payload, uint16_t size, uint16_t used) {
  if (size < (used + 3)) {
    return 0;
  }

  this->begin_stream_();
  this->last_ddp_time_ms_ = millis();

  float red = static_cast<float>(payload[used]) / 255.0f;
  float green = static_cast<float>(payload[used + 1]) / 255.0f;
  float blue = static_cast<float>(payload[used + 2]) / 255.0f;

  float multiplier = this->state_->remote_values.get_brightness();
  float max_val = 0;

  if (this->scaling_mode_ == DDP_SCALE_PACKET) {
    uint8_t packet_max = 0;
    for (int i = 10; i < size; i++) {
      if (payload[i] > packet_max) {
        packet_max = payload[i];
      }
    }
    max_val = static_cast<float>(packet_max) / 255.0f;
  }

  if (this->scaling_mode_ == DDP_SCALE_STRIP || this->scaling_mode_ == DDP_SCALE_PIXEL) {
    max_val = std::max(red, std::max(green, blue));
  }

  if (max_val != 0) {
    multiplier /= max_val;
  }

  if (this->scaling_mode_ != DDP_NO_SCALING) {
    red *= multiplier;
    green *= multiplier;
    blue *= multiplier;
  }

  auto call = this->state_->turn_on();
  call.set_color_mode_if_supported(light::ColorMode::RGB_COLD_WARM_WHITE);
  call.set_color_mode_if_supported(light::ColorMode::RGB_COLOR_TEMPERATURE);
  call.set_color_mode_if_supported(light::ColorMode::RGB_WHITE);
  call.set_color_mode_if_supported(light::ColorMode::RGB);
  call.set_red_if_supported(red);
  call.set_green_if_supported(green);
  call.set_blue_if_supported(blue);
  call.set_brightness_if_supported(std::max(red, std::max(green, blue)));
  call.set_color_brightness_if_supported(1.0f);
  call.set_white_if_supported(0.0f);
  call.set_cold_white_if_supported(0.0f);
  call.set_warm_white_if_supported(0.0f);
  call.set_transition_length_if_supported(0);
  call.set_publish(false);
  call.set_save(false);
  call.perform();

  this->state_->loop();
  return 3;
}

float DDPLightTarget::scan_packet_and_return_multiplier_(const uint8_t *payload, uint16_t start, uint16_t end) {
  uint8_t max_val = 0;
  for (uint16_t i = start; i < end; i++) {
    if (payload[i] > max_val) {
      max_val = payload[i];
    }
  }
  return this->multiplier_from_max_val_(max_val);
}

float DDPLightTarget::multiplier_from_max_val_(uint8_t max_val) {
  if (max_val == 0) {
    return 1.0f;
  }
  return this->state_->remote_values.get_brightness() * 255.0f / static_cast<float>(max_val);
}

void DDPLightTarget::set_max_brightness_() {
  this->state_->current_values.set_brightness(1.0f);
  this->get_addressable_()->update_state(this->state_);
}

// -------- DDPEnabledSwitch --------

void DDPEnabledSwitch::setup() {
  bool initial_state = this->get_initial_state_with_restore_mode().value_or(true);
  if (this->parent_) {
    this->parent_->set_enabled(initial_state);
  }
  this->publish_state(initial_state);
}

void DDPEnabledSwitch::write_state(bool state) {
  if (this->parent_) {
    this->parent_->set_enabled(state);
  }
  this->publish_state(state);
}

}  // namespace ddp
}  // namespace esphome

#endif  // USE_ARDUINO || USE_ESP32
