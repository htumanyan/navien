# Navien Protocol Data Flow (RS-485)

This document summarizes observed and inferred data-flow rules for Navien packet headers.

## Header Field Semantics

### Source (`src`)

| Field | Value | Role / Semantics | Where It Is Used |
|---|---:|---|---|
| `src` | `0x01` | Peer/panel endpoint used by observed handshake/control-init traffic | Header comments and observed traffic |
| `src` | `0x0F` | Local gateway/controller ID (outbound sender) | Outbound builders set `src=0x0F` |
| `src` | `0x50` | Primary boiler telemetry source | Main parser status path, CRC seed `0x4B` branch |
| `src` | `0x50..0x5F` | Cascade unit source range (`0x50` base + unit index) | `Navien::on_water/on_gas` filter uses `PACKET_SRC_STATUS + src_`; Navien uses `0x50` and above for cascaded units (second, third, ... up to 15 units) |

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
| status apply gate | `src == 0x50 + src_` | Required per-instance for water/gas state apply |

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
| `src == 0x50 + src_` (in Navien instance) | Water/gas state applied for matching unit only |

## Queued Control Commands

Entity commands use a `std::list` FIFO with a capacity of eight pointers to
persistent command objects per state visitor. List nodes allocate dynamically;
command objects and release storage are owned by the visitor. Power, DHW
temperature, space-heating temperature, and scheduled
recirculation each have their own command object. A newer request for the same
setting replaces its queued or active target without changing its FIFO position;
an identical encoded target and command mode do not restart it. Up to four
HotButton events can be pending, each with its own FIFO position. Power,
temperature and scheduled recirculation commands are sent in quiet reply slots
and retried until the requested state is reported after a transmission. Power
and recirculation use the water report; space-heating temperature uses the gas
report. DHW temperature uses the gas report for space-heating models and the
water report for identified tankless models. Unknown or unidentified models do
not confirm DHW commands. Reports from a different source or reports received
before the latest transmission attempt do not confirm a command. Each attempt
captures the target visitor's current water and gas report revisions; only a
valid, subsequent relevant report can confirm it.

A communication error invalidates water and gas reports for confirmation but
leaves the decoded state cached. Confirmation requires the relevant report to
arrive after the error as well as after the latest transmission. DHW confirmation
also requires a gas report since the error to identify the model. When the
reported device type changes, a tankless DHW command requires a water report from
after that change; a water report from the previous type cannot confirm it.

## Connection Activity

Each state visitor tracks its own source. A valid water or gas report from
`0x50 + src_` marks that visitor connected and refreshes its activity time;
other sources and malformed packets do not. At every visitor poll, including
when no packets arrive, 5 seconds of silence marks that source disconnected.
Elapsed time uses unsigned 32-bit subtraction, including across clock rollover.
The link processes all currently buffered frames before polling visitors, so a
matching report already in the buffer refreshes activity before a timeout check.

The visitor receives a platform-neutral `uint32_t (*)()` millisecond clock via
`set_clock()`. The link installs its `millis()` adapter when registering a
visitor; standalone consumers must supply their own clock. Without a clock,
reports still mark the visitor connected, but silence cannot be timed out and
`get_command()` does not return commands. An incomplete frame may defer the
link's connection checks for up to the frame timeout while it is being received.
The connection sensor reports the visitor's state on its normal update interval.
Only fresh report types are published, and previously published values are not
replaced with fabricated zero or false readings after an error or timeout.
The last published entity values can therefore remain visible until fresh
reports arrive; the connection sensor indicates whether the source is active.

On a connected-to-disconnected transition, the visitor invalidates report
freshness and discards queued and active commands, including pending replacement
targets and any pending release. An interrupted press or tokenized command is
not resumed after reconnection; its effect on the unit is unknown. The initial
never-connected state and a transient communication error do not flush the
queue; commands queued while disconnected remain pending for reconnection.

## Command Attempts

