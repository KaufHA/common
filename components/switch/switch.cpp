#include "switch.h"
#include "esphome/core/defines.h"
#include "esphome/core/controller_registry.h"
#include "esphome/core/log.h"
#ifdef USE_ESP8266
#include "esphome/components/esp8266/preferences.h"  // KAUF: forced_addr support
#endif

namespace esphome::switch_ {

ESPHOME_LOG_TAG(TAG, "switch");

Switch::Switch() : state(false) {}

void Switch::control(bool target_state) {
  if (target_state) {
    this->turn_on();
  } else {
    this->turn_off();
  }
}
void Switch::turn_on() {
  ESP_LOGV(TAG, "'%s' Turning ON.", LOG_STR_ARG(this->get_log_name()));
  this->write_state(!this->inverted_);
}
void Switch::turn_off() {
  ESP_LOGV(TAG, "'%s' Turning OFF.", LOG_STR_ARG(this->get_log_name()));
  this->write_state(this->inverted_);
}
void Switch::toggle() {
  ESP_LOGV(TAG, "'%s' Toggling %s.", LOG_STR_ARG(this->get_log_name()),
           this->state ? LOG_STR_LITERAL("OFF") : LOG_STR_LITERAL("ON"));
  this->write_state(this->inverted_ == this->state);
}
optional<bool> Switch::get_initial_state() {
  // KAUF: always set up rtc_ in case mode changes later to one that saves
  // KAUF: forced addr/hash support
  if (this->forced_hash != 0)
#ifdef USE_ESP8266
    this->rtc_ = global_preferences->make_preference<bool>(this->forced_hash, this->forced_addr);
#else
    this->rtc_ = global_preferences->make_preference<bool>(this->forced_hash);
#endif
  else
#ifdef USE_SWITCH_STORAGE
  if (restore_mode & RESTORE_MODE_STORAGE_MASK) {
    this->rtc_ = this->make_entity_preference<bool>(0, restore_mode & RESTORE_MODE_STORAGE_FLASH_MASK);
  } else
#endif
  {
    this->rtc_ = this->make_entity_preference<bool>();
  }

  // don't actually try to load if not in a restoring mode
  if (!(restore_mode & RESTORE_MODE_PERSISTENT_MASK))
    return {};

  // KAUF: removed make_preference here
  bool initial_state;
  if (!this->rtc_.load(&initial_state))
    return {};
  return initial_state;
}
optional<bool> Switch::get_initial_state_with_restore_mode() {
  if (restore_mode & RESTORE_MODE_DISABLED_MASK) {
    return {};
  }
  bool initial_state = restore_mode & RESTORE_MODE_ON_MASK;  // default value *_OFF or *_ON

  // KAUF: always call get_initial_state so that rtc_ is set up.
  optional<bool> restored_state = this->get_initial_state();

  // KAUF: don't use restored state unless in a persistent mode
  if (restored_state.has_value() && (restore_mode & RESTORE_MODE_PERSISTENT_MASK)) {
    // Invert value if any of the *_INVERTED_* modes
    initial_state = restore_mode & RESTORE_MODE_INVERTED_MASK ? !restored_state.value() : restored_state.value();
  }
  return initial_state;
}
optional<bool> Switch::get_initial_write_state() {
  if (auto initial = this->get_initial_state_with_restore_mode())
    return *initial != this->inverted_;
  return {};
}
void Switch::restore() {
  if (auto initial = this->get_initial_state_with_restore_mode())
    this->control(*initial);
}
void Switch::restore(bool when_disabled) {
  this->control(this->get_initial_state_with_restore_mode().value_or(when_disabled));
}

// KAUF: allow force_save
void Switch::publish_state(bool state, bool force_save) {
  if (!force_save && !this->publish_dedup_.next(state))
    return;
  const bool new_state = state != this->inverted_;
  this->state = new_state;
  this->set_has_state(true);

  if (restore_mode & RESTORE_MODE_PERSISTENT_MASK)
    this->rtc_.save(&this->state);

  ESP_LOGV(TAG, "'%s' >> %s", LOG_STR_ARG(this->get_log_name()), ONOFF(new_state));
  // A copy, not the member: a listener that publishes again must not change what later listeners see.
  this->state_callback_.call(new_state);
#if defined(USE_SWITCH) && defined(USE_CONTROLLER_REGISTRY)
  ControllerRegistry::notify_switch_update(this);
#endif
}
bool Switch::assumed_state() { return false; }

void log_switch(const char *tag, const char *prefix, const char *type, Switch *obj) {
  if (obj != nullptr) {
    // Prepare restore mode string
    const LogString *onoff = LOG_STR(""), *inverted = onoff, *restore;
    if (obj->restore_mode & RESTORE_MODE_DISABLED_MASK) {
      restore = LOG_STR("disabled");
    } else {
      onoff = obj->restore_mode & RESTORE_MODE_ON_MASK ? LOG_STR("ON") : LOG_STR("OFF");
      inverted = obj->restore_mode & RESTORE_MODE_INVERTED_MASK ? LOG_STR("inverted ") : LOG_STR("");
      restore = obj->restore_mode & RESTORE_MODE_PERSISTENT_MASK ? LOG_STR("restore defaults to") : LOG_STR("always");
    }

    // Build the base message with mandatory fields
    ESP_LOGCONFIG(tag,
                  "%s%s '%s'\n"
                  "%s  Restore Mode: %s%s %s",
                  prefix, type, LOG_STR_ARG(obj->get_log_name()), prefix, LOG_STR_ARG(inverted), LOG_STR_ARG(restore),
                  LOG_STR_ARG(onoff));

    // Add optional fields separately
    LOG_ENTITY_ICON(tag, prefix, *obj);
    if (obj->assumed_state()) {
      ESP_LOGCONFIG(tag, "%s  Assumed State: YES", prefix);
    }
    if (obj->is_inverted()) {
      ESP_LOGCONFIG(tag, "%s  Inverted: YES", prefix);
    }
    LOG_ENTITY_DEVICE_CLASS(tag, prefix, *obj);
  }
}

}  // namespace esphome::switch_
