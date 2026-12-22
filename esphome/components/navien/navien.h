#pragma once

#include <cinttypes>
#include <list>

#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/log.h"
#include "esphome/core/version.h"
#include "esphome/components/button/button.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart.h"

#ifdef USE_CLIMATE
#include "esphome/components/climate/climate.h"
#endif

#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif

#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif

#ifdef USE_WATER_HEATER
#include "water_heater/navien_water_heater.h"
#endif

#include "navien_link.h"
#include "navien_proto.h"

namespace esphome {
namespace navien {

// Entity name for a "%s" log argument. ESPHome 2026.11.0 deprecates
// get_name() and name_.c_str() (both removed in 2027.5.0) in favor of
// get_log_name(), which older releases don't have.
inline const char *navien_log_name(const EntityBase *entity) {
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 11, 0)
  return LOG_STR_ARG(entity->get_log_name());
#else
  return entity->get_name().c_str();
#endif
}


  typedef enum _DEVICE_POWER_STATE{
    POWER_OFF,
    POWER_ON
  } DEVICE_POWER_STATE;

  
  typedef enum _DEVICE_RECIRC_MODE{
    RECIRC_UNKNOWN,
    RECIRC_OFF,
    RECIRC_EXT_HOTBUTTON,
    RECIRC_EXT_SCHEDULED,
    RECIRC_INT_SCHEDULED,
  } DEVICE_RECIRC_MODE;

  typedef enum _DEVICE_UNITS{
    CELSIUS,
    FARENHEIT
  } DEVICE_UNITS;

  typedef enum _DEVICE_HEATING_MODE{
    HEATING_MODE_IDLE = 0x00,
    HEATING_MODE_DOMESTIC_HOT_WATER_RECIRCULATING = 0x08,
    HEATING_MODE_SPACE_HEATING = 0x10,
    HEATING_MODE_DOMESTIC_HOT_WATER_DEMAND = 0x20,
    HEATING_MODE_DOMESTIC_HOT_WATER_INDIRECT = 0x40  // indirect tank heating, as reported by an NHB-110H
  } DEVICE_HEATING_MODE;


  //based on https://github.com/rudybrian/PyNavienSmartController
  typedef enum _DEVICE_TYPE{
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
    CAS_NHB_H    = 17,
    NFB700_C     = 20,
    CAS_NFB700_C = 21,
    NCB700       = 22,
    NFB700_H     = 24,
    CAS_NFB700_H = 25
  } DEVICE_TYPE;

