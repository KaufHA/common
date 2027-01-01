#if defined(USE_ARDUINO) || defined(USE_ESP32)

#include "ddp.h"
#include "ddp_light_target.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cstring>

namespace esphome {
namespace ddp {

ESPHOME_LOG_TAG(TAG, "ddp");

DDPComponent::DDPComponent() {}
DDPComponent::~DDPComponent() {}

void DDPComponent::setup() {
  if (!this->targets_.empty()) {
    this->start_udp_();
  }
}

void DDPComponent::add_target(DDPLightTarget *target) {
  this->targets_.push_back(target);
}

void DDPComponent::check_timeouts_() {
  for (auto *target : this->targets_) {
    target->check_timeout();
  }
}

void DDPComponent::note_packet_(const char *source, uint16_t size) {
  if (this->stats_interval_ms_ == 0) {
    return;
  }
  this->stats_packets_++;
  this->last_packet_size_ = size;
  if (source != nullptr && source[0] != '\0') {
    std::strncpy(this->last_source_, source, sizeof(this->last_source_) - 1);
    this->last_source_[sizeof(this->last_source_) - 1] = '\0';
    this->have_source_ = true;
  }

  uint32_t now = millis();
  if (this->stats_last_ms_ == 0) {
    this->stats_last_ms_ = now;
    return;
  }

  uint32_t elapsed = now - this->stats_last_ms_;
  if (elapsed < this->stats_interval_ms_) {
    return;
  }

  uint32_t pps = (this->stats_packets_ * 1000) / elapsed;
  if (this->have_source_) {
    ESP_LOGD(TAG, "DDP stats: %u pps, last %u bytes from %s", pps, this->last_packet_size_, this->last_source_);
  } else {
    ESP_LOGD(TAG, "DDP stats: %u pps, last %u bytes", pps, this->last_packet_size_);
  }

  this->stats_packets_ = 0;
  this->stats_last_ms_ = now;
}

bool DDPComponent::process_(const uint8_t *payload, uint16_t size) {
  // size under 10 means we don't even receive a valid header.
  // size under 13 means we don't have enough for even 1 pixel.
  if (size < 13) {
    ESP_LOGE(TAG, "Invalid DDP packet received, too short (size=%d)", size);
    return false;
  }

  // ignore packet if data offset != [00 00 00 00].
  if (payload[4] || payload[5] || payload[6] || payload[7]) {
    ESP_LOGE(TAG, "Ignoring DDP Packet with non-zero data offset.");
    return false;
  }

  ESP_LOGV(TAG,
           "DDP packet received (size=%d): - %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x [%02x %02x %02x]",
           size, payload[0], payload[1], payload[2], payload[3], payload[4], payload[5], payload[6], payload[7],
           payload[8], payload[9], payload[10], payload[11], payload[12]);

  uint16_t used = 10;

  for (auto *target : this->targets_) {
    if (used >= size) {
      return false;
    }
    uint16_t new_used = target->process_(payload, size, used);
    if (new_used == 0) {
      return false;
    }
    used += new_used;
  }

  return true;
}

}  // namespace ddp
}  // namespace esphome

#endif  // USE_ARDUINO || USE_ESP32
