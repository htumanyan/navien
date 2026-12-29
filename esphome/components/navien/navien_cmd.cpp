#include "esphome/core/log.h"

#include "navien_bus.h"
#include "navien_device.h"

namespace esphome {
namespace navien {

static const char *TAG = "navien.cmd";

void NavienCommand::set_power(bool on) {
  packet[POWER] = on ? CMD_POWER_ON : CMD_POWER_OFF;
  attempts = MAX_ATTEMPTS;
}

bool NavienCommand::set_dhw_temperature(float celsius) {
  return set_temperature(DHW_TEMPERATURE, celsius);
}

bool NavienCommand::set_sh_temperature(float celsius) {
  return set_temperature(SH_TEMPERATURE, celsius);
}

bool NavienCommand::set_temperature(uint8_t offset, float celsius) {
  // Written so that NAN is rejected too
  if (!(celsius >= 1.0f && celsius <= 100.0f))
    return false;
  packet[offset] = static_cast<uint8_t>(celsius * 2 + 0.5f);  // Half-degree units
  attempts = MAX_ATTEMPTS;
  return true;
}

void NavienCommand::set_recirculation(bool on) {
  packet[FLAGS] &= ~(CMD_RECIRC_ON | CMD_RECIRC_OFF);
  packet[FLAGS] |= on ? CMD_RECIRC_ON : CMD_RECIRC_OFF;
  attempts = MAX_ATTEMPTS;
}

void NavienCommand::press_hot_button() {
  packet[FLAGS] |= CMD_HOT_BUTTON;
  hot_button_attempts = MAX_ATTEMPTS;
}

void NavienCommand::clear() {
  packet[POWER] = packet[DHW_TEMPERATURE] = packet[SH_TEMPERATURE] = packet[FLAGS] = 0;
  release_pending = false;
}

bool NavienCommand::settings_pending() const {
  return packet[POWER] || packet[DHW_TEMPERATURE] || packet[SH_TEMPERATURE] ||
         (packet[FLAGS] & ~CMD_HOT_BUTTON);
}

bool NavienCommand::hot_button_pending() const {
  return packet[FLAGS] & CMD_HOT_BUTTON;
}

bool NavienCommand::pending() const {
  return settings_pending() || hot_button_pending();
}

void NavienCommand::on_water(const WATER_DATA &water) {
  // A report that arrived before the latest request was sent says nothing about it
  if (hot_button_attempts != MAX_ATTEMPTS && (water.recirculation_enabled & RECIRC_STATUS_FLAG_HOTBUTTON_ON))
    packet[FLAGS] &= ~CMD_HOT_BUTTON;
  if (attempts == MAX_ATTEMPTS)
    return;

  const bool power = water.system_power & POWER_STATUS_ON_OFF_MASK;
  if (packet[POWER] == (power ? CMD_POWER_ON : CMD_POWER_OFF))
    packet[POWER] = 0;

  const bool recirculation = water.recirculation_enabled & RECIRC_STATUS_FLAG_SCHEDULED_ON;
  packet[FLAGS] &= ~(recirculation ? CMD_RECIRC_ON : CMD_RECIRC_OFF);

  // Combi units and boilers can report heating-loop values here, see on_gas().
  // Until the gas report has identified the unit we can't tell.
  const DEVICE_TYPE type = static_cast<DEVICE_TYPE>(device_type);
  if (type != NO_DEVICE && !has_space_heating(type) && packet[DHW_TEMPERATURE] == water.dhw_set_temp)
    packet[DHW_TEMPERATURE] = 0;
}

void NavienCommand::on_gas(const GAS_DATA &gas) {
  device_type = gas.device_type;
  if (attempts == MAX_ATTEMPTS)
    return;

  if (packet[SH_TEMPERATURE] == gas.sh_set_temp)
    packet[SH_TEMPERATURE] = 0;
  if (has_space_heating(static_cast<DEVICE_TYPE>(device_type)) && packet[DHW_TEMPERATURE] == gas.dhw_set_temp)
    packet[DHW_TEMPERATURE] = 0;
}

bool NavienCommand::send(NavienBusI &bus, uint8_t sys_type) {
  // Checked here rather than after sending, so the last attempt can still be confirmed
  if (hot_button_pending() && hot_button_attempts == 0) {
    ESP_LOGW(TAG, "Hot button not confirmed after %u attempts, giving up", (unsigned) MAX_ATTEMPTS);
    packet[FLAGS] &= ~CMD_HOT_BUTTON;
  }
  if (settings_pending() && attempts == 0) {
    ESP_LOGW(TAG, "Not confirmed after %u attempts, giving up: power 0x%02X, DHW 0x%02X, SH 0x%02X, flags 0x%02X",
             (unsigned) MAX_ATTEMPTS, packet[POWER], packet[DHW_TEMPERATURE], packet[SH_TEMPERATURE],
             packet[FLAGS]);
    packet[POWER] = packet[DHW_TEMPERATURE] = packet[SH_TEMPERATURE] = 0;
    packet[FLAGS] &= CMD_HOT_BUTTON;
  }

  const bool active = pending();
  if (!active && !release_pending)
    return false;
  release_pending = active;
  if (settings_pending())
    attempts--;

  if (hot_button_pending())
    hot_button_attempts--;

  packet[offsetof(HEADER, sys_type)] = sys_type;
  bus.send(packet, sizeof(packet));
  return true;
}

void NavienCmdPresence::send(NavienBusI &bus, uint8_t sys_type) {
  if (sys_type == SYS_TYPE_NHB_H) {
    // NHB-H uses system type 0x04, so its precomputed presence frame has a different checksum.
    // https://github.com/htumanyan/navien/pull/91
    bus.send_raw(NAVILINK_PRESENT_NHB_H, sizeof(NAVILINK_PRESENT_NHB_H));
  } else {
    // Use the standard NaviLink presence frame (0x05) for all other system types.
    bus.send_raw(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  }
}

}  // namespace navien
}  // namespace esphome
