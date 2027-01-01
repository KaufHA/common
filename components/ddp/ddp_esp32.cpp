#ifdef USE_ESP32

#include "ddp.h"
#include "esphome/core/log.h"

#include <lwip/sockets.h>
#include <lwip/inet.h>

#include <array>
#include <cstdio>
#include <cerrno>

namespace esphome {
namespace ddp {

ESPHOME_LOG_TAG(TAG, "ddp");
static const int PORT = 4048;

void DDPComponent::start_udp_() {
  if (this->socket_ == nullptr) {
    this->socket_ = socket::socket_ip_loop_monitored(SOCK_DGRAM, IPPROTO_UDP);
  }
  if (this->socket_ == nullptr) {
    ESP_LOGE(TAG, "Socket create failed");
    this->mark_failed();
    return;
  }

  int enable = 1;
  this->socket_->setsockopt(SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));

  struct sockaddr_storage server_addr = {};
  socklen_t addr_len =
      socket::set_sockaddr_any((struct sockaddr *) &server_addr, sizeof(server_addr), PORT);

  int err = this->socket_->bind((struct sockaddr *) &server_addr, addr_len);
  if (err != 0) {
    ESP_LOGE(TAG, "Cannot bind DDP to port %d (err=%d).", PORT, errno);
    this->socket_ = nullptr;
    this->mark_failed();
    return;
  }

  ESP_LOGD(TAG, "Starting UDP listening for DDP on port %d.", PORT);
}

void DDPComponent::loop() {
  if (this->socket_ != nullptr && this->socket_->ready()) {
    int fd = this->socket_->get_fd();
    if (fd >= 0) {
      static constexpr size_t kMaxPacketSize = 1500;
      std::array<uint8_t, kMaxPacketSize> payload{};

      while (this->socket_ != nullptr && this->socket_->ready()) {
        struct sockaddr_storage client_addr = {};
        socklen_t addr_len = sizeof(client_addr);
        ssize_t len =
            recvfrom(fd, payload.data(), payload.size(), MSG_DONTWAIT, (struct sockaddr *) &client_addr, &addr_len);
        if (len < 0) {
          if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            ESP_LOGW(TAG, "recvfrom failed: %d", errno);
          }
          break;
        }
        if (len == 0) {
          break;
        }

        if (!this->process_(payload.data(), static_cast<uint16_t>(len))) {
          continue;
        }

        if (this->stats_interval_ms_ != 0) {
          char source[64];
          source[0] = '\0';
          if (client_addr.ss_family == AF_INET) {
            auto *addr = reinterpret_cast<struct sockaddr_in *>(&client_addr);
            const char *ip = inet_ntoa(addr->sin_addr);
            uint16_t port = ntohs(addr->sin_port);
            if (ip != nullptr) {
              snprintf(source, sizeof(source), "%s:%u", ip, port);
            }
          }
          this->note_packet_(source, static_cast<uint16_t>(len));
        }
      }
    }
  }

  this->check_timeouts_();
}

}  // namespace ddp
}  // namespace esphome

#endif  // USE_ESP32
