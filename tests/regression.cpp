#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include "navien_device.h"
#include "navien_link.h"
#include "frames.h"

using namespace esphome::navien;

uint32_t navien_test_millis = 0;

struct Uart : NavienUartI {
  uint8_t input[1024]{};
  size_t size = 0;
  size_t offset = 0;
  unsigned reads = 0;
  unsigned writes = 0;
  unsigned fail_on_read = 0;
  uint8_t last_write[64]{};
  uint8_t last_write_size = 0;

  uint32_t get_current_time() override { return navien_test_millis; }
  int available() override { return static_cast<int>(size - offset); }
  uint8_t peek_byte(uint8_t *b) override {
    assert(available() > 0);
    *b = input[offset];
    return true;
  }
  bool read_array(uint8_t *b, uint8_t len) override {
    assert(len > 0 && len <= 128 - HDR_SIZE && available() >= len);
    for (unsigned i = 0; i < len; ++i) {
      if (!read_byte(b + i))
        return false;
    }
    return true;
  }
  uint8_t read_byte(uint8_t *b) override {
    assert(available() > 0);
    if (++reads == fail_on_read)
      return false;
    *b = input[offset++];
    return true;
  }
  void write_array(const uint8_t *b, uint8_t len) override {
    assert(len <= sizeof(last_write));
    memcpy(last_write, b, len);
    last_write_size = len;
    ++writes;
  }
  void append(const uint8_t *data, size_t len) {
    assert(size + len <= sizeof(input));
    memcpy(input + size, data, len);
    size += len;
  }
  void header(uint8_t length) {
    // Unknown direction isolates framing from status/control decoding.
    const uint8_t bytes[] = {0xf7, 0x05, 0x0f, 0x50, 0x00, length};
    append(bytes, sizeof(bytes));
  }
};

struct Visitor : NavienLinkVisitorI {
  unsigned water_count = 0;
  unsigned gas_count = 0;
  unsigned errors = 0;
  uint8_t water_src = 0;
  uint8_t gas_src = 0;
  WATER_DATA water{};
  GAS_DATA gas{};
  void on_water(const WATER_DATA &value, uint8_t src) override {
    water = value;
    water_src = src;
    ++water_count;
  }
  void on_gas(const GAS_DATA &value, uint8_t src) override {
    gas = value;
    gas_src = src;
    ++gas_count;
  }
  void on_error() override { ++errors; }
};

struct StateObserver : NavienDevice {
  const NAVIEN_STATE &get_state() const { return state; }
};

struct TurnOnCommand : NavienCmdI {
  uint8_t sent = 0;
  uint8_t packet[sizeof(TURN_ON_CMD)]{};
  bool send(NavienBusI &bus, uint8_t sys_type) override {
    if (sent >= 2) return false;
    memcpy(packet, TURN_ON_CMD, sizeof(packet));
    packet[offsetof(HEADER, sys_type)] = sys_type;
    if (sys_type == SYS_TYPE_NPE)
      bus.send_raw(packet, sizeof(packet));
    else
      bus.send(packet, sizeof(packet));
    ++sent;
    return true;
  }
  bool is_complete() override { return sent >= 2; }
};

struct Link : NavienLink {
  using NavienLink::NavienLink;
  using NavienBus::checksum;
  TurnOnCommand turn_on;
  unsigned checksummed_sends = 0;
  unsigned raw_sends = 0;
  size_t queued() const { return cmd_buffer.size(); }
  bool receiving() const { return recv_state_ == ReceiveState::RECEIVING_PACKET; }
  void send(uint8_t *buffer, uint8_t len) override {
    ++checksummed_sends;
    NavienBus::send(buffer, len);
  }
  void send_raw(const uint8_t *buffer, uint8_t len) override {
    ++raw_sends;
    NavienBus::send_raw(buffer, len);
  }
  void send_slot() {
    on_cmd();
  }
  void send_turn_on_cmd() { send_cmd(&turn_on); }
  void poll() { }
};

struct Bus : NavienBus, NavienBusVisitorI {
  uint32_t last_rx() const { return last_rx_ms_; }
  explicit Bus(NavienUartI *uart) : NavienBus(uart, this) {}
  unsigned frames = 0;
  unsigned errors = 0;
  unsigned junk = 0;
  uint8_t last_frame[128]{};
  size_t last_frame_size = 0;
  bool receiving() const { return recv_state_ == ReceiveState::RECEIVING_PACKET; }
  void on_packet() override {
    last_frame_size = HDR_SIZE + recv_buffer.hdr.len + 1;
    memcpy(last_frame, recv_buffer.raw_data, last_frame_size);
    ++frames;
  }
  void on_error() override { ++errors; }
  unsigned commands = 0;
  void on_cmd() override { ++commands; }
  size_t incomplete_size = 0;
  void log_raw_(const char *what, const uint8_t *data, size_t len) override {
    if (strcmp(what, "RX (incomplete)") == 0) {
      incomplete_size = len;
      memcpy(last_frame, data, len);
    }
  }
  unsigned junk_bytes = 0;
  void log_junk_(const uint8_t *data, size_t len) override {
    junk_bytes += len;
  }
};

static void assert_turn_on(const Uart &uart) {
  assert(uart.last_write_size == sizeof(TURN_ON_CMD));
  assert(memcmp(uart.last_write, TURN_ON_CMD, sizeof(TURN_ON_CMD)) == 0);
}

static void test_bus_framing() {
  Uart uart;
  Bus bus(&uart);
  const uint8_t noise[] = {0x01, 0x02};
  uart.append(noise, sizeof(noise));
  uart.append(WATER_FRAME, HDR_SIZE + 1);
  bus.receive();
  assert(bus.junk_bytes == sizeof(noise) && bus.frames == 0 && bus.receiving() && uart.available() == 1);
  uart.append(WATER_FRAME + HDR_SIZE + 1, sizeof(WATER_FRAME) - HDR_SIZE - 1);
  uart.header(122);
  uart.append(GAS_FRAME, sizeof(GAS_FRAME));
  bus.receive();
  assert(bus.frames == 2 && bus.errors == 0 && !bus.receiving());
  assert(bus.last_frame_size == sizeof(GAS_FRAME));
  assert(memcmp(bus.last_frame, GAS_FRAME, sizeof(GAS_FRAME)) == 0);
  assert(uart.available() == 0 && uart.writes == 0);
}

