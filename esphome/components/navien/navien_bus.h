#pragma once

#include <cstddef>
#include <cstdint>

#include "navien_proto.h"

namespace esphome {
namespace navien {

/**
 * UART connectivity interface that abstracts away the details of UART
 * implementation, allowing the Navien bus reader to work across platforms.
 */
class NavienUartI {
 public:
  virtual uint32_t get_current_time() = 0;
  virtual int available() = 0;
  virtual uint8_t peek_byte(uint8_t *byte) = 0;
  virtual uint8_t read_byte(uint8_t *byte) = 0;
  virtual bool read_array(uint8_t *data, uint8_t len) = 0;
  virtual void write_array(const uint8_t *data, uint8_t len) = 0;
};

class NavienBusI {
 public:
  virtual ~NavienBusI() = default;

  /** Add the bus checksum to a mutable packet, then log and transmit it. */
  virtual void send(uint8_t *buffer, uint8_t len) = 0;

  /**
   * Log and transmit a packet whose checksum is already correct for its final
   * bytes, including its system type and payload.
   */
  virtual void send_raw(const uint8_t *buffer, uint8_t len) = 0;
};

class NavienBusVisitorI {
 public:
  virtual ~NavienBusVisitorI() = default;

  /**
   * Called synchronously after a complete packet with a supported direction
   * and valid checksum has been received. The packet is only valid for the
   * duration of this callback.
   */
  virtual void on_packet(const NAVIEN_PACKET &packet) = 0;

  /**
   * Called when packet processing or UART reading fails, including checksum
   * errors and unsupported packet directions. Oversized headers are rejected
   * before packet processing and do not invoke this callback.
   */
  virtual void on_error() = 0;

  /**
   * Called when a valid packet has been received and the bus is quiet for the
   * transmit interval. The visitor selects its next packet and sends it on the
   * given bus using NavienBusI::send() or NavienBusI::send_raw(), depending on
   * whether its checksum is already valid. It may send nothing when another
   * NaviLink is present.
   */
  virtual void on_cmd(NavienBusI &bus) = 0;
};

class NavienBus : public NavienBusI {
 public:
  NavienBus(NavienUartI *uart, NavienBusVisitorI *visitor) : uart(uart), visitor(visitor) {}

  void receive();

  void send(uint8_t *buffer, uint8_t len) override;
  void send_raw(const uint8_t *buffer, uint8_t len) override;

  /** Milliseconds, as told by the UART. Keeps the platform's clock out of the layers above. */
  uint32_t get_current_time() const { return this->uart->get_current_time(); }

  /**
   * Raw capture: every frame received or sent, and any bytes found between
   * frames, is logged as one hex line under the "navien.raw" tag. On a DEBUG
   * build that always happens (at DEBUG level). Enabling capture logs the
   * same lines at INFO, so it also works on an INFO build.
   */
  void set_raw_capture(bool enable) { this->raw_capture = enable; }
  bool is_raw_capture() const { return this->raw_capture; }

 protected:
  enum class ReceiveState : uint8_t { SEEKING_MARKER, RECEIVING_PACKET };
  bool seek_to_marker();
  bool read_bytes_with_timeout(uint8_t expected);
  void handle_idle();
  virtual void log_junk_(const uint8_t *data, size_t len);
  virtual void log_raw_(const char *what, const uint8_t *data, size_t len);

  /**
   * Calculate the packet checksum.
   * @param buffer - the input buffer for the checksum to be calculated on
   * @param len    - buffer length
   * @param seed   - the seed value. There are two known values, either CHECKSUM_SEED_4B or CHECKSUM_SEED_62
   */
  static uint8_t checksum(const uint8_t *buffer, uint8_t len, uint16_t seed);

  void process_packet();
  bool raw_log_enabled_() const;
  static constexpr uint32_t FRAME_TIMEOUT_MS = 100;
  static constexpr uint32_t TX_QUIET_MS = 20;
  static constexpr uint8_t TX_BUFFER_SIZE = 64;
  NavienUartI *uart;
  NavienBusVisitorI *visitor;
  ReceiveState recv_state = ReceiveState::SEEKING_MARKER;
  NAVIEN_PACKET recv_buffer;
  uint8_t recv_size = 0;
  uint32_t last_rx_ms = 0;
  bool raw_capture = false;
  bool reply_pending = false;
};

}  // namespace navien
}  // namespace esphome
