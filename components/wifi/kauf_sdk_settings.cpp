// KAUF: Kauf-only file. Checks and repairs the ESP8266 SDK's saved Wi-Fi settings before Wi-Fi starts; called
// from WiFiComponent::setup() in wifi_component.cpp. See kauf.txt.
#include "esphome/core/defines.h"

#ifdef USE_WIFI
#ifdef USE_ESP8266

#include <user_interface.h>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "wifi_component.h"

namespace esphome::wifi {

ESPHOME_LOG_TAG(TAG, "wifi_esp8266");

// KAUF: the SDK loads its saved Wi-Fi settings from the last sectors of the flash size in the image header
// and only checks them loosely. On 4 MB hardware running a 1m image, those sectors can hold leftovers of an
// OTA upload staged there by 4m firmware, and starting the fallback AP from them crashes in the SDK
// (StoreProhibit in beacon allocation) on every boot. ESPHome keeps its own credentials, so resetting the
// SDK settings loses nothing.
static bool kauf_sdk_ssid_ok(const uint8_t *ssid, size_t len) {
  for (size_t i = 0; i < len && ssid[i] != 0; i++) {
    if (ssid[i] < 0x20 || ssid[i] == 0x7F)  // bytes 0x80 and up are allowed for non-ASCII names
      return false;
  }
  return true;
}

static bool kauf_sdk_settings_ok() {
  struct softap_config ap {};
  struct station_config st {};
  if (wifi_get_opmode_default() > STATIONAP_MODE)
    return false;
  if (wifi_softap_get_config_default(&ap)) {
    if (ap.ssid_len > 32 || ap.channel < 1 || ap.channel > 13 || ap.authmode >= AUTH_MAX ||
        ap.max_connection > 4 || ap.beacon_interval != 100 || !kauf_sdk_ssid_ok(ap.ssid, ap.ssid_len))
      return false;
  }
  if (wifi_station_get_config_default(&st)) {
    if (!kauf_sdk_ssid_ok(st.ssid, sizeof(st.ssid)))
      return false;
  }
  return true;
}

static void kauf_check_sdk_settings() {
  // system_restore() writes the defaults to flash, but the SDK keeps using the corrupt copy in RAM until the
  // next boot, so a restore always needs a restart. An RTC flag marks the boot after a restore so a check
  // that keeps failing can't restore and restart again: one restart at most, never a boot loop.
  static const uint32_t RESTORED_MAGIC = 0x52535444UL;
  auto pref = global_preferences->make_preference<uint32_t>(0x4B535253UL, false);
  uint32_t flag = 0;
  bool just_restored = pref.load(&flag) && flag == RESTORED_MAGIC;
  if (just_restored) {
    flag = 0;
    pref.save(&flag);
  }
  if (kauf_sdk_settings_ok())
    return;
  if (just_restored) {
    ESP_LOGE(TAG, "SDK Wi-Fi settings still look corrupt after restore");
    return;
  }
  ESP_LOGW(TAG, "SDK Wi-Fi settings are corrupt, restoring defaults and restarting");
  system_restore();
  flag = RESTORED_MAGIC;
  pref.save(&flag);
  delay(100);
  arch_restart();
}

// KAUF: corrupt settings the check above can't see would still crash the AP on every start. ESPHome doesn't
// use the SDK's saved settings, so reset them once on the third crash reset in a row. This counts crash
// resets themselves, not short boots: a device whose saved network is gone starts its AP, and so crashes,
// only after 2 minutes, past the point where safe mode counts a boot as good.
static void kauf_reset_sdk_settings_on_crash_loop() {
  uint32_t reason = system_get_rst_info()->reason;
  bool crashed = reason == REASON_WDT_RST || reason == REASON_EXCEPTION_RST || reason == REASON_SOFT_WDT_RST;
  // RTC-backed (in_flash false): survives resets, reads back invalid after power loss
  auto pref = global_preferences->make_preference<uint32_t>(0x4B534443UL, false);
  uint32_t crashes = 0;
  if (crashed && !pref.load(&crashes))
    crashes = 0;
  crashes = crashed ? crashes + 1 : 0;
  pref.save(&crashes);
  if (crashes == 3) {
    ESP_LOGW(TAG, "3 crash resets in a row, resetting SDK Wi-Fi settings and restarting");
    system_restore();  // like the check above, only takes effect after a restart
    delay(100);
    arch_restart();
  }
}

void kauf_check_sdk_wifi_settings() {
  kauf_reset_sdk_settings_on_crash_loop();
  kauf_check_sdk_settings();
}

}  // namespace esphome::wifi

#endif  // USE_ESP8266
#endif  // USE_WIFI