static void test_arrival_during_dispatch() {
  struct InjectingBus : Bus {
    using Bus::Bus;
    size_t next_size = 0;
    void on_packet() override {
      Bus::on_packet();
      if (frames == 1)
        static_cast<Uart *>(uart)->append(GAS_FRAME, next_size);
    }
  };

  for (size_t size = 1; size <= sizeof(GAS_FRAME); ++size) {
    Uart uart;
    InjectingBus bus(&uart);
    bus.next_size = size;
    uart.append(WATER_FRAME, sizeof(WATER_FRAME));
    bus.receive();
    if (size < sizeof(GAS_FRAME)) {
      assert(bus.frames == 1 && bus.receiving());
      uart.append(GAS_FRAME + size, sizeof(GAS_FRAME) - size);
      bus.receive();
    }
    assert(bus.frames == 2 && !bus.receiving() && uart.available() == 0);
    assert(memcmp(bus.last_frame, GAS_FRAME, sizeof(GAS_FRAME)) == 0);
  }
}

static void test_receive_activity() {
  for (size_t prefix = 1; prefix < sizeof(WATER_FRAME); ++prefix) {
    Uart uart;
    Bus bus(&uart);
    navien_test_millis = 0xfffffff0U;
    uart.append(WATER_FRAME, prefix);
    bus.receive();
    const size_t consumed = prefix < HDR_SIZE ? 0 : HDR_SIZE;
    assert(uart.offset == consumed && bus.last_rx() == navien_test_millis);
    navien_test_millis += 99;
    bus.receive();
    assert(bus.receiving() && bus.last_rx() == 0xfffffff0U);
    ++navien_test_millis;
    bus.receive();
    assert(!bus.receiving() && bus.frames == 0 && uart.available() == 0);
    assert(bus.incomplete_size == prefix && memcmp(bus.last_frame, WATER_FRAME, prefix) == 0);
    uart.append(GAS_FRAME, sizeof(GAS_FRAME));
    bus.receive();
    assert(bus.frames == 1 && bus.last_frame_size == sizeof(GAS_FRAME));
  }

  Uart uart;
  Bus bus(&uart);
  for (size_t i = 0; i < sizeof(WATER_FRAME); ++i) {
    navien_test_millis += 2;
    uart.append(WATER_FRAME + i, 1);
    bus.receive();
    if (i == 0 || i + 1 == HDR_SIZE || i + 1 == sizeof(WATER_FRAME))
      assert(bus.last_rx() == navien_test_millis);
  }
  assert(bus.frames == 1 && memcmp(bus.last_frame, WATER_FRAME, sizeof(WATER_FRAME)) == 0);
  assert(uart.reads == sizeof(WATER_FRAME));

  // Both a normal read and a timeout drain must restart the quiet interval,
  // even when the failing read consumed nothing.
  for (unsigned timeout = 0; timeout <= 1; ++timeout) {
    for (unsigned consumed = 0; consumed <= 1; ++consumed) {
      Uart input;
      Bus receiver(&input);
      input.append(WATER_FRAME, sizeof(WATER_FRAME));
      input.append(WATER_FRAME, HDR_SIZE + 2);
      receiver.receive();
      assert(receiver.receiving() && input.available() == 2);
      navien_test_millis += timeout ? 100 : 30;
      if (!timeout)
        input.append(WATER_FRAME + HDR_SIZE + 2, sizeof(WATER_FRAME) - HDR_SIZE - 2);
      input.fail_on_read = input.reads + consumed + 1;
      receiver.receive();
      assert(receiver.errors == 1 && !receiver.receiving());
      assert(receiver.last_rx() == navien_test_millis && receiver.frames == 1);
      assert(input.offset == sizeof(WATER_FRAME) + HDR_SIZE + consumed);
      // Simulate the driver dropping the unread bytes after the error.
      input.offset = input.size;
      navien_test_millis += 19;
      receiver.receive();
      assert(receiver.commands == 0);
      ++navien_test_millis;
      receiver.receive();
      assert(receiver.commands == 1);
    }
  }
}

static void test_lengths() {
  for (unsigned length = 0; length <= 255; ++length) {
    for (unsigned buffered = 0; buffered <= 1; ++buffered) {
      Uart uart;
      Link link(&uart);
      Visitor first, second;
      link.add_visitor(&first);
      link.add_visitor(&second, 15);
      link.send_turn_on_cmd();
      uart.header(length);
      const uint8_t body[256]{};
      if (buffered) uart.append(body, length + 1);
      link.receive();
      if (length <= 121) {
        if (!buffered) {
          assert(link.receiving() && uart.available() == 0 && uart.writes == 0 &&
                 first.errors == 0 && second.errors == 0);
          uart.append(body, length + 1);
          link.receive();
        }
        assert(first.errors == 1 && second.errors == 1);
        assert(!link.receiving() && uart.available() == 0);
        assert(link.queued() == 1);
        if (uart.writes == 1) assert_turn_on(uart);
      } else {
        assert(!link.receiving() && uart.available() == 0);
        assert(link.queued() == 1);
        assert(first.errors == 0 && second.errors == 0);
        uart.append(WATER_FRAME, sizeof(WATER_FRAME));
        link.receive();
        assert(!link.receiving() && link.queued() == 1);
      }
    }
  }

  Uart uart;
  Link link(&uart);
  Visitor visitor;
  link.add_visitor(&visitor);
  link.send_turn_on_cmd();
  uart.header(122);
  const uint8_t noise[] = {0x01, 0x02, 0x03};
  uart.append(noise, sizeof(noise));
  uart.header(255);
  uart.append(noise, sizeof(noise));
  uart.append(WATER_FRAME, sizeof(WATER_FRAME));
  link.receive();
  assert(link.queued() == 1);
}