Visitor commands using legacy encoding have at most two transmissions. Tokenized power and DHW
commands have at most five; tokenized scheduled recirculation has at most three.
Tokenized power, DHW and scheduled recirculation send their primary transmissions
in consecutive eligible slots, followed by their same-token release in the next
eligible slot. If the requested state is confirmed sooner, the release follows
that confirmation. After the release, the command continues to wait for fresh
state confirmation. After the last primary attempt, three subsequent valid,
relevant reports without a match exhaust the confirmation window. Only valid
reports from the command's source and relevant water or gas report type count;
malformed, unrelated, and wrong-source frames do not. A separate 15-second
total deadline starts with the first primary attempt, even when nonmatching
reports continue or no further eligible slots are available. Neither reports
nor time before the first attempt count against a pending command. While a
retry still needs an eligible slot, ongoing relevant reports do not cause
report-count exhaustion, but the total deadline still applies.
Each tokenized command retains its
same-token release independently of the FIFO capacity. If an already-sent
tokenized setting is replaced before its release, that release is transmitted
before the latest target, even when further updates arrive in the meantime.
The latest target gets a fresh retry count, total deadline, and report baseline; it
cannot be confirmed by a report received before its own transmission. A HotButton
command sends up to two presses, then waits for a fresh water report showing the
HotButton active bit before sending its release. If no such report arrives, it
attempts the release after 15 seconds from the first press. A matching active bit
does not prove a new press was accepted if it was already set. While connected,
a release remains pending until an eligible slot is available. A full queue rejects new command objects but accepts updates to a setting
already in the queue. With another NaviLink present, its existing slot restrictions
still apply; a release can therefore remain pending until an eligible slot
appears. A delayed retry of the full recirculation group is not implemented;
its timing and behavior require future hardware validation.

The link polls every visitor on each receive loop, including loops with no
frames. Each visitor decides when its active command is complete, has exhausted
its report window, or has timed out, and advances its own FIFO. The link selects
ready visitor commands and the legacy link queue in round-robin order. Once a
visitor's command starts, that visitor retains its turn through retries and
the wait for confirmation, until completion or timeout. Any required release
retains the turn until it can be sent; unrelated visitor commands and legacy
groups cannot interleave. Legacy command groups likewise retain their turn
until the group ends. When nothing is ready, the link sends `NAVILINK_PRESENT`
in an eligible quiet slot only when no other NaviLink is present.
`get_packet(len, now)` is called only after the link has validated an eligible
transmit slot and is ready to hand the packet to the UART. It records each
primary attempt's current source-matched report revisions and timestamp,
advances the retry count, and advances send-only press or release steps. It
must return a valid fixed command packet; an implementation returning a null
pointer or invalid length must not change attempt counts, baselines, timers,
or send-only state. The link rejects such a packet, but cannot undo mutations
made by a broken implementation. Tests inspect transmitted UART data rather
than calling `get_packet` to peek. A UART
write has no success return value: a write attempt is not proof of delivery or
physical execution, and setting completion requires a subsequent matching
report.
The public link API retains its original fixed-repeat behavior. Queueing and
reported-state matching do not prove physical execution; a unit may ignore a
command, and model-specific report fields can behave differently. In
particular, the gas report is required to identify the appropriate DHW source.

All existing control templates target destination `0x50`. Cascade telemetry
sources do not establish how to address individual cascade units, so
`NavienBase` rejects entity commands for nonzero source indexes with a warning.
Telemetry remains available for those sources, and the public link API is
unchanged. The cascade example no longer exposes the subunit power switch;
its subunit sensors and the primary-unit controls remain available.

Example using existing NPE framing:

```text
Control: F7 05 0F 50 10 0C 4F 00 0A 00 00 00 00 00 00 00 00 00 CE
Decoded: controller 0F -> unit 50, power on (byte 8 = 0A)

Recirc:  F7 05 0F 50 10 0C 4F 00 00 00 00 08 00 00 00 00 00 00 EE
Decoded: controller 0F -> primary unit 50, scheduled recirculation on (byte 11 = 08, no token)

Water:   F7 05 50 50 90 22 42 00 00 25 14 56 49 49 00 00 00 00 00 00 88 C2 00 20 02 00 00 00 21 03 99 08 00 02 00 00 00 00 00 00 65
Decoded: source 50, power on (byte 9 = 25, bit 0 set), DHW setpoint 43 C (byte 11 = 56, in half-degrees C)
```

The water frame confirms a queued power-on command only when received from the
configured source after the command has been transmitted. NCB-H and other
space-heating models use their gas DHW setpoint for temperature confirmation;
their command system-type selection remains unchanged.
