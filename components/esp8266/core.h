#pragma once

#ifdef USE_ESP8266

#include <cstdint>

extern const uint8_t ESPHOME_ESP8266_GPIO_INITIAL_MODE[16];
extern const uint8_t ESPHOME_ESP8266_GPIO_INITIAL_LEVEL[16];

namespace esphome::esp8266 {

// KAUF: true if the flash chip itself is 4 MiB or larger, read from its JEDEC ID
// (capacity byte 0x16 = 4 MiB). Independent of the 1m/4m layout the firmware was built for.
bool flash_is_4m();

}  // namespace esphome::esp8266

#endif  // USE_ESP8266
