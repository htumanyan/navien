#include <algorithm>
#include <cstdio>

#include "esphome/core/log.h"

#include "navien_bus.h"

namespace esphome {
namespace navien {

static const char *TAG = "navien.bus";
static const char *RAW_TAG = "navien.raw";

bool NavienBus::raw_log_enabled_() const {
#if defined(ESPHOME_LOG_LEVEL) && ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
  return true;
#else
  return this->raw_capture_;
#endif
}

uint8_t NavienBus::checksum(const uint8_t * buffer, uint8_t len, uint16_t seed){
  uint16_t result;

  if (len < 2) {
    result = 0x00;
  } else {
    result = 0xff;

    for (unsigned int i = 0; i < len; i++) {
      result = result << 1;

      if (result > 0xff) {
        result = (result & 0xff) ^ seed;
      }

      result = ((uint8_t)result) ^ (uint16_t)buffer[i];
    }
  }
  return result;
}

void NavienBus::process_packet() {
  const HEADER &header = this->recv_buffer.hdr;
  if (header.direction != PACKET_DIR_STATUS && header.direction != PACKET_DIR_CONTROL) {
    ESP_LOGE(TAG, "SRC:0x%02X DST:0x%02X Unknown packet direction: 0x%02X",
             header.src, header.dst, header.direction);
    if (this->visitor_ != nullptr)
      this->visitor_->on_error();
    return;
  }

  // In captured RS-485 traffic, the checksum seed follows the source address
  // (frame byte 2). The cascade master (PACKET_SRC_STATUS, 0x50) uses 0x4B
  // for both status (0x90) and control (0x10) frames. Captured frames from
  // the subordinate unit (0x51) and NaviLink (0x0F) use 0x62.
  //
  // Example: F7 02 50 51 10 03 40 00 03 8F is a master-to-subordinate
  // control frame. Seed 0x4B gives the captured 0x8F, while 0x62 gives 0xFB.
  // Some captured frames match both seeds, so always use the source address
  // to select one seed and reject the frame if its checksum does not match.
  uint16_t seed;
  if (header.src == PACKET_SRC_STATUS) {
    seed = CHECKSUM_SEED_4B;
  } else {
    seed = CHECKSUM_SEED_62;
  }

  const uint8_t calculated = checksum(this->recv_buffer.raw_data, HDR_SIZE + header.len, seed);
  const uint8_t received = this->recv_buffer.raw_data[HDR_SIZE + header.len];
  if (calculated != received) {
    ESP_LOGE(TAG, "SRC:0x%02X %s Packet checksum error: 0x%02X (calc) != 0x%02X (recv), seed=0x%02X",
             header.src, header.direction == PACKET_DIR_STATUS ? "Status" : "Control", calculated, received, seed);
    if (this->visitor_ != nullptr)
      this->visitor_->on_error();
    return;
  }

  if (this->visitor_ != nullptr) {
    this->reply_pending_ = true;
    this->visitor_->on_packet();
  }
}

void NavienBus::handle_idle() {
  if (!reply_pending_)
    return;

  const uint32_t idle_ms = uart->get_current_time() - last_rx_ms_;
  if (idle_ms >= TX_QUIET_MS) {
    reply_pending_ = false;
    if (visitor_ != nullptr)
      visitor_->on_cmd();
  }
}

bool NavienBus::seek_to_marker() {
  int available = uart->available();
  if (available < 0)
    return false;
  if (available == 0) {
    handle_idle();
    return false;
  }

  uint8_t junk[32];
  uint8_t junk_len = 0;
  bool found = false;
  uint8_t byte;
  do {
    if (!uart->peek_byte(&byte))
      break;
    if (byte == PACKET_MARKER) {
      found = true;
      break;
    }
    if (!uart->read_byte(&byte))
      break;

    if (junk_len < sizeof(junk))
      junk[junk_len++] = byte;
  } while (--available > 0);

  last_rx_ms_ = uart->get_current_time();
  if (!found && available > 0) {
    ESP_LOGW(TAG, "Failed to read UART while seeking marker");
    if (visitor_ != nullptr)
      visitor_->on_error();
  }
  if (junk_len)
    log_junk_(junk, junk_len);
  return found;
}

bool NavienBus::read_bytes_with_timeout(uint8_t expected) {
  const int available = uart->available();
  if (available < 0)
    return false;

  const bool incomplete = available < expected;
  if (incomplete && uart->get_current_time() - last_rx_ms_ < FRAME_TIMEOUT_MS)
    return false;

  // On timeout, consume the partial header or body for the raw log.
  const uint8_t count = incomplete ? available : expected;
  if (count > 0) {
    const bool success = uart->read_array(recv_buffer.raw_data + recv_size_, count);
    // A failed read may consume bytes, so restart the quiet interval either way.
    last_rx_ms_ = uart->get_current_time();
    if (!success) {
      ESP_LOGW(TAG, "Failed to read %u bytes", (unsigned) count);
      recv_state_ = ReceiveState::SEEKING_MARKER;
      if (visitor_ != nullptr)
        visitor_->on_error();
      return false;
    }

    recv_size_ += count;
  }

  if (incomplete) {
    ESP_LOGD(TAG, "Packet reception timed out");
    log_raw_("RX (incomplete)", recv_buffer.raw_data, recv_size_);
    recv_state_ = ReceiveState::SEEKING_MARKER;
    return false;
  }

  return true;
}

void NavienBus::receive() {
  if (uart == nullptr) {
    ESP_LOGE(TAG, "UART pointer is null; skipping receive");
    return;
  }

  do {
    switch (recv_state_) {
      case ReceiveState::SEEKING_MARKER:
        if (!seek_to_marker())
          return;

        recv_size_ = 0;
        recv_state_ = ReceiveState::RECEIVING_PACKET;
        // fall through

      case ReceiveState::RECEIVING_PACKET: {
        // Read and validate the header before using its payload length.
        if (recv_size_ < HDR_SIZE) {
          if (!read_bytes_with_timeout(HDR_SIZE))
            return;

          if (recv_buffer.hdr.len >= sizeof(recv_buffer.raw_data) - HDR_SIZE) {
            ESP_LOGW(TAG, "Rejecting oversized packet payload: %u bytes", (unsigned) recv_buffer.hdr.len);
            log_raw_("RX (bad length, header only)", recv_buffer.raw_data, HDR_SIZE);
            recv_state_ = ReceiveState::SEEKING_MARKER;
            break;
          }
        }

        // Read the payload and checksum together.
        if (!read_bytes_with_timeout(recv_buffer.hdr.len + 1))
          return;

        log_raw_("RX", recv_buffer.raw_data, recv_size_);
        process_packet();
        recv_state_ = ReceiveState::SEEKING_MARKER;
        break;
      }
    }
  } while (uart->available() > 0);
}

void NavienBus::send(uint8_t *data, uint8_t len) {
  if (len <= HDR_SIZE || len > 64 || !uart) return;

  data[len - 1] = checksum(data, len - 1, CHECKSUM_SEED_62);
  this->send_raw(data, len);
}

void NavienBus::send_raw(const uint8_t *data, uint8_t len) {
  if (len <= HDR_SIZE || len > 64 || !uart) return;

  this->log_raw_("TX", data, len);
  uart->write_array(data, len);
}

/**
 * One line per frame, e.g.
 *   [I][navien.raw]: RX 123456: F7 05 50 50 90 22 42 00 ... 87
 * The number is millis(), so gaps between frames can be measured.
 */
void NavienBus::log_raw_(const char *what, const uint8_t *data, size_t len) {
  if (!this->raw_log_enabled_())
    return;

  static const char HEX_DIGITS[] = "0123456789ABCDEF";
  char hex[3 * sizeof(NAVIEN_PACKET) + 1];
  const size_t n = std::min(len, sizeof(NAVIEN_PACKET));
  for (size_t i = 0; i < n; i++) {
    hex[3 * i] = HEX_DIGITS[data[i] >> 4];
    hex[3 * i + 1] = HEX_DIGITS[data[i] & 0x0F];
    hex[3 * i + 2] = ' ';
  }
  hex[n ? 3 * n - 1 : 0] = '\0';

  if (this->raw_capture_) {
    ESP_LOGI(RAW_TAG, "%s %u: %s", what, (unsigned) this->uart->get_current_time(), hex);
  } else {
    ESP_LOGD(RAW_TAG, "%s %u: %s", what, (unsigned) this->uart->get_current_time(), hex);
  }
}

void NavienBus::log_junk_(const uint8_t *data, size_t len) {
  this->log_raw_("RX (between frames)", data, len);
}

}  // namespace navien
}  // namespace esphome
