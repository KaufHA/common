#if defined(USE_ARDUINO) && !defined(USE_ESP32)

#include "ddp.h"
#include "esphome/core/log.h"

#include <cstdio>

namespace esphome {
namespace ddp {

ESPHOME_LOG_TAG(TAG, "ddp");
static const int PORT = 4048;

void DDPComponent::start_udp_() {
  if (!this->udp_) {
    this->udp_ = make_unique<WiFiUDP>();
  }

  ESP_LOGD(TAG, "Starting UDP listening for DDP on port %d.", PORT);
  if (!this->udp_->begin(PORT)) {
    ESP_LOGE(TAG, "Cannot bind DDP to port %d.", PORT);
    this->mark_failed();
  }
}

void DDPComponent::loop() {
  if (this->udp_) {
    std::vector<uint8_t> payload;

    while (uint16_t packet_size = this->udp_->parsePacket()) {
      payload.resize(packet_size);

      if (!this->udp_->read(&payload[0], payload.size())) {
        continue;
      }

      if (!this->process_(&payload[0], payload.size())) {
        continue;
      }

      if (this->stats_interval_ms_ != 0) {
        IPAddress ip = this->udp_->remoteIP();
        uint16_t port = this->udp_->remotePort();
        char source[32];
        snprintf(source, sizeof(source), "%u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], port);
        this->note_packet_(source, static_cast<uint16_t>(payload.size()));
      }
    }
  }

  this->check_timeouts_();
}

}  // namespace ddp
}  // namespace esphome

#endif  // USE_ARDUINO && !USE_ESP32