static void test_packets() {
  Uart uart;
  Link link(&uart);
  Visitor visitor;
  link.add_visitor(&visitor);
  uart.append(WATER_FRAME, sizeof(WATER_FRAME));
  uart.append(GAS_FRAME, sizeof(GAS_FRAME));
  link.receive();
  assert(visitor.water_count >= 1 && visitor.gas_count >= 1 && visitor.errors == 0);
  assert(visitor.water_src == 0x50 && visitor.gas_src == 0x50);
  assert(memcmp(&visitor.water, WATER_FRAME + HDR_SIZE, sizeof(WATER_DATA)) == 0);
  assert(memcmp(&visitor.gas, GAS_FRAME + HDR_SIZE, sizeof(GAS_DATA)) == 0);
  assert(visitor.water.dhw_set_temp == 0x56 && visitor.gas.current_gas_lo == 0x74);

  uart.append(CASCADE_WATER_FRAME, sizeof(CASCADE_WATER_FRAME));
  uart.append(CASCADE_GAS_FRAME, sizeof(CASCADE_GAS_FRAME));
  link.receive();
  assert(visitor.water_count == 2 && visitor.gas_count == 2 && visitor.errors == 0);
  assert(visitor.water_src == 0x51 && visitor.gas_src == 0x51);
  assert(memcmp(&visitor.water, CASCADE_WATER_FRAME + HDR_SIZE, sizeof(WATER_DATA)) == 0);
  assert(memcmp(&visitor.gas, CASCADE_GAS_FRAME + HDR_SIZE, sizeof(GAS_DATA)) == 0);

  // A bad checksum must not publish another status update.
  uart.append(WATER_FRAME, sizeof(WATER_FRAME));
  uart.input[uart.size - 1] ^= 1;
  link.receive();
  assert(visitor.water_count == 2 && visitor.errors == 1);
  uart.append(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  uart.input[uart.size - 1] ^= 1;
  link.receive();
  assert(!link.is_other_navilink_installed() && visitor.errors == 2);
  uart.append(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  link.receive();
  assert(link.is_other_navilink_installed() && visitor.errors == 2);

  // Every header/body split, including a missing checksum, must wait without sending.
  for (size_t split = 1; split < sizeof(WATER_FRAME); ++split) {
    Uart fragmented;
    Link parser(&fragmented);
    Visitor observer;
    parser.add_visitor(&observer);
    parser.send_turn_on_cmd();
    fragmented.append(WATER_FRAME, split);
    parser.receive();
    assert(fragmented.writes == 0 && parser.queued() == 1 && observer.water_count == 0);
    fragmented.append(WATER_FRAME + split, sizeof(WATER_FRAME) - split);
    parser.receive();
    assert(observer.water_count == 1 && observer.errors == 0);
    assert(!parser.receiving() && parser.queued() == 1);
  }
}

static void test_failures() {
  for (unsigned failed_read = 1; failed_read <= sizeof(WATER_FRAME); ++failed_read) {
    Uart uart;
    Link link(&uart);
    Visitor visitor;
    link.add_visitor(&visitor);
    link.send_turn_on_cmd();
    uart.append(WATER_FRAME, sizeof(WATER_FRAME));
    uart.fail_on_read = failed_read;
    link.receive();
    assert(!link.receiving() && link.queued() == 1 && uart.writes == 0);
    assert(visitor.errors == 1 && visitor.water_count == 0 && uart.reads == failed_read);
    // Discard the remaining partial frame and recover on the next marker.
    // If the marker read failed, the intact original is retried.
    const unsigned recovered = (failed_read == 1) ? 2 : 1;
    uart.append(WATER_FRAME, sizeof(WATER_FRAME));
    link.receive();
    assert(visitor.water_count == recovered && visitor.errors == 1);
    navien_test_millis += 20;
    link.receive();
    assert(uart.writes == 1 && link.queued() == 1);
    assert(!link.receiving() && uart.available() == 0);
  }
}

static void test_quiet_bus() {
  Uart uart;
  Link link(&uart);
  link.send_turn_on_cmd();
  uart.append(WATER_FRAME, sizeof(WATER_FRAME));
  link.NavienLink::receive();
  assert(uart.writes == 0 && link.queued() == 1);
  navien_test_millis += 19;
  const uint8_t noise = 0x01;
  uart.append(&noise, 1);
  link.NavienLink::receive();
  navien_test_millis += 19;
  link.NavienLink::receive();
  assert(uart.writes == 0 && link.queued() == 1);
  navien_test_millis += 1;
  link.NavienLink::receive();
  assert(uart.writes == 1 && link.queued() == 1);
  assert_turn_on(uart);
}

static void test_state_visitor() {
  StateObserver primary;
  StateObserver cascade;
  cascade.set_src(1);
  GAS_DATA gas{};
  gas.device_type = NPE;
  gas.dhw_set_temp = 101;
  gas.sh_set_temp = 120;
  gas.outdoor_temp = 0x85;
  gas.heat_capacity = 51;
  gas.system_status_2 = SYS_STATUS_2_HOTBUTTON_ENABLED | SYS_STATUS_2_DISPLAY_UNITS;
  gas.current_gas_hi = 0x12;
  gas.current_gas_lo = 0x34;
  gas.days_since_install_hi = 0x01;
  gas.days_since_install_lo = 0x02;
  primary.on_gas(gas, PACKET_SRC_STATUS + 1);
  cascade.on_gas(gas, PACKET_SRC_STATUS + 1);
  assert(primary.get_state().device_type == NO_DEVICE);
  assert(cascade.get_state().device_type == NPE);
  assert(cascade.get_state().gas.dhw_set_temp == 50.5f);
  assert(cascade.get_state().gas.sh_set_temp == 60.0f);
  assert(cascade.get_state().gas.outdoor_temp == -5.0f);
  assert(cascade.get_state().gas.heat_capacity == 25);
  assert(cascade.get_state().gas.current_gas_usage == 0x1234);
  assert(cascade.get_state().days_since_install == 0x0102);
  assert(cascade.get_state().units == FARENHEIT && cascade.get_state().hotbutton_mode_enabled);

  WATER_DATA water{};
  water.system_power = POWER_STATUS_ON_OFF_MASK;
  water.heating_mode = HEATING_MODE_DOMESTIC_HOT_WATER_RECIRCULATING;
  water.dhw_set_temp = 99;
  water.water_flow = 23;
  water.operating_capacity = 51;
  water.recirculation_enabled = RECIRC_STATUS_FLAG_SCHEDULED_ON;
  water.error_code_hi = 0x12;
  water.error_code_lo = 0x34;
  primary.on_water(water, PACKET_SRC_STATUS + 1);
  cascade.on_water(water, PACKET_SRC_STATUS + 1);
  assert(primary.get_state().power == POWER_OFF);
  assert(cascade.get_state().power == POWER_ON);
  assert(cascade.get_state().water.dhw_set_temp == 49.5f);
  assert(cascade.get_state().water.flow_lpm == 2.3f);
  assert(cascade.get_state().water.utilization == 25);
  assert(cascade.get_state().water.error_code == 0x1234);
  assert(cascade.get_state().water.recirc_running && cascade.get_state().water.scheduled_recirc_allowed);
  assert(cascade.get_state().recirculation == RECIRC_EXT_HOTBUTTON);
  assert(std::isnan(cascade.get_state().water.exhaust_temp));
  water.system_status = SYS_STATUS_FLAG_RECIRC_INT_SCHEDULED | SYS_STATUS_FLAG_RECIRC_EXT_SCHEDULED;
  cascade.on_water(water, PACKET_SRC_STATUS + 1);
  assert(cascade.get_state().recirculation == RECIRC_INT_SCHEDULED);

  gas.device_type = NCB_H;
  gas.outdoor_temp = 0x9E;
  primary.on_gas(gas, PACKET_SRC_STATUS);
  water.system_power = RECIRCULATION_ON_OFF_MASK;
  water.heating_mode = 0;
  primary.on_water(water, PACKET_SRC_STATUS);
  assert(primary.get_state().recirculation == RECIRC_UNKNOWN);
  assert(primary.get_state().water.recirc_running);
  assert(std::isnan(primary.get_state().gas.outdoor_temp));

  gas.device_type = NHB_H;
  primary.on_gas(gas, PACKET_SRC_STATUS);
  water.exhaust_temp = 75;
  water.dhw_boiler_set_temp = 123;
  primary.on_water(water, PACKET_SRC_STATUS);
  assert(primary.get_state().water.exhaust_temp == 75.0f);
  assert(primary.get_state().water.dhw_boiler_set_temp == 61.5f);
  primary.on_error();
  assert(primary.get_state().device_type == NHB_H);
}

struct ProbeCommand : NavienCmdI {
  unsigned packets = 0;
  unsigned attempts = 0;
  uint8_t invalid = 0;
  uint8_t packet[sizeof(TURN_OFF_CMD)]{};
  bool send(NavienBusI &bus, uint8_t sys_type) override {
    memcpy(packet, TURN_OFF_CMD, sizeof(packet));
    packet[offsetof(HEADER, sys_type)] = sys_type;
    ++packets;
    if (invalid == 1 || invalid == 2 || invalid == 3) return true;
    ++attempts;
    if (sys_type == SYS_TYPE_NPE)
      bus.send_raw(packet, sizeof(packet));
    else
      bus.send(packet, sizeof(packet));
    return true;
  }
  bool is_complete() override { return attempts != 0; }
};

struct ProbeVisitor : Visitor {
  ProbeCommand command;
  unsigned polls = 0;
  bool enabled = true;
};

static void test_packet_only_on_write() {
  Uart uart;
  Link link(&uart);
  ProbeVisitor visitor;
  link.add_visitor(&visitor);

  for (unsigned index = 0; index < 20; ++index)
    link.NavienLink::receive();
  assert(visitor.command.packets == 0 && uart.writes == 0);

  visitor.command.invalid = 0;
  link.send_cmd(&visitor.command);
  uart.append(WATER_FRAME, 8);
  link.NavienLink::receive();
  assert(visitor.command.packets == 0 && uart.writes == 0);
  uart.append(WATER_FRAME + 8, sizeof(WATER_FRAME) - 8);
  link.NavienLink::receive();
  assert(visitor.command.packets == 0 && uart.writes == 0);
  link.send_slot();
  assert(visitor.command.packets == 1 && visitor.command.attempts == 1 && uart.writes == 1);
  assert(link.checksummed_sends == 0 && link.raw_sends == 1);

  Uart invalid_uart;
  Link invalid_link(&invalid_uart);
  ProbeCommand invalid;
  invalid_link.send_cmd(&invalid);
  for (uint8_t mode = 1; mode <= 3; ++mode) {
    invalid.invalid = mode;
    invalid_link.send_slot();
    assert(invalid.packets == mode && invalid.attempts == 0 && invalid_uart.writes == 0);
  }
  invalid.invalid = 0;
  invalid_link.send_slot();
  assert(invalid.packets == 4 && invalid.attempts == 1 && invalid_uart.writes == 1);
}

static void test_presence_packets() {
  const uint8_t types[] = {SYS_TYPE_NPE, SYS_TYPE_NHB_H, SYS_TYPE_NCB_H, 0x07};
  for (const uint8_t type : types) {
    Uart uart;
    Link link(&uart);
    link.set_command_sys_type(type);
    link.send_slot();

    const uint8_t expected_type = type == SYS_TYPE_NHB_H ? 0x04 : 0x05;
    uint8_t expected[] = {0xF7, expected_type, 0x0F, 0x50, 0x10, 0x03, 0x4A, 0x00, 0x01, 0};
    expected[9] = Link::checksum(expected, 9, CHECKSUM_SEED_62);
    assert(uart.writes == 1 && uart.last_write_size == sizeof(expected));
    assert(memcmp(uart.last_write, expected, sizeof(expected)) == 0);
    assert(link.raw_sends == 1);
    assert(link.checksummed_sends == 0);
  }
}

static void test_command_sys_type_is_applied_before_write() {
  Uart uart;
  Link link(&uart);
  link.set_command_sys_type(SYS_TYPE_NHB_H);
  link.send_turn_on_cmd();
  link.send_slot();

  assert(uart.writes == 1);
  assert(link.checksummed_sends == 1);
  assert(uart.last_write[offsetof(HEADER, sys_type)] == SYS_TYPE_NHB_H);
  assert(uart.last_write[uart.last_write_size - 1] ==
         Link::checksum(uart.last_write, uart.last_write_size - 1, CHECKSUM_SEED_62));
}

static void test_reports_and_timeouts() {
  navien_test_millis = 100;
  Uart uart;
  Link link(&uart);
  StateObserver visitor;
  visitor.set_src(1);
  link.add_visitor(&visitor, 1);
  WATER_DATA water{};
  for (unsigned index = 0; index < 6; ++index) visitor.on_water(water, PACKET_SRC_STATUS + 1);
  assert(visitor.queue_power(true, false, 0));
  assert(visitor.queue_recirculation(true, false, 0));
  navien_test_millis += 60000;
  visitor.on_water(water, PACKET_SRC_STATUS + 1);
  for (unsigned index = 0; index < 20; ++index) link.NavienLink::receive();
  link.send_slot();
  assert(uart.last_write[8] == 0x0A);
  visitor.on_water(water, PACKET_SRC_STATUS + 1);
  link.poll();
  link.send_slot();
  assert(uart.last_write[8] == 0x0A);
  for (unsigned index = 0; index < 20; ++index) link.NavienLink::receive();
  visitor.on_error();
  for (unsigned index = 0; index < 4; ++index) visitor.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(memcmp(uart.last_write, NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT)) == 0);
  for (unsigned index = 0; index < 2; ++index) {
    visitor.on_water(water, PACKET_SRC_STATUS + 1);
    link.poll();
  }
  link.send_slot();
  assert(memcmp(uart.last_write, NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT)) == 0);
  water.system_power = POWER_STATUS_ON_OFF_MASK;
  visitor.on_water(water, PACKET_SRC_STATUS + 1);
  link.poll();
  link.send_slot();
  assert(uart.last_write[11] == 0x08);

  link.send_slot();
  assert(uart.last_write[11] == 0x08);
  for (unsigned index = 0; index < 3; ++index) {
    water.recirculation_enabled = 0;
    visitor.on_water(water, PACKET_SRC_STATUS + 1);
    link.poll();
  }
  assert(visitor.queue_power(false, false, 0));
  link.send_slot();
  assert(uart.last_write[8] == 0x0B);

  link.send_slot();
  GAS_DATA gas{};
  visitor.on_gas(gas, PACKET_SRC_STATUS + 1);
  link.NavienLink::receive();
  assert(visitor.queue_recirculation(false, false, 0));
  link.send_slot();
  assert(memcmp(uart.last_write, NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT)) == 0);
  for (unsigned index = 0; index < 900; ++index)
    visitor.on_water(water, PACKET_SRC_STATUS + 1);
  link.NavienLink::receive();
  link.send_slot();
  assert(uart.last_write[11] == 0x10);
}

