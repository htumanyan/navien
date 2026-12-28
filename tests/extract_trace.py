"""Extract complete 240A2 packets from ESPHome's two-line navien.link dumps."""
import re
import sys

pending = b""
dropped = 0
for line in sys.stdin:
    match = re.search(r"navien\.link:(232|238)\]:\s+([A-F0-9 ]+)$", line)
    if not match:
        continue
    chunk = bytes.fromhex(match[2])
    if match[1] == "232":
        dropped += bool(pending)
        pending = chunk
        continue
    frame = pending + chunk
    pending = b""
    if len(frame) >= 7 and frame[0] == 0xF7 and len(frame) == frame[5] + 7:
        print(frame.hex(" ").upper())
    else:
        dropped += 1
print(f"Skipped {dropped + bool(pending)} incomplete dumps", file=sys.stderr)
