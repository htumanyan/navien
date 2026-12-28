#!/bin/sh
# Host-side entity and startup tests with a fake clock and UART.
set -eu
cd "$(dirname "$0")"
src=../esphome/components/navien
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/esphome/core"
for header in component entity_base log helpers version; do
  touch "$tmp/esphome/core/$header.h"
done
for header in button sensor binary_sensor text_sensor uart switch; do
  mkdir -p "$tmp/esphome/components/$header"
  touch "$tmp/esphome/components/$header/$header.h"
done
cat > "$tmp/esphome.h" <<'CPP'
#pragma once
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#define USE_SWITCH
#define VERSION_CODE(a,b,c) ((a)*10000+(b)*100+(c))
#define ESPHOME_VERSION_CODE VERSION_CODE(2026,11,3)
#define LOG_STR_ARG(x) x
#define ESP_LOGE(...)
#define ESP_LOGD(...)
#define ESP_LOGCONFIG(...)
#define ESP_LOGV(...)
#define ESP_LOGW(...)
inline unsigned mode_logs = 0;
#define ESP_LOGI(tag,fmt,...) do { if (strstr(fmt,"Command mode:")) ++mode_logs; } while (0)
namespace esphome {
inline uint32_t tick;
inline uint32_t millis() { return tick; }
struct EntityBase { const char *get_log_name() const { return ""; } };
struct Component {
  virtual void setup() {}
  virtual void dump_config() {}
  virtual void update() {}
  virtual void loop() {}
};
using PollingComponent = Component;
namespace setup_priority { constexpr float HARDWARE = 1; }
template<typename T> struct Value {
  T state{};
  unsigned writes = 0;
  void publish_state(T v) { state = v; ++writes; }
  bool has_state() const { return writes != 0; }
  T get_state() const { return state; }
};
namespace sensor { using Sensor = Value<float>; }
namespace text_sensor { using TextSensor = Value<std::string>; }
namespace binary_sensor { using BinarySensor = Value<bool>; }
namespace switch_ {
struct Switch : Value<bool> {
  virtual void write_state(bool) {}
  void turn_on() { write_state(true); }
  void turn_off() { write_state(false); }
};
}
namespace uart {
struct UARTComponent {
  std::vector<uint8_t> data;
  std::vector<std::vector<uint8_t>> out;
  int available() { return data.size(); }
  bool peek_byte(uint8_t *b) { *b = data.at(0); return true; }
  bool read_byte(uint8_t *b) { return read_array(b, 1); }
  bool read_array(uint8_t *d, size_t n) {
    assert(data.size() >= n);
    memcpy(d, data.data(), n);
    data.erase(data.begin(), data.begin() + n);
    return true;
  }
  void write_array(const uint8_t *d, size_t n) { out.emplace_back(d, d + n); }
};
}
}
CPP
cat > "$tmp/test.cpp" <<'CPP'
#include "esphome.h"
#include "navien.h"
#include "frames.h"
using namespace esphome;
using namespace esphome::navien;
struct Check : NavienLink { using NavienLink::checksum; };
struct Unit : Navien { using NavienBase::recirc_target_; };
int main(int argc, char **argv) {
  assert(argc == 2);
  const std::string test = argv[1];
  uart::UARTComponent u;
  Unit unit;
  binary_sensor::BinarySensor conn, pump;
  text_sensor::TextSensor timing, mode, model;
  sensor::Sensor gas_total;
  unit.set_uart(&u);
  unit.set_device_type_sensor(&model);
  unit.set_conn_status_sensor(&conn);
  unit.set_recirc_running_sensor(&pump);
  unit.set_gas_total_sensor(&gas_total);
  unit.set_transmission_timing_sensor(&timing);
  unit.set_command_mode_sensor(&mode);
  if (test == "legacy") unit.set_command_mode(1);
  else if (test == "forced" || test == "forced-npe" || test == "forced-unknown")
    unit.set_command_mode(2);
  else if (test != "default") unit.set_command_mode(0);
  unit.setup();
  auto poll = [&](uint32_t t) { tick = t; unit.loop(); };
  auto report = [&](const auto &frame, uint8_t byte8, uint32_t t) {
    u.data.assign(frame, frame + sizeof(frame));
    u.data[8] = byte8;
    u.data.back() = Check::checksum(u.data.data(), u.data.size()-1, CHECKSUM_SEED_4B);
    poll(t);
  };
  report(WATER_FRAME, 8, 100);
  if (test == "legacy" || test == "default") {
    assert(timing.state == "legacy" && u.out.size() == 1);
    return 0;
  }
  assert(timing.state == "awaiting_model" && u.out.empty());
  unit.send_scheduled_recirculation_on_cmd();
  unit.send_scheduled_recirculation_off_cmd();
  report(GAS_FRAME, 0, 200);
  poll(300);
  assert(timing.state == "awaiting_model" && u.out.empty());
  if (test == "unknown" || test == "forced-unknown") {
    unit.update();
    assert(model.state == "No Device");
    report(GAS_FRAME, 17, 320);
    unit.update();
    assert(model.state == "Unknown (17)");
    report(GAS_FRAME, 255, 350);
    unit.update();
    assert(model.state == "Unknown (255)");
    poll(450);
    assert(timing.state == "awaiting_model" && u.out.empty());
    report(GAS_FRAME, NPE, 500);
    unit.update();
    assert(model.state == "NPE");
    assert(timing.state == ("status_synchronized"));
    return 0;
  }
  if (test == "expired") {
    report(GAS_FRAME, NPE, 8100);
    assert(unit.recirc_target_ == -1);
    poll(8200);
    report(WATER_FRAME, 8, 8500);
    poll(8600);
    for (auto &frame : u.out) assert(frame.size() == sizeof(NAVILINK_PRESENT));
    return 0;
  }
  const bool npe = test == "npe" || test == "forced-npe";
  report(GAS_FRAME, npe ? NPE : NPE2, 400);
  assert(mode_logs == 1 && u.out.empty());
  const bool legacy = test == "auto-other";
  const bool sync = npe;
  assert(timing.state == (legacy ? "legacy" : sync ? "status_synchronized" : "periodic"));
  assert(unit.recirc_target_ == (legacy ? -1 : 0));
  poll(480);
  report(WATER_FRAME, 8, 600);
  poll(680);
  assert(!u.out.empty());
  const auto &cmd = u.out.back();
  assert(cmd.size() == 19 && cmd[11] == 0x10 && (cmd[12] != 0) == !legacy);
  unit.update();
  assert(conn.state && pump.state && gas_total.state > 0);
  const unsigned water_count = pump.writes, gas_count = gas_total.writes;
  u.data = {0xF7,5,80,80,144,255};
  poll(810);
  u.data.assign(NAVILINK_PRESENT, NAVILINK_PRESENT + sizeof(NAVILINK_PRESENT));
  u.data.back() ^= 1;
  poll(820);
  assert(conn.state && pump.state && pump.writes == water_count && gas_total.writes == gas_count);
  tick = 5700;
  unit.update();
  assert(!conn.state && pump.state && pump.writes == water_count && gas_total.writes == gas_count);
  report(GAS_FRAME, npe ? NPE : NPE2, 6000);
  unit.update();
  assert(conn.state && pump.writes == water_count && gas_total.writes == gas_count + 1);
  assert(mode_logs == 1);
  report(WATER_FRAME, 0, 6400);
  unit.update();
  assert(!pump.state && pump.writes == water_count + 1 && gas_total.writes == gas_count + 1);
}
CPP
"${CXX:-c++}" -std=c++17 -g -I"$tmp" -I. -I"$src" \
  "$src/navien.cpp" "$src/navien_link.cpp" "$tmp/test.cpp" -o "$tmp/test"
for scenario in default npe auto-other forced forced-npe legacy expired unknown forced-unknown; do
  "$tmp/test" "$scenario"
done
echo "Startup and connection checks passed"