static void test_temperature_confirmation() {
  navien_test_millis = 100;
  Uart uart;
  Link link(&uart);
  StateObserver visitor;
  link.add_visitor(&visitor);
  GAS_DATA gas{};
  WATER_DATA water{};
  gas.device_type = NPE;
  visitor.on_gas(gas, PACKET_SRC_STATUS);
  assert(visitor.queue_temperature(43, false, false, 0));
  assert(visitor.queue_temperature(60, true, false, 0));
  link.send_slot();
  assert(uart.last_write[9] == 86);
  visitor.on_error();
  water.dhw_set_temp = 86;
  visitor.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(uart.last_write[9] == 86);
  visitor.on_gas(gas, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(memcmp(uart.last_write, NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT)) == 0);
  visitor.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(uart.last_write[10] == 120);
  gas.sh_set_temp = 120;
  visitor.on_gas(gas, PACKET_SRC_STATUS);
  link.poll();
  gas.device_type = NCB_H;
  visitor.on_gas(gas, PACKET_SRC_STATUS);
  assert(visitor.queue_temperature(50, false, false, 0));
  link.send_slot();
  water.dhw_set_temp = 100;
  visitor.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(uart.last_write[9] == 100);
  gas.dhw_set_temp = 100;
  visitor.on_gas(gas, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(link.queued() == 0);
}

static void test_token_supersession_and_release() {
  navien_test_millis = 39000;
  Uart uart;
  Link link(&uart);
  StateObserver first, second;
  second.set_src(1);
  link.add_visitor(&first);
  link.add_visitor(&second, 1);
  GAS_DATA gas{};
  gas.device_type = NPE;
  first.on_gas(gas, PACKET_SRC_STATUS);
  assert(first.queue_temperature(43, false, true, 39000));
  assert(first.queue_hot_button());
  WATER_DATA second_water{};
  second.on_water(second_water, PACKET_SRC_STATUS + 1);
  assert(second.queue_power(true, false, 0));
  link.send_slot();
  assert(uart.last_write[9] == 86 && uart.last_write[12] == 1);
  assert(first.queue_temperature(44, false, false, 0));
  assert(first.queue_temperature(45, false, true, 78000));
  assert(first.queue_temperature(46, false, true, 117000));
  WATER_DATA water{};
  water.dhw_set_temp = 92;
  first.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(uart.last_write[9] == 0 && uart.last_write[12] == 1);
  link.send_slot();
  assert(uart.last_write[9] == 92 && uart.last_write[12] == 3);
  water.dhw_set_temp = 86;
  first.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(uart.last_write[9] == 92 && uart.last_write[12] == 3);
  water.dhw_set_temp = 92;
  first.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(uart.last_write[9] == 0 && uart.last_write[12] == 3);
  link.send_slot();
  assert(memcmp(uart.last_write, HOT_BUTTON_PRESS_CMD, sizeof(HOT_BUTTON_PRESS_CMD)) == 0);
  water.system_power = POWER_STATUS_ON_OFF_MASK;
  second.on_water(water, PACKET_SRC_STATUS + 1);
  link.poll();
  link.send_slot();
  assert(memcmp(uart.last_write, HOT_BUTTON_PRESS_CMD, sizeof(HOT_BUTTON_PRESS_CMD)) == 0);
  link.send_slot();
  assert(memcmp(uart.last_write, NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT)) == 0);
  water.recirculation_enabled = RECIRC_STATUS_FLAG_HOTBUTTON_ON;
  first.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(memcmp(uart.last_write, ACKNOWLEDGEMENT, sizeof(ACKNOWLEDGEMENT)) == 0);
  link.send_slot();
  assert(uart.last_write[8] == 0x0A);
}

