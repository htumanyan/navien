# Navien Protocol Data Flow (RS-485)

This document summarizes observed and inferred data-flow rules for Navien packet headers.

## Header Field Semantics

### Source (`src`)

| Field | Value | Role / Semantics | Where It Is Used |
|---|---:|---|---|
| `src` | `0x01` | Peer/panel endpoint used by observed handshake/control-init traffic | Header comments and observed traffic |
| `src` | `0x0F` | Local gateway/controller ID (outbound sender) | Outbound builders set `src=0x0F` |
| `src` | `0x50` | Primary boiler telemetry source | Main parser status path, CRC seed `0x4B` branch |
| `src` | `0x50..0x5F` | Cascade unit source range (`0x50` base + unit index) | `Navien::on_water/on_gas` filter uses `PACKET_SRC_STATUS + src`; Navien uses `0x50` and above for cascaded units (second, third, ... up to 15 units) |

### Destination (`dst`)

| Field | Value | Role / Semantics | Where It Is Used |
|---|---:|---|---|
| `dst` | `0x01` | Handshake target peer | Handshake builder sets `dst=0x01` |
| `dst` | `0x0F` | Local gateway/controller destination | Parser accepts for status import |
| `dst` | `0x50` | Main boiler destination path | Parser accepts for status import |
| `dst` | other values | Not imported into water/gas status callbacks | `parse_status_packet()` switches only on `0x50`/`0x0F` |

## Related Fields

| Related Field | Value | Semantics |
|---|---:|---|
| `direction` | `0x10` | Control packet path |
| `direction` | `0x90` | Status packet path |
| parser gate | `direction == 0x90` | Required for status packet parsing |
| status apply gate | `src == 0x50 + src` | Required per-instance for water/gas state apply |

## Observed / Inferred Flow Patterns

| Src | Dst | Direction | Meaning | Status |
|---:|---:|---:|---|---|
| `0x0F` | `0x01` | `0x10` | Local gateway sends handshake/control-init packet to peer/panel endpoint | Observed |
| `0x01` | `0x0F` (likely) | `0x10` | Peer/panel-origin packet path | Inferred from comments and observed traffic |
| `0x0F` | `0x50` | `0x10` | Local gateway sends control requests toward main boiler node | Observed (command templates/builders) |
| `0x50` | `0x0F` | `0x90` | Main boiler telemetry/status accepted by parser for local import | Observed |
| `0x50` | `0x50` | `0x90` | Main-node loop/forwarded status path still accepted by parser | Observed |
| `0x50..0x5F` | `0x50` or `0x0F` | `0x90` | Cascade unit source range; per-instance apply uses `src-0x50` mapping | Inferred from instance filtering |

## Validation Rules

| Validation Rule | Semantics |
|---|---|
| `direction == 0x90` | Status CRC/parse path |
| `direction == 0x10 and src == 0x0F` | Controller packet handling after validation |
| `direction in {0x90, 0x10} and src == 0x50` | Receive checksum uses seed `0x4B` |
| `direction in {0x90, 0x10} and src != 0x50` | Receive checksum uses seed `0x62` |
| `direction == 0x90 and dst in {0x50, 0x0F}` | Status segment routed to water/gas callbacks |
| `src == 0x50 + src` (in Navien instance) | Water/gas state applied for matching unit only |

## Control Commands

All settings travel in one 19-byte control packet (`0x4F`). `NavienCommand`
holds the requested value of each one, and zero means "no change":

| Byte | Setting | Values | Confirmed by |
|---:|---|---|---|
| 8 | Power | `0x0A` on, `0x0B` off | Water report, byte 9 bit 0 |
| 9 | DHW setpoint | Half-degrees C | Water report for tankless models, gas report for models with space heating |
| 10 | Space-heating setpoint | Half-degrees C | Gas report |
| 11 | Scheduled recirculation | `0x08` on, `0x10` off | Water report |
| 11 | Hot button | `0x01` | Water report, hot button active flag |
| 12 | Token | Always `0x00` | - |

