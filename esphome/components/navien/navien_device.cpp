#include <cmath>
#include <string.h>

#include "navien_device.h"
#include "navien_link.h"

namespace esphome {
namespace navien {

static float t2c(uint8_t value) {
  return (float)value / 2.f;
}

static float flow2lpm(uint8_t value) {
  return (float)value / 10.f;
}

static float ot2c(uint8_t value) {
  if (value == 0x9E) {
    return NAN;
  }
  float sign = value & 0x80 ? -1 : 1;
  float mag = value & 0x7F;
  return sign * mag;
}

void NavienDevice::note_activity() {
  ++state.packet_revision;
  last_activity_packet_ = state.packet_revision;
  connected_ = true;
}

void NavienDevice::disconnect() {
  connected_ = false;
  state.water_valid = false;
  state.gas_valid = false;
  state.dhw_water_valid = false;
}

bool NavienDevice::queue_power(bool on, bool tokened, uint32_t now) {
  if (!connected_ || !link_) return false;
  power_command_.send(on, tokened, now);
  link_->send_cmd(&power_command_);
  return true;
}

bool NavienDevice::queue_temperature(float temp, bool space_heating, bool tokened, uint32_t now) {
  if (!connected_ || !link_) return false;
  NavienCmdTemperature &command = space_heating ? heating_command_ : dhw_command_;
  if (!command.send(temp, space_heating, tokened, now)) return false;
  link_->send_cmd(&command);
  return true;
}

bool NavienDevice::queue_recirculation(bool on, bool tokened, uint32_t now) {
  if (!connected_ || !link_) return false;
  recirculation_command_.send(on, tokened, now);
  link_->send_cmd(&recirculation_command_);
  return true;
}

bool NavienDevice::queue_hot_button() {
  if (!connected_ || !link_) return false;
  hot_button_.send();
  link_->send_cmd(&hot_button_);
  return true;
}

void NavienDevice::on_error() {
  state.water_valid = false;
  state.gas_valid = false;
  state.dhw_water_valid = false;
}

void NavienDevice::on_water(const WATER_DATA &water, uint8_t src) {
  if (src != PACKET_SRC_STATUS + this->src_) return;
  note_activity();

  this->state.hot_button_active = water.recirculation_enabled & RECIRC_STATUS_FLAG_HOTBUTTON_ON;

  this->state.power = water.system_power & POWER_STATUS_ON_OFF_MASK ? POWER_ON : POWER_OFF;
  if (this->state.device_type == NCB_H) {
    this->state.recirculation = RECIRC_UNKNOWN;
  } else if (water.system_status & SYS_STATUS_FLAG_RECIRC_INT_SCHEDULED) {
    this->state.recirculation = RECIRC_INT_SCHEDULED;
  } else if (water.system_status & SYS_STATUS_FLAG_RECIRC_EXT_SCHEDULED) {
    this->state.recirculation = RECIRC_EXT_SCHEDULED;
  } else if (this->state.hotbutton_mode_enabled) {
    this->state.recirculation = RECIRC_EXT_HOTBUTTON;
  } else {
    this->state.recirculation = RECIRC_OFF;
  }

  this->state.heating_mode = static_cast<DEVICE_HEATING_MODE>(water.heating_mode);
  this->state.operating_state = static_cast<OPERATING_STATE>(water.operating_state);
  this->state.water.boiler_active = water.boiler_active & 0x01;
  this->state.water.dhw_set_temp = t2c(water.dhw_set_temp);
  this->state.water.outlet_temp = t2c(water.outlet_temp);
  this->state.water.inlet_temp = t2c(water.inlet_temp);
  this->state.water.flow_lpm = flow2lpm(water.water_flow);
  this->state.water.utilization = water.operating_capacity * 0.5f;
  if (this->state.device_type == NCB_H) {
    this->state.water.recirc_running = water.system_power & RECIRCULATION_ON_OFF_MASK;
  } else {
    this->state.water.recirc_running =
        (water.heating_mode & HEATING_MODE_DOMESTIC_HOT_WATER_RECIRCULATING) ||
        (water.recirculation_enabled & RECIRC_STATUS_FLAG_HOTBUTTON_ON);
  }
  this->state.water.scheduled_recirc_allowed = water.recirculation_enabled & RECIRC_STATUS_FLAG_SCHEDULED_ON;
  this->state.water.error_code = water.error_code_hi << 8 | water.error_code_lo;
  this->state.water.error_level = water.error_level;
  if (this->state.device_type == NHB_H) {
    this->state.water.exhaust_temp = water.exhaust_temp;
    this->state.water.dhw_boiler_set_temp = t2c(water.dhw_boiler_set_temp);
  } else {
    this->state.water.exhaust_temp = NAN;
    this->state.water.dhw_boiler_set_temp = NAN;
  }
  ++state.water_revision;
  state.water_valid = true;
  state.dhw_water_valid = true;
}

void NavienDevice::on_gas(const GAS_DATA &gas, uint8_t src) {
  if (src != PACKET_SRC_STATUS + this->src_) return;
  note_activity();

  this->state.gas.dhw_set_temp = t2c(gas.dhw_set_temp);
  this->state.gas.outlet_temp = t2c(gas.outlet_temp);
  this->state.gas.inlet_temp = t2c(gas.inlet_temp);
  this->state.gas.sh_set_temp = t2c(gas.sh_set_temp);
  this->state.gas.sh_outlet_temp = t2c(gas.sh_outlet_temp);
  this->state.gas.sh_return_temp = t2c(gas.sh_return_temp);
  this->state.gas.outdoor_temp = ot2c(gas.outdoor_temp);
  DEVICE_TYPE device_type = static_cast<DEVICE_TYPE>(gas.device_type);
  if (this->state.device_type != device_type) this->state.dhw_water_valid = false;
  this->state.device_type = device_type;
  this->state.gas.heat_capacity = gas.heat_capacity * 0.5f;
  this->state.gas.total_dhw_usage = gas.cumulative_domestic_usage_cnt_hi << 8 | gas.cumulative_domestic_usage_cnt_lo;
  this->state.gas.total_operating_time = gas.total_operating_time_hi << 8 | gas.total_operating_time_lo;
  this->state.gas.accumulated_gas_usage = gas.cumulative_gas_hi << 8 | gas.cumulative_gas_lo;
  this->state.gas.current_gas_usage = gas.current_gas_hi << 8 | gas.current_gas_lo;
  this->state.gas.cumulative_dwh_usage_hours = gas.cumulative_dwh_usage_hours_hi << 8 | gas.cumulative_dwh_usage_hours_lo;
  this->state.gas.cumulative_sh_usage_hours = gas.cumulative_sh_usage_hours_hi << 8 | gas.cumulative_sh_usage_hours_lo;
  this->state.units = gas.system_status_2 & SYS_STATUS_2_DISPLAY_UNITS ? FARENHEIT : CELSIUS;
  this->state.days_since_install = gas.days_since_install_hi << 8 | gas.days_since_install_lo;
  this->state.cumulative_domestic_usage_cnt = gas.cumulative_domestic_usage_cnt_hi << 8 | gas.cumulative_domestic_usage_cnt_lo;
  this->state.hotbutton_mode_enabled = gas.system_status_2 & SYS_STATUS_2_HOTBUTTON_ENABLED;
  ++state.gas_revision;
  state.gas_valid = true;
}

NavienDevice::NavienDevice()
    : power_command_(&state), dhw_command_(&state), heating_command_(&state),
      recirculation_command_(&state), hot_button_(&state) {
}

}  // namespace navien
}  // namespace esphome