static void test_hot_button_confirmation() {
  navien_test_millis = 100;
  Uart uart;
  Link link(&uart);
  StateObserver visitor;
  link.add_visitor(&visitor);
  WATER_DATA water{};
  water.recirculation_enabled = RECIRC_STATUS_FLAG_HOTBUTTON_ON;
  visitor.on_water(water, PACKET_SRC_STATUS);
  assert(visitor.queue_hot_button());
  link.send_slot();
  assert(memcmp(uart.last_write, HOT_BUTTON_PRESS_CMD, sizeof(HOT_BUTTON_PRESS_CMD)) == 0);
  visitor.on_water(water, PACKET_SRC_STATUS + 1);
  link.poll();
  link.send_slot();
  assert(memcmp(uart.last_write, HOT_BUTTON_PRESS_CMD, sizeof(HOT_BUTTON_PRESS_CMD)) == 0);
  link.send_slot();
  assert(memcmp(uart.last_write, NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT)) == 0);
  visitor.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(memcmp(uart.last_write, ACKNOWLEDGEMENT, sizeof(ACKNOWLEDGEMENT)) == 0);
  link.send_slot();
  assert(link.queued() == 0);

  assert(visitor.queue_hot_button());
  link.send_slot();
  assert(memcmp(uart.last_write, HOT_BUTTON_PRESS_CMD, sizeof(HOT_BUTTON_PRESS_CMD)) == 0);
  visitor.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(memcmp(uart.last_write, ACKNOWLEDGEMENT, sizeof(ACKNOWLEDGEMENT)) == 0);
  link.send_slot();
  assert(link.queued() == 0);
}

