#pragma once

#include "navien_proto.h"

namespace esphome {
namespace navien {

class NavienBusI;

/**
 * Everything we currently want the heater to change, kept as the control packet
 * that asks for it.
 *
 * The setters write into the packet, and it is resent until the primary unit has
 * reported every setting in it, or until the attempts run out. A reported setting
 * is removed from the packet right away. When none is left, a single all-zero
 * packet is sent.
 *
 * The hot button counts its own attempts: it is a press rather than a value, so
 * other requests must not prolong it.
 *
 * This class knows nothing about the link or its visitors: Navien calls the
 * setters, and NavienLink feeds it reports and decides when it may send.
 */
class NavienCommand {
 public:
  /**
   * How many times the packet is sent after the latest request. Transmit slots
   * are about 200 ms apart, so this is roughly 4 seconds.
   */
  static constexpr uint8_t MAX_ATTEMPTS = 20;

  void set_power(bool on);
  /** Setpoints are in deg C. Return false, changing nothing, when out of range. */
  bool set_dhw_temperature(float celsius);
  bool set_sh_temperature(float celsius);
  void set_recirculation(bool on);
  void press_hot_button();

  /** Forget everything, e.g. because the heater went away. */
  void clear();
  bool pending() const;

  /** Reports from the primary unit. They confirm settings that were already sent. */
  void on_water(const WATER_DATA &water);
  void on_gas(const GAS_DATA &gas);

  /** Send the next packet. Return false when there is nothing to send. */
  bool send(NavienBusI &bus, uint8_t sys_type);

 private:
  // Bytes of the packet that hold settings, 0 = no change
  static constexpr uint8_t POWER = 8;
  static constexpr uint8_t DHW_TEMPERATURE = 9;
  static constexpr uint8_t SH_TEMPERATURE = 10;
  static constexpr uint8_t FLAGS = 11;  // Recirculation and hot button

  bool set_temperature(uint8_t offset, float celsius);
  bool settings_pending() const;  // Everything but the hot button
  bool hot_button_pending() const;

  // The system type and the checksum are filled in on every send
  uint8_t packet[19] = {PACKET_MARKER, SYS_TYPE_NPE, PACKET_SRC_CONTROL, PACKET_SRC_STATUS, PACKET_DIR_CONTROL, 0x0C, 0x4F};

  // Sends left, MAX_ATTEMPTS = the latest request was not sent yet
  uint8_t attempts = 0;
  uint8_t hot_button_attempts = 0;

  bool release_pending = false;
  uint8_t device_type = 0;  // DEVICE_TYPE, from the gas report
};

/** Tells the unit that a NaviLink is connected. Sent when no command is pending. */
class NavienCmdPresence {
 public:
  /** Send the precomputed NHB-H presence frame for 0x04 and the NPE frame otherwise. */
  void send(NavienBusI &bus, uint8_t sys_type);
};

}  // namespace navien
}  // namespace esphome
