# Native parser regression tests

Run from the repository root on macOS or Linux with Python 3.9+, Perl and a C++17 compiler
supporting AddressSanitizer and UndefinedBehaviorSanitizer (Clang or GCC):

```sh
./tests/run.sh
```

Set `CXX` to select a compiler executable. The runner normally enables both
sanitizers. On Darwin 27.0 with the default system compiler, it uses only
UndefinedBehaviorSanitizer because the installed AddressSanitizer runtime can
hang before the tests start. To try both with another compiler, use
`CXX=/path/to/clang++ SANITIZERS=address,undefined ./tests/run.sh`.
The runner reports a warning when it uses only UndefinedBehaviorSanitizer.

The shell runner creates a temporary stub of the ESPHome logging header and
compiles the production protocol layers (`NavienBus`, `NavienLink`,
`NavienCommand` and `NavienDevice`) unchanged. They must not use anything else
from the platform: time and UART access go through `NavienUartI`. No ESPHome installation
or heater is required. All UART writes go to a fixed-size mock buffer.
An external 15-second timeout also catches hangs before the test executable
reaches `main`, including sanitizer startup failures.

Coverage:

- All 256 declared payload lengths, both header-only and with buffered bodies.
- Rejection before a body read, notification of multiple visitors, unchanged
  pending commands, and recovery through noise and another oversized header.
- Captured water/gas packets from `src/checksum.cpp`, with both checksum seeds,
  callback payload/source checks, bad checksums, and NaviLink detection.
- Every split point in a water frame, including header and checksum splits.
- A failed read at every byte position in a water frame, followed by recovery
  and pending-command transmission.
- Complete and partial gas frames arriving during a water frame callback.
- Timeout drains at every incomplete frame length, including clock rollover.
- The 20 ms quiet interval after failed normal reads and timeout drains,
  with zero or partial consumption.

Cases can be run separately:

```sh
./tests/run.sh --case lengths
./tests/run.sh --case packets
./tests/run.sh --case failures
```

To compare with another checkout that implements the same UART interface,
use `--source /path/to/checkout/esphome/components/navien`. The mock checks
that every byte read has data available. The framing tests inspect the
receive state and UART contents after partial reads, failures and timeouts.

These tests verify the parser and its UART/callback boundary. They do not
replace an ESPHome firmware build or live RS-485/control validation.

## Two-unit replay and command checks

Run `./tests/run.sh --case corpus` or `./tests/run.sh --case commands`.
Both run by default. The macOS runner falls back to the active SDK headers
if the compiler cannot find libc++.

`240a2.hex` contains the complete frames from the local ESPHome 2025.12.2
log `navien_240a2_2units.txt`, in capture order with repeats. To reproduce it,
run `python3 tests/extract_trace.py < navien_240a2_2units.txt > tests/240a2.hex`.
The extractor recognizes this build's log lines 232 and 238. Seven incomplete
dumps were skipped. No checksum was repaired or synthesized.

The 3,282 frames (708 distinct) include 928 water and 946 gas reports from
sources 0x50 and 0x51, plus 1,408 inter-unit control frames. Replay checks
fragmentation, callback counts, source, payload, quiet-bus behavior and rejection
of a copy of each report with a flipped checksum bit. Inter-unit controls
should produce no telemetry or communication errors.

Command tests cover the encoding of every setting, repeats until confirmed,
giving up after 20 attempts, several settings in one packet, newer requests,
dropping everything after an outage, the all-zero packet that follows, and which
report confirms the DHW setpoint on each model.
The two synthetic setpoint checksum bytes are regression baselines from the existing
implementation. They have no independent hardware confirmation.

## ChatGPT trace corpus

Python 3.9+ is required for the offline fixture generator. Run
`./tests/run.sh --case history` for the downloaded corpus or
`./tests/run.sh --case strict` to run both replay sets. All modes now fail
on any rejected valid master control. No account, network or live device is needed.

`navien_trace_corpus.json` is the original 2026-12-27 Create Trace Corpus
attachment. It preserves attribution, source locators, timestamps and limitations.
The generator checks references and occurrence counts across 530 occurrences
and 43 sessions. It compiles 144 unique specimens into temporary C++ data.
Each runs whole and byte by byte. Only the three distinct continuous Saleae
captures and one contiguous forum stream also run with shared parser state.
Replay preserves order, without simulating wall-clock timing.

Tests compare both production checksum seeds against the supplied values for
106 complete and 13 missing-checksum vectors. Missing bytes stay missing.
Tests check status callback payloads and selected field conversions, control
corruption, presence detection and setpoint encoding without a token.
The 40 narrative observations remain evidence for device-level tests. The
harness does not simulate heater responses or ESPHome entity publication.

Both short cascade replies are tested after a full water packet. Neither
may publish stale water data. The retransmission branch already handles them.

The tests require seed 0x4B for master controls. At d0152d2 the bus rejected
four history vectors and 1,406 of 1,408 master controls in the local capture.
Two controls match both seeds. History replay also checks that a distinct
checksum generated with 0x62 is rejected for a master control.