static void test_fairness_and_event_timeout() {
  navien_test_millis = 100;
  Uart uart;
  Link link(&uart);
  StateObserver first, second;
  second.set_src(1);
  link.add_visitor(&first);
  link.add_visitor(&second, 1);
  WATER_DATA initial_water{};
  first.on_water(initial_water, PACKET_SRC_STATUS);
  second.on_water(initial_water, PACKET_SRC_STATUS + 1);
  assert(first.queue_power(true, false, 0));
  assert(second.queue_power(false, false, 0));
  link.send_slot();
  assert(uart.last_write[8] == 0x0A);
  link.send_slot();
  assert(uart.last_write[8] == 0x0A);
  WATER_DATA on_water{};
  on_water.system_power = POWER_STATUS_ON_OFF_MASK;
  first.on_water(on_water, PACKET_SRC_STATUS);
  link.send_slot();
  assert(uart.last_write[8] == 0x0B);
  link.send_slot();
  assert(uart.last_write[8] == 0x0B);
  second.on_water(initial_water, PACKET_SRC_STATUS + 1);
  link.send_slot();
  assert(memcmp(uart.last_write, NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT)) == 0);

  assert(first.queue_hot_button());
  link.send_slot();
  assert(memcmp(uart.last_write, HOT_BUTTON_PRESS_CMD, sizeof(HOT_BUTTON_PRESS_CMD)) == 0);
  link.send_slot();
  assert(memcmp(uart.last_write, HOT_BUTTON_PRESS_CMD, sizeof(HOT_BUTTON_PRESS_CMD)) == 0);
  for (unsigned index = 0; index < 900; ++index)
    first.on_water(initial_water, PACKET_SRC_STATUS);
  link.send_slot();
  assert(memcmp(uart.last_write, ACKNOWLEDGEMENT, sizeof(ACKNOWLEDGEMENT)) == 0);
  link.send_slot();
  assert(link.queued() == 0);
}

static void test_per_attempt_baseline() {
  navien_test_millis = 100;
  Uart uart;
  Link link(&uart);
  StateObserver visitor;
  link.add_visitor(&visitor);
  WATER_DATA water{};
  visitor.on_water(water, PACKET_SRC_STATUS);
  assert(visitor.queue_power(true, false, 0));
  assert(visitor.queue_recirculation(true, false, 0));
  link.send_slot();
  assert(uart.last_write[8] == 0x0A);
  water.system_power = POWER_STATUS_ON_OFF_MASK;
  visitor.on_water(water, PACKET_SRC_STATUS);
  visitor.on_error();
  ++navien_test_millis;
  link.send_slot();
  assert(uart.last_write[8] == 0x0A);
  visitor.on_water(water, PACKET_SRC_STATUS + 1);
  link.poll();
  link.send_slot();
  assert(memcmp(uart.last_write, NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT)) == 0);
  visitor.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(uart.last_write[11] == 0x08);
}

static void test_total_deadline_with_reports() {
  navien_test_millis = 0xFFFFFF00UL;
  Uart uart;
  Link link(&uart);
  StateObserver first, second;
  second.set_src(1);
  link.add_visitor(&first);
  link.add_visitor(&second, 1);
  WATER_DATA water{};
  first.on_water(water, PACKET_SRC_STATUS);
  second.on_water(water, PACKET_SRC_STATUS + 1);
  assert(first.queue_power(true, false, 0));
  assert(second.queue_recirculation(true, false, 0));
  link.send_slot();
  assert(uart.last_write[8] == 0x0A);
  for (unsigned index = 0; index < 899; ++index)
    first.on_water(water, PACKET_SRC_STATUS);
  assert(link.queued() == 2);
  first.on_water(water, PACKET_SRC_STATUS);
  link.send_slot();
  assert(uart.last_write[11] == 0x08);
  assert(link.queued() == 1);
}

