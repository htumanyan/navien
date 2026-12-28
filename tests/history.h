#pragma once

enum class Kind {
  water_status, gas_status, control, navilink_present, cascade_discovery,
  cascade_poll_or_reply, prefix, missing_checksum, oversized_header, noise,
  malformed_buffer, stream
};

struct Spec {
  const char *id;
  Kind kind;
  uint8_t size;
  uint8_t bytes[90];
  int seed4b;
  int seed62;
  float fields[8];
};

#include "history_data.h"

static void verify_fields(const Spec &spec, const Visitor &visitor) {
  const float *v = spec.fields;
  StateObserver device;
  device.set_src(spec.bytes[2] - PACKET_SRC_STATUS);
  if (spec.kind == Kind::water_status) {
    device.on_water(visitor.water, visitor.water_src);
    const auto &water = device.get_state().water;
    const auto &w = visitor.water;
    assert(visitor.water_src == spec.bytes[2]);
    assert(memcmp(&w, spec.bytes + HDR_SIZE, sizeof(w)) == 0);
    assert(water.dhw_set_temp == v[0] && water.outlet_temp == v[1]);
    assert(water.inlet_temp == v[2] && Link::flow2lpm(w.water_flow) == v[3]);
    assert(w.operating_capacity * 0.5f == v[4]);
    assert(bool(w.system_power & POWER_STATUS_ON_OFF_MASK) == v[5]);
    assert(bool(w.recirculation_enabled & RECIRC_STATUS_FLAG_SCHEDULED_ON) == v[6]);
    assert(bool(w.recirculation_enabled & RECIRC_STATUS_FLAG_HOTBUTTON_ON) == v[7]);
  } else if (spec.kind == Kind::gas_status) {
    device.on_gas(visitor.gas, visitor.gas_src);
    const auto &gas = device.get_state().gas;
    const auto &g = visitor.gas;
    assert(visitor.gas_src == spec.bytes[2]);
    assert(memcmp(&g, spec.bytes + HDR_SIZE, sizeof(g)) == 0);
    assert(gas.dhw_set_temp == v[0] && gas.outlet_temp == v[1]);
    assert(gas.inlet_temp == v[2] && gas.sh_set_temp == v[3]);
    assert(g.heat_capacity * 0.5f == v[4] && g.device_type == v[5]);
    assert((g.current_gas_lo | (g.current_gas_hi << 8)) == v[6]);
    assert(bool(g.system_status_2 & SYS_STATUS_2_HOTBUTTON_ENABLED) == v[7]);
  }
}

struct Replay {
  Uart uart;
  Link link{&uart};
  Visitor visitor;
  bool detected = false;

  Replay() { link.add_visitor(&visitor); }

  bool feed(const Spec &spec, bool fragmented) {
    uart = Uart{};
    visitor = Visitor{};
    const Kind kind = spec.kind;
    const bool partial = kind == Kind::prefix || kind == Kind::missing_checksum;

    if (fragmented) {
      for (unsigned i = 0; i < spec.size; ++i) {
        uart.append(spec.bytes + i, 1);
        link.receive();
        if (i + 1 < spec.size && kind != Kind::stream) {
          assert(!visitor.water_count && !visitor.gas_count && !visitor.errors && !uart.writes);
        }
      }
    } else {
      uart.append(spec.bytes, spec.size);
      link.receive();
    }
    const bool master_control = spec.bytes[2] == 0x50 && spec.bytes[4] == 0x10 && spec.seed4b >= 0;
    if (!master_control) assert(visitor.errors == (kind == Kind::malformed_buffer));
    else {
      assert(spec.seed4b == spec.bytes[spec.size - 1]);
      assert(visitor.errors <= 1);
    }
    assert(visitor.gas_count == (kind == Kind::gas_status));
    assert(uart.writes == 0);
    if (kind == Kind::navilink_present) detected = true;
    assert(link.is_other_navilink_installed() == detected);
    assert((link.state() != INITIAL) == (partial || kind == Kind::stream));

    assert(visitor.water_count == (kind == Kind::water_status || kind == Kind::stream));
    verify_fields(spec, visitor);
    return !master_control || !visitor.errors;
  }
};

static bool test_history() {
  unsigned unexpected = 0;
  for (const auto &spec : specs) {
    if (spec.seed4b >= 0) {
      const uint8_t n = spec.size - (spec.kind != Kind::missing_checksum);
      assert(Link::checksum(spec.bytes, n, 0x4b) == spec.seed4b);
      assert(Link::checksum(spec.bytes, n, 0x62) == spec.seed62);
    }
    Replay whole, fragmented;
    const bool ok = whole.feed(spec, false);
    assert(fragmented.feed(spec, true) == ok);
    if (spec.bytes[4] == 0x90 && spec.bytes[5] == 2) {
      Replay primed;
      primed.uart.append(WATER_FRAME, sizeof(WATER_FRAME));
      primed.link.receive();
      assert(primed.visitor.water_count == 1);
      assert(primed.feed(spec, false));
    }
    if (spec.bytes[2] == 0x50 && spec.bytes[4] == 0x10 &&
        spec.seed62 >= 0 && spec.seed62 != spec.seed4b) {
      // A control frame from the master must not fall back to the controller seed.
      Replay wrong_seed;
      wrong_seed.uart.append(spec.bytes, spec.size);
      wrong_seed.uart.input[spec.size - 1] = spec.seed62;
      wrong_seed.link.receive();
      assert(wrong_seed.visitor.errors == 1);
      assert(!wrong_seed.visitor.water_count && !wrong_seed.visitor.gas_count);
    }
    if (!ok) {
      fprintf(stderr, "Rejected master control %s\n", spec.id);
      ++unexpected;
    }
    if (spec.kind == Kind::control || spec.kind == Kind::navilink_present) {
      // Compare the supported un-tokenized setpoint encoder with captured bytes.
      const auto *b = spec.bytes;
      if (spec.kind == Kind::control && b[1] == 5 && !b[12] && (b[9] || b[10])) {
        Uart tx;
        Link link(&tx);
        StateObserver device;
        link.add_visitor(&device);
        device.on_water(WATER_DATA{}, PACKET_SRC_STATUS);
        assert(device.queue_temperature((b[9] ? b[9] : b[10]) / 2.0f, b[10] != 0, false, 0));
        link.send_slot();
        assert(tx.last_write_size == spec.size);
        assert(memcmp(tx.last_write, b, spec.size) == 0);
      }
      Replay bad;
      bad.uart.append(spec.bytes, spec.size);
      bad.uart.input[spec.size - 1] ^= 1;
      bad.link.receive();
      assert(bad.visitor.errors == 1 && !bad.link.is_other_navilink_installed());
      assert(!bad.visitor.water_count && !bad.visitor.gas_count);
    }
  }
  const int *event = streams;
  while (event < streams + sizeof(streams) / sizeof(streams[0])) {
    Replay session;
    while (*event >= 0) {
      assert(session.feed(specs[*event], true));
      ++event;
    }
    ++event;
  }
  printf("History: %u rejected master controls\n", unexpected);
  return unexpected == 0;
}
