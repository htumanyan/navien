#pragma once

#include <algorithm>
#include <cinttypes>
#include <cstring>

#include "navien_bus.h"
#include "navien_cmd.h"
#include "navien_link_visitor.h"

namespace esphome {
namespace navien {


/**
 * Encapsulates the knowledge of Navien protocol, relies on the bus for connectivity
 * and calls the methods of NavienLinkVisitor callback when receives respective packets.
 *
 * See doc/architecture.md for a class diagram and how the layers work together.
 */
class NavienLink : private NavienBusVisitorI {
public:
  static NavienLink* get_instance(NavienUartI* uart = nullptr);
public:
  static const uint8_t NAVIEN_CASCADE_MAX = 16;
  NavienLink(NavienUartI* uart) : bus(uart, this) {
    memset(visitors, 0, sizeof(visitors));
  }

  /** Read what has arrived, notify the visitors, and send when it is our turn. */
  void receive() { this->bus.receive(); }

  /** See NavienBus::set_raw_capture(). */
  void set_raw_capture(bool enable) { this->bus.set_raw_capture(enable); }

  /**
   * Register a visitor to receive callbacks when packets are received.
   * @param visitor - pointer to the visitor instance
   * @param src - index in the visitor array (0-15), defaults to 0
   */
  void add_visitor(NavienLinkVisitorI *visitor, uint8_t src = 0) {
    if (visitor != nullptr && src < NAVIEN_CASCADE_MAX) {
      this->visitors[src] = visitor;
    }
  }

  /**
   * Returns true if connected, otherwise false.
   *
  bool is_connected(){return this->connected;}
  */

  /**
   * Returns true if we're sharing the RS485 bus with another NaviLink-like device, otherwise false.
   */
  bool is_other_navilink_installed(){return this->other_navilink_installed;}

  /**
   * System type byte (header byte 1) from the unit's status packets,
   * SYS_TYPE_UNKNOWN until the first valid status packet.
   */
  uint8_t get_unit_sys_type() const { return this->unit_sys_type; }

  /**
   * Force the system type byte used in our control packets.
   * 0 (default) picks it automatically from the unit's status packets,
   * see command_sys_type().
   */
  void set_command_sys_type(uint8_t sys_type) { this->command_sys_type_override = sys_type; }

  /**
   * System type byte our control packets will carry.
   */
  uint8_t command_sys_type() const;

  /**
   * The settings to be sent to the primary unit. The link sends them when the
   * bus allows it.
   */
  NavienCommand &command() { return this->control_command; }

public:
  // Debug helper to print hex buffers
  static void print_buffer(const uint8_t *data, size_t length);

  static uint8_t t2f(uint8_t);
  static float flow2gpm(uint8_t f);
  static float t2c(uint8_t);
  static float flow2lpm(uint8_t f);
  static float ot2c(uint8_t);

protected:
  // Called when we observe a control packet from another
  // control device (not us).
  void parse_control_packet(const NAVIEN_PACKET &packet);

  // Called when we receive a status packet from Navien device
  void parse_status_packet(const NAVIEN_PACKET &packet);

protected:
  // Dispatches a validated packet according to its direction.
  void on_packet(const NAVIEN_PACKET &packet) override;
  void on_error() override;
  void on_cmd(NavienBusI &bus) override;

  // Tells the unit that a NaviLink is connected. Sent when no command is pending.
  void send_presence(NavienBusI &bus);

protected:
  NavienBus bus;

  // Callback to be called when various packet types
  // are received
  // Visitor array for callbacks
  NavienLinkVisitorI *visitors[NAVIEN_CASCADE_MAX];

  // Flag indicating if we've seen control packets that we didn't send, which means an actual NaviLink is also present
  bool other_navilink_installed = false;

  // What we want the primary unit to change
  NavienCommand control_command;

  // System type byte reported by the unit, and an optional user override for
  // the one we send (0 = automatic).
  uint8_t unit_sys_type = SYS_TYPE_UNKNOWN;
  uint8_t command_sys_type_override = 0;

  // Rate limit for warnings about malformed or unexpected frames.
  static constexpr uint32_t LOG_THROTTLE_MS = 60000;
  uint32_t last_unknown_log_ms = 0;
  bool unknown_logged = false;
  // Short status packets are a property of the model: reported once per type.
  bool short_water_logged = false;
  bool short_gas_logged = false;

  bool should_log_(uint32_t &last_ms, bool &logged_once);
};


}  // namespace navien
}  // namespace esphome