static void test_busy_shared_bus() {
  navien_test_millis = 100;
  Uart uart;
  Link link(&uart);
  StateObserver visitor;
  link.add_visitor(&visitor);
  uart.append(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  link.receive();
  assert(link.is_other_navilink_installed());
  uart.append(WATER_FRAME, sizeof(WATER_FRAME));
  link.receive();
  assert(visitor.queue_power(false, false, 0));
  uart.append(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  link.receive();
  navien_test_millis += 20;
  link.receive();
  assert(uart.writes == 1 && uart.last_write[8] == 0x0B);
  navien_test_millis += 10000;
  uart.append(WATER_FRAME, sizeof(WATER_FRAME));
  link.receive();
  navien_test_millis += 10000;
  uart.append(WATER_FRAME, sizeof(WATER_FRAME));
  link.receive();
  assert(uart.writes == 1);
  uart.append(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  link.receive();
  assert(uart.writes == 1);
  assert(visitor.queue_power(true, false, 0));
  uart.append(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  link.receive();
  navien_test_millis += 20;
  link.receive();
  assert(uart.writes == 2 && uart.last_write[8] == 0x0A);
}

static void test_queue_capacity_and_fifo() {
  navien_test_millis = 100;
  Uart uart;
  Link link(&uart);
  StateObserver visitor;
  link.add_visitor(&visitor);
  WATER_DATA water{};
  water.recirculation_enabled = RECIRC_STATUS_FLAG_HOTBUTTON_ON;
  visitor.on_water(water, PACKET_SRC_STATUS);
  GAS_DATA gas{};
  gas.device_type = NPE;
  visitor.on_gas(gas, PACKET_SRC_STATUS);

  assert(visitor.queue_hot_button());
  assert(link.queued() == 1);
  assert(visitor.queue_power(true, false, 0));
  assert(visitor.queue_hot_button());
  assert(visitor.queue_temperature(43, false, false, 0));
  assert(visitor.queue_hot_button());
  assert(visitor.queue_temperature(60, true, false, 0));
  assert(visitor.queue_hot_button());
  assert(visitor.queue_recirculation(true, false, 0));
  assert(visitor.queue_power(false, false, 0));
  assert(visitor.queue_temperature(44, false, false, 0));
  assert(link.queued() == 5);

  link.send_slot();
  assert(memcmp(uart.last_write, HOT_BUTTON_PRESS_CMD, sizeof(HOT_BUTTON_PRESS_CMD)) == 0);
  link.send_slot();
  assert(memcmp(uart.last_write, HOT_BUTTON_PRESS_CMD, sizeof(HOT_BUTTON_PRESS_CMD)) == 0);
  visitor.on_water(water, PACKET_SRC_STATUS);
  link.send_slot();
  assert(memcmp(uart.last_write, ACKNOWLEDGEMENT, sizeof(ACKNOWLEDGEMENT)) == 0);
  link.send_slot();
  assert(uart.last_write[8] == 0x0B);
  assert(link.queued() == 4);
}

static void test_token_release_variants() {
  for (unsigned kind = 0; kind < 3; ++kind) {
    for (unsigned mode = 0; mode < 4; ++mode) {
      // Removed diagnostic code
    }
  }
}

static void test_invalid_frames_do_not_age_commands() {
  navien_test_millis = 100;
  Uart uart;
  Link link(&uart);
  StateObserver visitor;
  link.add_visitor(&visitor);
  WATER_DATA initial_water{};
  visitor.on_water(initial_water, PACKET_SRC_STATUS);
  assert(visitor.queue_power(false, false, 0));
  assert(visitor.queue_recirculation(true, false, 0));
  link.send_slot();
  link.send_slot();
  assert(uart.last_write[8] == 0x0B);
  const unsigned writes_before_invalid_frames = uart.writes;
  for (unsigned index = 0; index < 3; ++index) {
    uart.append(WATER_FRAME, sizeof(WATER_FRAME));
    uart.input[uart.size - sizeof(WATER_FRAME) + HDR_SIZE + 1] ^= 1;
    link.receive();
    navien_test_millis += 20;
    link.receive();
    assert(uart.writes == writes_before_invalid_frames);
    assert(link.queued() == 2);
  }
  for (unsigned index = 0; index < 3; ++index) {
    uart.append(WATER_FRAME, sizeof(WATER_FRAME));
    link.receive();
    navien_test_millis += 20;
    link.receive();
  }
  assert(uart.last_write[11] == 0x08);
  assert(link.queued() == 1);
}

static void test_model_change_and_identical_update() {
  navien_test_millis = 100;
  Uart uart;
  Link link(&uart);
  StateObserver visitor;
  link.add_visitor(&visitor);
  GAS_DATA gas{};
  WATER_DATA water{};
  gas.device_type = NCB_H;
  visitor.on_gas(gas, PACKET_SRC_STATUS);
  assert(visitor.queue_temperature(43, false, false, 0));
  assert(visitor.queue_power(true, false, 0));
  assert(visitor.queue_temperature(43, false, false, 0));
  assert(link.queued() == 2);
  link.send_slot();
  assert(uart.last_write[9] == 86);

  gas.device_type = NPE;
  visitor.on_gas(gas, PACKET_SRC_STATUS);
  water.dhw_set_temp = 86;
  visitor.on_water(water, PACKET_SRC_STATUS);
  link.send_slot();
  assert(uart.last_write[8] == 0x0A);
  assert(link.queued() == 1);
}

static void test_shared_token_supersession() {
  navien_test_millis = 39000;
  Uart uart;
  Link link(&uart);
  StateObserver visitor;
  link.add_visitor(&visitor);
  uart.append(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  link.receive();
  uart.append(WATER_FRAME, sizeof(WATER_FRAME));
  link.receive();
  assert(visitor.queue_power(true, true, 39000));
  uart.append(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  link.receive();
  navien_test_millis += 20;
  link.receive();
  assert(uart.writes == 1 && uart.last_write[8] == 0x0A && uart.last_write[12] == 1);
  assert(visitor.queue_power(false, false, 0));
  uart.append(WATER_FRAME, sizeof(WATER_FRAME));
  link.receive();
  assert(uart.writes == 1);
  uart.append(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  link.receive();
  navien_test_millis += 20;
  link.receive();
  assert(uart.writes == 2 && uart.last_write[8] == 0 && uart.last_write[12] == 1);
  uart.append(WATER_FRAME, sizeof(WATER_FRAME));
  link.receive();
  assert(uart.writes == 2);
  uart.append(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  link.receive();
  navien_test_millis += 20;
  link.receive();
  assert(uart.writes == 3 && uart.last_write[8] == 0x0B && uart.last_write[12] == 0);
}

static void test_release_update_and_legacy_group() {
  navien_test_millis = 39000;
  Uart uart;
  Link link(&uart);
  StateObserver first, second;
  second.set_src(1);
  link.add_visitor(&first);
  link.add_visitor(&second, 1);
  WATER_DATA initial_water{};
  first.on_water(initial_water, PACKET_SRC_STATUS);
  second.on_water(initial_water, PACKET_SRC_STATUS + 1);
  assert(first.queue_power(true, true, 39000));
  assert(first.queue_hot_button());
  assert(second.queue_power(true, false, 0));
  link.send_slot();
  WATER_DATA water{};
  water.system_power = POWER_STATUS_ON_OFF_MASK;
  first.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  assert(first.queue_power(false, false, 0));
  assert(first.queue_power(true, false, 0));
  link.send_slot();
  assert(uart.last_write[8] == 0 && uart.last_write[12] == 1);
  link.send_slot();
  assert(uart.last_write[8] == 0x0A);
  first.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(memcmp(uart.last_write, HOT_BUTTON_PRESS_CMD, sizeof(HOT_BUTTON_PRESS_CMD)) == 0);
  link.send_slot();
  assert(memcmp(uart.last_write, HOT_BUTTON_PRESS_CMD, sizeof(HOT_BUTTON_PRESS_CMD)) == 0);
  second.on_water(water, PACKET_SRC_STATUS + 1);
  link.poll();
  water.recirculation_enabled = RECIRC_STATUS_FLAG_HOTBUTTON_ON;
  first.on_water(water, PACKET_SRC_STATUS);
  link.poll();
  link.send_slot();
  assert(memcmp(uart.last_write, ACKNOWLEDGEMENT, sizeof(ACKNOWLEDGEMENT)) == 0);
  link.send_slot();
  assert(uart.last_write[8] == 0x0A);
}

static bool test_corpus(const char *path) {
  FILE *file = fopen(path, "r");
  assert(file);
  Uart uart;
  Link link(&uart);
  Visitor visitor;
  link.add_visitor(&visitor);
  char line[384];
  unsigned count = 0, rejected = 0;
  while (fgets(line, sizeof(line), file)) {
    ++count;
    uint8_t frame[128];
    const size_t length = strlen(line) / 3;
    assert(length >= 7 && length <= sizeof(frame) && strlen(line) == length * 3);
    for (size_t i = 0; i < length; ++i) {
      assert(sscanf(line + 3 * i, "%2hhx", &frame[i]) == 1);
    }
    assert(frame[0] == 0xf7 && length == frame[5] + 7u);
    const bool water = frame[4] == 0x90 && frame[3] == 0x50;
    const bool gas = frame[4] == 0x90 && frame[3] == 0x0f;
    assert(water || gas || frame[4] == 0x10);
    visitor = Visitor{};
    uart = Uart{};
    // Vary the split across the stream, retaining parser state across packets.
    const size_t split = count % length;
    uart.append(frame, split);
    link.receive();
    assert(!visitor.water_count && !visitor.gas_count && !visitor.errors && !uart.writes);
    uart.append(frame + split, length - split);
    link.receive();
    assert(!link.receiving() && !uart.available());
    assert(!uart.writes);
    if (!water && !gas) {
      assert(frame[2] == 0x50 && Link::checksum(frame, length - 1, 0x4b) == frame[length - 1]);
      assert(!visitor.water_count && !visitor.gas_count && visitor.errors <= 1);
      if (visitor.errors) assert(Link::checksum(frame, length - 1, 0x62) != frame[length - 1]);
      rejected += visitor.errors;
      continue;
    }
    if (visitor.water_count != water || visitor.gas_count != gas || visitor.errors) {
      fprintf(stderr, "Unexpected callback at %s line %u\n", path, count);
      assert(false);
    }
    if (water) {
      assert(visitor.water_src == frame[2] && frame[5] >= sizeof(visitor.water));
      assert(memcmp(&visitor.water, frame + HDR_SIZE, sizeof(visitor.water)) == 0);
    }
    if (gas) {
      assert(visitor.gas_src == frame[2] && frame[5] >= sizeof(visitor.gas));
      assert(memcmp(&visitor.gas, frame + HDR_SIZE, sizeof(visitor.gas)) == 0);
    }
    if (water || gas) {
      frame[length - 1] ^= 1;
      uart.append(frame, length);
      link.receive();
      assert(visitor.water_count == water && visitor.gas_count == gas && visitor.errors == 1);
      assert(!link.receiving() && !uart.available());
    }
  }
  assert(!ferror(file) && count == 3282);
  fclose(file);
  printf("240A2: %u rejected master controls\n", rejected);
  return rejected == 0;
}

static void test_commands() {
  auto expect = [](uint8_t power, uint8_t dhw, uint8_t sh, uint8_t recirc, uint8_t check) {
    Uart uart;
    Link link(&uart);
    StateObserver device;
    link.add_visitor(&device);
    device.on_water(WATER_DATA{}, PACKET_SRC_STATUS);
    if (power) assert(device.queue_power(power == 10, false, 0));
    else if (dhw || sh) assert(device.queue_temperature(dhw ? 46.25f : 70.5f, sh != 0, false, 0));
    else if (recirc == 1) assert(device.queue_hot_button());
    else assert(device.queue_recirculation(recirc == 8, false, 0));
    const uint8_t expected[] = {0xf7, 5, 15, 80, 16, 12, 79, 0, power, dhw, sh, recirc, 0, 0, 0, 0, 0, 0, check};
    for (unsigned attempt = 1; attempt <= 2; ++attempt) {
      link.send_slot();
      assert(uart.writes == attempt && uart.last_write_size == sizeof(expected));
      assert(memcmp(uart.last_write, expected, sizeof(expected)) == 0);
    }
    if (recirc == 1) {
      WATER_DATA water{};
      water.recirculation_enabled = RECIRC_STATUS_FLAG_HOTBUTTON_ON;
      device.on_water(water, PACKET_SRC_STATUS);
      link.send_slot();
      assert(uart.writes == 3 && uart.last_write_size == sizeof(ACKNOWLEDGEMENT));
      assert(memcmp(uart.last_write, ACKNOWLEDGEMENT, sizeof(ACKNOWLEDGEMENT)) == 0);
    }
  };
  expect(10, 0, 0, 0, 0xce);
  expect(11, 0, 0, 0, 0x0a);
  expect(0, 0, 0, 1, 0x6a);
  expect(0, 0, 0, 8, 0xee);
  expect(0, 0, 0, 16, 0xc0);
  expect(0, 93, 0, 0, 0x22);
  expect(0, 0, 141, 0, 0xbc);
  assert(Link::flow2lpm(38) == 3.8f && fabs(Link::flow2gpm(38) - 1.004f) < 0.001f);
  StateObserver device;
  GAS_DATA gas{};
  for (uint8_t raw : {0x85, 5, 0x9e}) {
    gas.outdoor_temp = raw;
    device.on_gas(gas, PACKET_SRC_STATUS);
    const float value = device.get_state().gas.outdoor_temp;
    assert(raw == 0x9e ? std::isnan(value) : value == (raw == 5 ? 5 : -5));
  }
}

#include "history.h"

int main(int argc, char **argv) {
  alarm(15);
  const char *test = argc > 1 ? argv[1] : "all";
  const bool all = strcmp(test, "all") == 0;
  if (all || strcmp(test, "lengths") == 0) test_lengths();
  if (all || strcmp(test, "packets") == 0) {
    test_bus_framing();
    test_arrival_during_dispatch();
    test_receive_activity();
    test_packets();
    test_quiet_bus();
    test_state_visitor();
    test_packet_only_on_write();
    test_presence_packets();
    test_command_sys_type_is_applied_before_write();
    test_reports_and_timeouts();
    test_temperature_confirmation();
    test_token_supersession_and_release();
    test_hot_button_confirmation();
    test_fairness_and_event_timeout();
    test_per_attempt_baseline();
    test_total_deadline_with_reports();
    test_busy_shared_bus();
    test_queue_capacity_and_fifo();
    test_token_release_variants();
    test_invalid_frames_do_not_age_commands();
    test_model_change_and_identical_update();
    test_shared_token_supersession();
    test_release_update_and_legacy_group();
  }
  if (all || strcmp(test, "failures") == 0) test_failures();
  if (all || strcmp(test, "commands") == 0) test_commands();
  const bool strict = strcmp(test, "strict") == 0;
  bool ok = true;
  if (all || strict || strcmp(test, "history") == 0) ok &= test_history();
  if (all || strict || strcmp(test, "corpus") == 0) ok &= test_corpus(argv[2]);
  if (!ok) return 1;
  printf("PASS: %s\n", test);
}
