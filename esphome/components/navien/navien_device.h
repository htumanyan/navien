#pragma once

#include <list>

#include "navien_link_visitor.h"

namespace esphome {
namespace navien {

typedef enum _DEVICE_POWER_STATE {
  POWER_OFF,
  POWER_ON
} DEVICE_POWER_STATE;

typedef enum _DEVICE_RECIRC_MODE {
  RECIRC_UNKNOWN,
  RECIRC_OFF,
  RECIRC_EXT_HOTBUTTON,
  RECIRC_EXT_SCHEDULED,
  RECIRC_INT_SCHEDULED,
} DEVICE_RECIRC_MODE;

typedef enum _DEVICE_UNITS {
  CELSIUS,
  FARENHEIT
} DEVICE_UNITS;

typedef enum _DEVICE_HEATING_MODE {
  HEATING_MODE_IDLE = 0x00,
  HEATING_MODE_DOMESTIC_HOT_WATER_RECIRCULATING = 0x08,
  HEATING_MODE_SPACE_HEATING = 0x10,
  HEATING_MODE_DOMESTIC_HOT_WATER_DEMAND = 0x20,
  HEATING_MODE_DOMESTIC_HOT_WATER_INDIRECT = 0x40  // indirect tank heating, as reported by an NHB-110H
} DEVICE_HEATING_MODE;

//based on https://github.com/rudybrian/PyNavienSmartController
typedef enum _DEVICE_TYPE : uint8_t {
  NO_DEVICE,
  NPE,
  NCB,
  NHB,
  CAS_NPE,
  CAS_NHB,
  NFB,
  CAS_NFB,
  NFC,
  NPN,
  CAS_NPN,
  NPE2,
  CAS_NPE2,
  NCB_H,
  NVW,
  CAS_NVW,
  NHB_H,    // 16, reported by an NHB-110H
  // Newer models, not captured on the bus yet. 18, 19 and 23 are unused.
  CAS_NHB_H = 17,
  NFB700_C = 20,
  CAS_NFB700_C = 21,
  NCB700 = 22,
  NFB700_H = 24,
  CAS_NFB700_H = 25
} DEVICE_TYPE;

/**
 * True for models with space heating: combi boilers (NCB, NCB-H, NFC,
 * NCB700, NFB700-C) and boilers (NHB, NHB-H, NFB, NFB700-H and their
 * cascades). Their gas packet reports DHW and space-heating values separately,
 * while the water packet's temperatures can belong to the heating loop
 * (seen on NHB-H). See doc/combi_boilers.md.
 */
inline bool has_space_heating(DEVICE_TYPE type) {
  switch (type) {
    case NCB:
    case NHB:
    case CAS_NHB:
    case NFB:
    case CAS_NFB:
    case NFC:
    case NCB_H:
    case NHB_H:
    case CAS_NHB_H:
    case NFB700_C:
    case CAS_NFB700_C:
    case NCB700:
    case NFB700_H:
    case CAS_NFB700_H:
      return true;
    default:
      return false;
  }
}

//based on https://github.com/ificator/navien_ha
typedef enum _OPERATING_STATE {
  STANDBY = 0x14,
  DEMAND = 0x15,
  STARTUP = 0x20,
  PRE_PURGE_1 = 0x28,
  PRE_PURGE_2 = 0x29,
  PRE_IGNITION = 0x2A,
  IGNITION = 0x2B,
  FLAME_ON = 0x2C,
  RAMP_UP = 0x2D,
  ACTIVE_COMBUSTION = 0x33,
  WATER_ADJUSTMENT_VALVE_OPERATION = 0x34,
  FLAME_OFF = 0x3C,
  POST_PURGE_1 = 0x46,
  POST_PURGE_2 = 0x47,
  SHUTTING_DOWN = 0x48,
  DHW_WAIT = 0x49 //DHW Wait / Set Point Match depending on model
} OPERATING_STATE;

typedef struct NAVIEN_STATE {
  struct {
    float dhw_set_temp;
    float outlet_temp;
    float inlet_temp;
    float flow_lpm;
    uint8_t utilization;
    bool boiler_active;
    bool scheduled_recirc_allowed;
    bool recirc_running;
    uint16_t error_code;
    uint8_t error_level;
    float exhaust_temp;        // NHB-H only, NAN otherwise
    float dhw_boiler_set_temp; // NHB-H only, NAN otherwise
  } water;
  struct {
    float dhw_set_temp;
    float outlet_temp;
    float inlet_temp;
    uint16_t accumulated_gas_usage;
    uint16_t current_gas_usage;
    float sh_set_temp;
    float sh_outlet_temp; // combi (and space heat?) models
    float sh_return_temp; // combi (and space heat?) models
    float outdoor_temp;
    uint8_t heat_capacity;
    uint16_t total_dhw_usage;
    uint16_t total_operating_time;
    uint16_t cumulative_dwh_usage_hours;
    uint16_t cumulative_sh_usage_hours;
    uint16_t cumulative_domestic_usage_cnt;
    uint16_t days_since_install;
  } gas;
  uint16_t cumulative_domestic_usage_cnt;
  uint16_t days_since_install;
  OPERATING_STATE operating_state;
  DEVICE_HEATING_MODE heating_mode;
  DEVICE_TYPE device_type;
  DEVICE_POWER_STATE power;
  DEVICE_RECIRC_MODE recirculation;
  DEVICE_UNITS units;
  bool hotbutton_mode_enabled;  // From GAS packet - true if HotButton mode is configured
  uint32_t packet_revision;
  uint32_t water_revision;
  uint32_t gas_revision;
  bool water_valid;
  bool gas_valid;
  bool dhw_water_valid;
  bool hot_button_active;
} NAVIEN_STATE;

class NavienLink;

class NavienDevice : public NavienLinkVisitorI {
 public:
  NavienDevice();
  NavienDevice(const NavienDevice &) = delete;
  NavienDevice &operator=(const NavienDevice &) = delete;
  void set_src(uint8_t src) { src_ = src; }
  void set_link(NavienLink *link) override { link_ = link; }
  void on_water(const WATER_DATA &water, uint8_t src) override;
  void on_gas(const GAS_DATA &gas, uint8_t src) override;
  void on_error() override;

  bool is_connected() const { return connected_; }
  bool has_water_data() const { return state.water_valid; }
  bool has_gas_data() const { return state.gas_valid; }
  bool queue_power(bool on, bool tokened, uint32_t now);
  bool queue_temperature(float temp, bool space_heating, bool tokened, uint32_t now);
  bool queue_recirculation(bool on, bool tokened, uint32_t now);
  bool queue_hot_button();

 protected:
  NAVIEN_STATE state = {};
  uint8_t src_ = 0;

 private:
  static constexpr uint32_t CONNECTION_PACKET_BUDGET = 300;
  uint32_t last_activity_packet_ = 0;
  bool connected_ = false;
  NavienLink *link_ = nullptr;

  NavienCmdPower power_command_;
  NavienCmdTemperature dhw_command_;
  NavienCmdTemperature heating_command_;
  NavienCmdRecirculation recirculation_command_;
  NavienCmdEvent hot_button_;
  void note_activity();
  void disconnect();
};

}  // namespace navien
}  // namespace esphome