  /**
   * True for models with space heating: combi boilers (NCB, NCB-H, NFC,
   * NCB700, NFB700-C) and boilers (NHB, NHB-H, NFB, NFB700-H and their
   * cascades). Their gas packet reports DHW
   * and space-heating values separately, while the water packet's temperatures
   * can belong to the heating loop (seen on NHB-H). See doc/combi_boilers.md.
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
  typedef enum _OPERATING_STATE{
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

  typedef struct{
    struct{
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
    struct{
      float  dhw_set_temp;
      float  outlet_temp;
      float  inlet_temp;
      uint16_t accumulated_gas_usage;
      uint16_t current_gas_usage;
      float  sh_set_temp;
      float  sh_outlet_temp; // combi (and space heat?) models
      float  sh_return_temp; // combi (and space heat?) models
      float  outdoor_temp;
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
    std::string controller_version;
    std::string panel_version;
    OPERATING_STATE operating_state;
    DEVICE_HEATING_MODE heating_mode;
    DEVICE_TYPE device_type;
    DEVICE_POWER_STATE  power;
    DEVICE_RECIRC_MODE  recirculation;
    DEVICE_UNITS        units;
    bool hotbutton_mode_enabled;  // From GAS packet - true if HotButton mode is configured
  } NAVIEN_STATE;


  // Forward declaration

  class NavienBase : public NavienLinkVisitorI {
  public:
    NavienBase();

    virtual void setup();

    void set_uart(esphome::uart::UARTComponent* uart) { uart_ = uart; }
    void set_src(uint8_t src) { src_ = src; }
    // Force the system type byte of outgoing commands (0 = automatic)
    void set_command_sys_type(uint8_t sys_type) { command_sys_type_ = sys_type; }
    // Log every RS-485 frame at INFO (see NavienLink::set_raw_capture)
    void set_raw_capture(bool enable);
    // 0 = auto (navilink on original NPE-A units, legacy otherwise), 1 = legacy, 2 = navilink
    void set_command_mode(uint8_t mode) { command_mode_ = mode; }

    void send_turn_on_cmd();
    void send_turn_off_cmd();
    void send_hot_button_cmd();
    void send_dhw_set_temp_cmd(float temp);
    void send_sh_set_temp_cmd(float temp);  // combi / boiler units, deg C
    void send_scheduled_recirculation_on_cmd();
    void send_scheduled_recirculation_off_cmd();
  protected:
    void track_recirc_target_(int8_t target);
    void check_recirc_target_(bool allowed);
    static constexpr uint32_t RECIRC_CONFIRM_MS = 8000;
    static constexpr uint8_t RECIRC_MAX_RETRIES = 3;
    int8_t recirc_target_{-1};
    uint32_t recirc_cmd_ms_{0};
    uint8_t recirc_retries_{0};
  public:

  public:
    void set_dhw_set_temp_sensor(sensor::Sensor *sensor) { dhw_set_temp_sensor = sensor; }
    void set_inlet_temp_sensor(sensor::Sensor *sensor) { inlet_temp_sensor = sensor; }
    void set_outlet_temp_sensor(sensor::Sensor *sensor) { outlet_temp_sensor = sensor; }
    void set_gas_dhw_set_temp_sensor(sensor::Sensor *sensor) { gas_dhw_set_temp_sensor = sensor; }
    void set_gas_inlet_temp_sensor(sensor::Sensor *sensor) { gas_inlet_temp_sensor = sensor; }
    void set_gas_outlet_temp_sensor(sensor::Sensor *sensor) { gas_outlet_temp_sensor = sensor; }
    void set_water_flow_sensor(sensor::Sensor *sensor) { water_flow_sensor = sensor; }
    void set_water_utilization_sensor(sensor::Sensor *sensor) { water_utilization_sensor = sensor; }
    void set_recirc_running_sensor(binary_sensor::BinarySensor *sensor) { recirc_running_sensor = sensor; }
    void set_gas_total_sensor(sensor::Sensor *sensor) { gas_total_sensor = sensor; }
    void set_gas_current_sensor(sensor::Sensor *sensor) { gas_current_sensor = sensor; }
    void set_device_type_sensor(text_sensor::TextSensor *sensor) { device_type_sensor = sensor; }
    void set_operating_state_sensor(text_sensor::TextSensor *sensor) { operating_state_sensor = sensor; }
    void set_real_time(bool rt){this->is_rt = rt;}

    void set_heating_mode_sensor(text_sensor::TextSensor *sensor) { heating_mode_sensor = sensor; }
    void set_conn_status_sensor(binary_sensor::BinarySensor *sensor) { conn_status_sensor = sensor; }
    void set_recirc_mode_sensor(text_sensor::TextSensor *sensor) { recirc_mode_sensor = sensor; }
    void set_command_mode_sensor(text_sensor::TextSensor *sensor) { command_mode_sensor = sensor; }
    void set_sh_set_temp_sensor(sensor::Sensor *sensor) { sh_set_temp_sensor = sensor; }
    void set_sh_outlet_temp_sensor(sensor::Sensor *sensor) { sh_outlet_temp_sensor = sensor; }
    void set_sh_return_temp_sensor(sensor::Sensor *sensor) { sh_return_temp_sensor = sensor; }
    void set_outdoor_temp_sensor(sensor::Sensor *sensor) { outdoor_temp_sensor = sensor; }
    void set_exhaust_temp_sensor(sensor::Sensor *sensor) { exhaust_temp_sensor = sensor; }
    void set_dhw_boiler_set_temp_sensor(sensor::Sensor *sensor) { dhw_boiler_set_temp_sensor = sensor; }
    void set_heat_capacity_sensor(sensor::Sensor *sensor) { heat_capacity_sensor = sensor; } 
    void set_boiler_active_sensor(binary_sensor::BinarySensor *sensor) { boiler_active_sensor = sensor; } 
    void set_days_since_install_sensor(sensor::Sensor *sensor) { days_since_install_sensor = sensor; }
    void set_total_dhw_usage_sensor(sensor::Sensor *sensor) { total_dhw_usage_sensor = sensor; }
    void set_total_operating_time_sensor(sensor::Sensor *sensor) { total_operating_time_sensor = sensor; }
    void set_controller_version_sensor(text_sensor::TextSensor *sensor) { controller_version_sensor = sensor; }
    void set_panel_version_sensor(text_sensor::TextSensor *sensor) { panel_version_sensor = sensor; }
    void set_cumulative_dwh_usage_hours_sensor(sensor::Sensor *sensor) { cumulative_dwh_usage_hours_sensor = sensor; }
    void set_cumulative_sh_usage_hours_sensor(sensor::Sensor *sensor) { cumulative_sh_usage_hours_sensor = sensor; }
    void set_cumulative_domestic_usage_cnt_sensor(sensor::Sensor *sensor) { cumulative_domestic_usage_cnt_sensor = sensor; }
    void set_other_navilink_installed_sensor(binary_sensor::BinarySensor *sensor) { other_navilink_installed_sensor = sensor; }
    void set_error_code_sensor(sensor::Sensor * sensor) { error_code_sensor = sensor; }
    void set_error_level_sensor(sensor::Sensor *sensor) { error_level_sensor = sensor; }

#ifdef USE_SWITCH
    /**
     * Sets the power switch component that will be notified of power
     * state changes, i.e. if the unit goes off, Navien will update the switch to reflect that
     */
    void set_power_switch(switch_::Switch * ps){power_switch = ps;}