Some controllers put a varying value in byte 12. We found no code that produces
it in the NaviLink Light firmware, and no proof that units need it, so we leave
it at zero.

`NavienLink` owns the `NavienCommand` and decides when it may transmit: one
packet per slot, once the bus has been quiet for 20 ms after a received frame.
`Navien` only calls its setters.

## Connection Activity

Each `Navien` instance tracks its own source. Every valid water or gas report
from `0x50 + src` increments `received_cnt`; other sources and malformed
packets do not. `Navien::update()` compares it with `updated_cnt`, the count at
the previous update. If it grew, the source is connected. If not, the source is
marked disconnected and both counters are reset.

Detection therefore depends on `update_interval`: with the default 5 seconds, a
silent source is reported disconnected after about 5-10 seconds, and a returning
source is reported connected at the next update. An interval shorter than the
normal gap between reports (up to 3.3 seconds in a two-unit 240A2 capture) can
report false disconnects. A communication error also clears `is_connected` until
the next update.

While a source is disconnected, `update()` publishes only the connection and
NaviLink-detection sensors. Previously published values remain visible in Home
Assistant and are not replaced with fabricated zero or false readings. With
`real_time` enabled, readings resume with the first valid report.

While the primary unit is disconnected, every update also drops its pending
commands, so that an old request can't reach the unit when it returns. A command
requested during an outage is dropped at the next update. Commands are rejected
until the first valid report since boot.

## Command Attempts

All settings follow the same rule. The packet is sent in each available slot until:

- the primary unit has reported every requested value, or
- it has been sent 20 times since the latest request (about 4 seconds with slots 200 ms apart), which
  logs a warning, or
- the primary unit is disconnected.

There is no timer. Settings requested together share the packet and its attempt
count. A setting leaves the packet as soon as it is reported, while the others
stay. Any new request restarts the count, and giving up drops everything that is
still in the packet.

The hot button is the exception: it has its own count of 20. It is a press
rather than a value, so changing another setting must not prolong it.

Only reports from `0x50` count, and only after the latest request was sent at
least once. An unconfirmed DHW setpoint keeps being sent until a gas report has
identified the model, because combi units can report heating-loop values in the
water report. A matching report does not prove that our packet caused it: for
example, the hot button may already have been active.

After the last setting has been confirmed or given up, one all-zero control
packet is sent. Otherwise, when there is nothing to send, the link sends
`NAVILINK_PRESENT`, unless another NaviLink is present on the bus.

All existing control templates target destination `0x50`. Cascade telemetry
sources do not establish how to address individual cascade units, so
`NavienBase` rejects entity commands for nonzero source indexes with a warning.
Telemetry remains available for those sources. The cascade example no longer exposes the subunit power switch;
its subunit sensors and the primary-unit controls remain available.

Example using existing NPE framing:

```text
Control: F7 05 0F 50 10 0C 4F 00 0A 00 00 00 00 00 00 00 00 00 CE
Decoded: controller 0F -> unit 50, power on (byte 8 = 0A)

Recirc:  F7 05 0F 50 10 0C 4F 00 00 00 00 08 00 00 00 00 00 00 EE
Decoded: controller 0F -> primary unit 50, scheduled recirculation on (byte 11 = 08)

Water:   F7 05 50 50 90 22 42 00 00 25 14 56 49 49 00 00 00 00 00 00 88 C2 00 20 02 00 00 00 21 03 99 08 00 02 00 00 00 00 00 00 65
Decoded: source 50, power on (byte 9 = 25, bit 0 set), DHW setpoint 43 C (byte 11 = 56, in half-degrees C)
```

The water frame confirms a power-on command only when received from the primary
unit after the command has been transmitted. NCB-H and other
space-heating models use their gas DHW setpoint for temperature confirmation;
their command system-type selection remains unchanged.
