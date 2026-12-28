# Original NPE-A command timing

An original NPE-240A may ignore a scheduled recirculation command or report permission enabled again after confirming OFF. A periodic controller can transmit just as the next heater report starts, even after a long idle interval. Synchronized mode schedules one reply between reports. The heater's internal timeout behavior is unconfirmed.

## Configuration

Add the following fields to the primary Navien sensor. The two diagnostic text sensors are optional.

```yaml
sensor:
  - id: !extend navien_main
    command_mode: navilink
    command_mode_status:
      name: "Navien Command Mode"
    transmission_timing:
      name: "Navien Transmission Timing"
```

| Command mode | Original NPE | Other recognized models |
| --- | --- | --- |
| `legacy` (default) | Immediate replies | Immediate replies |
| `auto` | Synchronized | Legacy |
| `navilink` | Synchronized | Periodic (5 s announcements, at least 50 ms idle) |

The primary sensor selects timing for the shared bus. Auto and NaviLink wait for a recognized primary gas report before encoding commands. During startup, only the latest request per category is retained for up to eight seconds. An unsupported model displays its numeric ID and leaves timing at `awaiting_model` on startup. Legacy starts immediately. The power switch waits for reported state at boot in all modes. An explicit request is required to change power.

## Wire behavior

A valid primary (0x50) water or gas report of the expected length opens a reply window 75–115 ms after the software reads the body. New input cancels the window. A missed deadline skips the reply. A queued command replaces the presence announcement. Detecting a separate NaviLink suppresses these synchronized writes. Software timestamps may differ from wire times.

The tokenized commands adapt [shinerblue’s command mode work in PR #96](https://github.com/htumanyan/navien/pull/96). In a 19-byte control frame, zero-based byte 8 encodes power, byte 9 the DHW setpoint in half degrees Celsius, and byte 11 scheduled permission (0x08 on, 0x10 off). Three recirculation writes and a cleared follow-up share the nonzero token at byte 12. The token derives from uptime in 39-second intervals. Check confirmation against the permission bit, independent of pump activity. Retry an unconfirmed request at most three times at eight-second intervals when water reports arrive. Retries stop on confirmation.

## Example from the upstream water fixture

```text
F7 05 50 50 90 22 42 00 00 25 14 56 49 49 00 00
00 00 00 00 88 C2 00 20 02 00 00 00 21 03 99 08
00 02 00 00 00 00 00 00 65
```

In WATER_FRAME from tests/frames.h, zero-based byte 5 is 0x22 (34 payload bytes). Byte 8 is 0x00 (idle). Byte 33 is 0x02, so scheduled recirculation is allowed even though the heating mode is idle. These are unscaled bit fields. Byte 40 is the checksum. The length guard runs before any visitor reads fields, including the NHB-H fields at offsets 35 and 39.

## Validation

Run `sh tests/run.sh` and `sh tests/test-startup.sh` with a C++17 compiler. Validate and compile the device configuration in ESPHome. On an original NPE, check that Transmission Timing reports `status_synchronized`. Verify normal hot water and manual scheduled permission changes under supervision before testing an overnight schedule. Compare permission, pump activity and morning reactivation against the schedule.

A malformed frame does not clear entity states. Connection Status goes offline after a polling interval without valid reports for the unit. Retained readings may be stale. Water and gas readings resume independently when fresh reports arrive.
