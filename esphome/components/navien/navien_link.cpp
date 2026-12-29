#include <cstdio>

#include "esphome/core/log.h"

#include "navien_link.h"


namespace esphome {
namespace navien {

static const char *TAG = "navien.link";

NavienLink *NavienLink::get_instance(NavienUartI *uart) {
  static NavienLink *instance = nullptr;
  static NavienUartI *instance_uart = nullptr;
  if (instance == nullptr) {
    if (uart == nullptr) {
      ESP_LOGE(TAG, "NavienLink UART adapter required on first get_instance call");
      return nullptr;
    }
    instance = new NavienLink(uart);
    instance_uart = uart;
  } else if (uart != nullptr && instance_uart != uart) {
    ESP_LOGW(TAG, "Ignoring request to replace Navien UART adapter after initialization");
  }
  return instance;
}


bool NavienLink::should_log_(uint32_t &last_ms, bool &logged_once){
  uint32_t now = this->bus.get_current_time();
  if (logged_once && now - last_ms < LOG_THROTTLE_MS)
    return false;
  last_ms = now;
  logged_once = true;
  return true;
}


/**
 * Convert flow units to liters/min values
 * flow is reported as 0.1 liter units.
 */
float NavienLink::flow2lpm(uint8_t f){
  return (float)f / 10.f;
}

/**
 * Convert flow units to GPM values
 * flow is reported as 0.1 liter units
 */
float NavienLink::flow2gpm(uint8_t f){
  return (float)f / 37.8541f;
}

void NavienLink::print_buffer(const uint8_t *data, size_t len) {
  char buf[97];
  const size_t print_len = len > 32 ? 32 : len;
  for (size_t i = 0; i < print_len; i++) {
    snprintf(buf + (i * 3), sizeof(buf) - (i * 3), "%02X ", data[i]);
  }
  buf[print_len ? 3 * print_len - 1 : 0] = '\0';
  ESP_LOGD(TAG, "Buffer: %s", buf);
}

void NavienLink::parse_status_packet(const NAVIEN_PACKET &packet){
  const HEADER &hdr = packet.hdr;

  uint8_t expected_len = 0;
  switch (hdr.dst) {
  case PACKET_DST_WATER:
    expected_len = sizeof(WATER_DATA);
    break;
  case PACKET_DST_GAS:
    expected_len = sizeof(GAS_DATA);
    break;
  default:
    if (this->should_log_(this->last_unknown_log_ms, this->unknown_logged)) {
      ESP_LOGD(TAG, "Unhandled status packet SRC:0x%02X DST:0x%02X type 0x%02X len %u:",
               hdr.src, hdr.dst, hdr.sys_type, hdr.len);
      NavienLink::print_buffer(packet.raw_data, HDR_SIZE + hdr.len + 1);
    }
    break;
  }

  if (hdr.len < expected_len) {
    bool &logged = hdr.dst == PACKET_DST_WATER ? this->short_water_logged : this->short_gas_logged;
    if (!logged) {
      logged = true;
      ESP_LOGI(TAG, "Rejecting short status packet SRC:0x%02X DST:0x%02X: %u bytes, expected at least %u:",
               hdr.src, hdr.dst, hdr.len, expected_len);
      NavienLink::print_buffer(packet.raw_data, HDR_SIZE + hdr.len + 1);
    }
    return;
  }

  if (hdr.sys_type != this->unit_sys_type) {
    this->unit_sys_type = hdr.sys_type;
    ESP_LOGI(TAG, "Unit reports system type 0x%02X (SRC:0x%02X); sending commands with system type 0x%02X",
             hdr.sys_type, hdr.src, this->command_sys_type());
  }

  switch(hdr.dst){
  case PACKET_DST_WATER: {
    WATER_DATA water;
    std::memcpy(&water, packet.raw_data + HDR_SIZE, sizeof(water));
    ESP_LOGD(TAG, "SRC:0x%02X B8: 0x%02X, B32: 0x%02X, r_enabled: 0x%02X",
             hdr.src,
             water.unknown_06,
             water.unknown_32,
             water.recirculation_enabled);
    // Commands go to the primary unit, so only its reports can confirm them
    if (hdr.src == PACKET_SRC_STATUS)
      this->control_command.on_water(water);
    for (uint8_t i = 0; i < NAVIEN_CASCADE_MAX; ++i)
      if (visitors[i])
        visitors[i]->on_water(water, hdr.src);
    break;
  }
  case PACKET_DST_GAS: {
    GAS_DATA gas;
    std::memcpy(&gas, packet.raw_data + HDR_SIZE, sizeof(gas));
    ESP_LOGD(TAG, "SRC:0x%02X => Gas", hdr.src);
    if (hdr.src == PACKET_SRC_STATUS)
      this->control_command.on_gas(gas);
    for (uint8_t i = 0; i < NAVIEN_CASCADE_MAX; ++i)
      if (visitors[i])
        visitors[i]->on_gas(gas, hdr.src);
    break;
  }
  }
}



void NavienLink::parse_control_packet(const NAVIEN_PACKET &packet){
  const HEADER &hdr = packet.hdr;
  const bool from_other_controller = hdr.packet_marker == PACKET_MARKER &&
                                    hdr.src == PACKET_SRC_CONTROL &&
                                    hdr.dst == PACKET_DST_WATER &&
                                    hdr.direction == PACKET_DIR_CONTROL;
  if (!from_other_controller)
    return;

  const uint8_t body_offset = HDR_SIZE;
  const uint8_t body_len = NAVILINK_PRESENT[offsetof(HEADER, len)];
  const bool is_present = hdr.len == body_len &&
      std::memcmp(packet.raw_data + body_offset,
                  NAVILINK_PRESENT + body_offset, body_len) == 0;

  if (!this->other_navilink_installed && is_present) {
    ESP_LOGW(TAG, "Detected NAVILINK_PRESENT packet from another NaviLink device, will stop sending NAVILINK_PRESENT packets until rebooted");
    this->other_navilink_installed = true;
  }
}

void NavienLink::on_packet(const NAVIEN_PACKET &packet) {
  switch(packet.hdr.direction){
  case PACKET_DIR_STATUS:
    this->parse_status_packet(packet);
    break;
  case PACKET_DIR_CONTROL:
    if (packet.hdr.src != PACKET_SRC_CONTROL) {
      ESP_LOGD(TAG, "Control packet from SRC:0x%02X - we don't know how to handle it yet", packet.hdr.src);
      return;
    }
    this->parse_control_packet(packet);
    break;
  }
}

void NavienLink::on_error() {
  ESP_LOGD(TAG, "Notifying visitors of communication error");
  for (uint8_t i = 0; i < NAVIEN_CASCADE_MAX; ++i) {
    if (visitors[i])
      visitors[i]->on_error();
  }
}

void NavienLink::on_cmd(NavienBusI &bus) {
  // One packet per slot: a pending command goes first
  if (this->control_command.send(bus, this->command_sys_type()))
    return;

  /// Prevents collision with another NaviLink device on the bus.
  /// If we see a NAVILINK_PRESENT packet from another device, we skip
  /// sending our own presence packets.
  if (this->other_navilink_installed)
    return;

  /// Since there is no other NaviLink device on the bus,
  /// we should send our presence command to ensure the unit knows we're here.
  this->send_presence(bus);
}

void NavienLink::send_presence(NavienBusI &bus) {
  if (this->command_sys_type() == SYS_TYPE_NHB_H) {
    // NHB-H uses system type 0x04, so its precomputed presence frame has a different checksum.
    // https://github.com/htumanyan/navien/pull/91
    bus.send_raw(NAVILINK_PRESENT_NHB_H, sizeof(NAVILINK_PRESENT_NHB_H));
  } else {
    // Use the standard NaviLink presence frame (0x05) for all other system types.
    bus.send_raw(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  }
}

uint8_t NavienLink::command_sys_type() const {
  if (this->command_sys_type_override != 0)
    return this->command_sys_type_override;

  switch (this->unit_sys_type) {
  case SYS_TYPE_UNKNOWN:
  case SYS_TYPE_NPE:
  case SYS_TYPE_NCB_H:
    return SYS_TYPE_NPE;
  default:
    return this->unit_sys_type;
  }
}

}  // namespace navien
}  // namespace esphome