    /**
     * Sets the allow recirculation switch component that will be notified of
     * when scheduled recirculation is active or inactive
     */
    void set_allow_recirc_switch(switch_::Switch * rs){allow_recirc_switch = rs;}
#endif

#ifdef USE_CLIMATE
    void set_climate(climate::Climate * c){climate = c;}
#endif

#ifdef USE_WATER_HEATER
    void set_water_heater(NavienWaterHeater * w){water_heater = w;}
#endif

  protected:
    /**
     * Sensor definitions
     */

    sensor::Sensor *dhw_set_temp_sensor = nullptr;
    sensor::Sensor *outlet_temp_sensor = nullptr;
    sensor::Sensor *inlet_temp_sensor = nullptr;
    sensor::Sensor *gas_dhw_set_temp_sensor = nullptr;
    sensor::Sensor *gas_outlet_temp_sensor = nullptr;
    sensor::Sensor *gas_inlet_temp_sensor = nullptr;
    sensor::Sensor *water_flow_sensor = nullptr;
    sensor::Sensor *water_utilization_sensor = nullptr;
    sensor::Sensor *gas_total_sensor = nullptr;
    sensor::Sensor *gas_current_sensor = nullptr;
    sensor::Sensor *sh_set_temp_sensor = nullptr;
    sensor::Sensor *sh_outlet_temp_sensor = nullptr;
    sensor::Sensor *sh_return_temp_sensor = nullptr;
    sensor::Sensor *outdoor_temp_sensor = nullptr;
    sensor::Sensor *exhaust_temp_sensor = nullptr;
    sensor::Sensor *dhw_boiler_set_temp_sensor = nullptr;
    sensor::Sensor *heat_capacity_sensor = nullptr;
    sensor::Sensor *total_dhw_usage_sensor = nullptr;
    sensor::Sensor *total_operating_time_sensor = nullptr;
    sensor::Sensor *cumulative_dwh_usage_hours_sensor = nullptr;
    sensor::Sensor *cumulative_sh_usage_hours_sensor = nullptr;
    sensor::Sensor *cumulative_domestic_usage_cnt_sensor = nullptr;
    sensor::Sensor *days_since_install_sensor = nullptr;
    sensor::Sensor *error_code_sensor = nullptr;
    sensor::Sensor *error_level_sensor = nullptr;

    text_sensor::TextSensor *controller_version_sensor = nullptr;
    text_sensor::TextSensor *panel_version_sensor = nullptr;
    text_sensor::TextSensor *heating_mode_sensor = nullptr;
    text_sensor::TextSensor *device_type_sensor = nullptr;
    text_sensor::TextSensor *operating_state_sensor = nullptr;
    text_sensor::TextSensor *recirc_mode_sensor = nullptr;
    text_sensor::TextSensor *command_mode_sensor = nullptr;

    binary_sensor::BinarySensor *boiler_active_sensor = nullptr;
    binary_sensor::BinarySensor *conn_status_sensor = nullptr;
    binary_sensor::BinarySensor *recirc_running_sensor = nullptr;
    binary_sensor::BinarySensor *other_navilink_installed_sensor = nullptr;

#ifdef USE_SWITCH
    switch_::Switch *power_switch = nullptr;
    switch_::Switch *allow_recirc_switch = nullptr;
#endif

#ifdef USE_CLIMATE
    climate::Climate *climate = nullptr;
#endif

#ifdef USE_WATER_HEATER
    NavienWaterHeater *water_heater = nullptr;
#endif

    NavienLink *navien_link_;
    uint8_t command_mode_{0};
    esphome::uart::UARTComponent* uart_;
    uint8_t src_;
    uint8_t command_sys_type_ = 0;
    bool raw_capture_ = false;
    bool is_rt;
  };

  class Navien : public PollingComponent, public NavienBase {
  public:
    Navien() {
      updated_cnt = 0;
      received_cnt = 0;
      is_connected = false;
      navien_link_ = nullptr;
    }

    virtual float get_setup_priority() const { return setup_priority::HARDWARE; }
    virtual void setup() override;
    void loop() override;
    void update() override;
    void dump_config() override;

    // Read-only access for lambdas, e.g. a template number that shows the
    // unit's reported SH setpoint (deg C). has_data() is false until the
    // first status packet, when every value is still its zero default.
    float get_sh_set_temp_c() const { return state.gas.sh_set_temp; }
    bool has_data() const { return is_connected; }

    DEVICE_TYPE get_device_type() const { return state.device_type; }
    bool is_space_heating_device() const { return has_space_heating(state.device_type); }

#ifdef USE_NUMBER
    void set_sh_set_temp_number(number::Number *n) { sh_set_temp_number = n; }
#endif

  protected:
    // Debug helper to print hex buffers
    static void print_buffer(const uint8_t *data, size_t length);

  protected:
    /**
     * Helper functions to be used for updating sensor states either in real time or
     * on timer if used in a polling component
     */
    virtual void update_water_sensors();
    virtual void update_gas_sensors();

    /**
     * Helper function to convert operating state enum to string
     */
    static std::string op_state_to_str(OPERATING_STATE state);

    /**
     * Helper function to convert heating mode enum to string
     */
    static std::string heat_mode_to_str(DEVICE_HEATING_MODE mode);

    /**
     * Helper function to convert device type enum to string
     */
    static std::string device_type_to_str(DEVICE_TYPE type);

    /**
     * Helper function to convert recirculation mode enum to string
     */
    static std::string device_recirc_mode_to_str(DEVICE_RECIRC_MODE state);

    /**
     * DHW values for sensors, climate and water heater. Combi/boiler units
     * report their DHW setpoint and temperatures in the gas packet (next to
     * the space-heating ones); their water packet can carry heating-loop
     * values instead. Tankless units keep using the water packet as before.
     */
    float dhw_set_temp_c() const;
    float dhw_outlet_temp_c() const;
    float dhw_inlet_temp_c() const;

  protected:
    // Data, extracted from gas and water packers and stored
    // Once the "update" is called this data gets reported to readers.
    NAVIEN_STATE state = {};

    // True once a gas packet has been decoded (cleared on comm errors)
    bool gas_received = false;

#ifdef USE_NUMBER
    number::Number *sh_set_temp_number = nullptr;
#endif

  protected:
    /**
     * NavienLinkVisitorI interface implementation
     */
    virtual void on_water(const WATER_DATA & water, uint8_t src);
    virtual void on_gas(const GAS_DATA & gas, uint8_t src);
    virtual void on_error();

  protected:
  /**
   * These two variabls keep track of how many updates
   * have we received from Navien and how many we sent updates
   * to HA. The former should be > the latter if we keep receiving
   * statuses from navien since the last update to HA, which means we
   * are connected.
   */
    // How many packets were received
    uint32_t received_cnt;

    // How many packets were updated
    uint32_t updated_cnt;


    // true if connected to Navien.
    // otherwie - false.
    bool is_connected;

  public:
    bool is_hotbutton_mode_enabled() const { return state.hotbutton_mode_enabled; }
  };


#ifdef USE_SWITCH
class NavienOnOffSwitch : public switch_::Switch, public Component {
  protected:
    Navien * parent = nullptr;
  public:
    void setup() override;

    void set_parent(Navien * parent);
    void write_state(bool state) override;
    void dump_config() override;
  };

  class NavienAllowScheduledRecircSwitch : public switch_::Switch, public Component {
  protected:
    Navien * parent = nullptr;
  public:
    void setup() override;

    void set_parent(Navien * parent);
    void write_state(bool state) override;
    void dump_config() override;
  };

  /**
   * Turns raw RS-485 capture on and off at runtime: while on, every frame is
   * logged at INFO under the "navien.raw" tag. Nothing is sent to the unit.
   */
  class NavienRawCaptureSwitch : public switch_::Switch, public Component {
  protected:
    Navien * parent = nullptr;
  public:
    void setup() override;

    void set_parent(Navien * parent);
    void write_state(bool state) override;
    void dump_config() override;
  };
#endif

#ifdef USE_NUMBER
  /**
   * Space-heating (supply water) setpoint for combi / boiler units, deg C.
   * Shows the setpoint the unit reports rather than the last value sent, so a
   * command the unit rejected or clamped stays visible.
   */
  class NavienShSetpointNumber : public number::Number, public Component {
  protected:
    Navien * parent = nullptr;
  public:
    void set_parent(Navien * parent);
    void dump_config() override;
  protected:
    void control(float value) override;
  };
#endif

#ifdef USE_BUTTON
class NavienHotButton : public button::Button, public Component {
  protected:
    Navien * parent = nullptr;
  public:
    void setup() override;

    void set_parent(Navien * parent);

    void press_action() override;
    void dump_config() override;
  };
#endif

}  // namespace navien
}  // namespace esphome
