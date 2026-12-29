# Receive framing and buffer bounds

The ESPHome parser uses a 128-byte receive buffer. The header is six bytes;
the byte at offset 5 declares the payload length, excluding the header and
the one-byte checksum. Total frame size is therefore `6 + payload_length + 1`.
The largest payload that fits this buffer is 121 bytes.

For example, this malformed header declares a 122-byte payload:

```text
f7 05 0f 50 00 7a
```

`f7` is the marker, `05` the system type, `0f` the source, `50` the
destination, `00` an unsupported direction, and `7a` the payload length.
The required 129 bytes exceed the receive buffer. The parser rejects the
header before reading its body, regardless of the direction. A length byte
of `ff` is also rejected before adding the checksum length in an 8-bit type
could wrap to zero. The length check uses `size_t` before narrowing to the
UART interface's 8-bit read length.

On rejection, the parser logs the invalid header and resumes searching for
`f7` without notifying visitors. It does not wait for the untrusted length
to arrive. Remaining bytes are scanned as potential packet starts; an
embedded marker can be mistaken for a new header. This is marker-based
resynchronization, not a guarantee of recovering the immediately next frame
from arbitrary noise. No queued command is consumed or transmitted for the
rejected header.

After processing a frame, the receiver checks the UART again. It can process
another frame that arrived during dispatch in the same call. If the next
header or body is incomplete, it returns to the ESPHome loop without waiting
for more bytes. Continuous complete frames can extend a single call.

While seeking the marker, the receiver peeks at `f7` and leaves it in the UART for the full
six-byte header read. It then reads the payload and checksum together.
For example, `f7 05 50` starts a header for system `05` and source `50`.
Those three bytes stay in the UART while the receiver waits for the rest.

The receiver allows 100 ms from marker detection for the header and another
100 ms from the header read for the body. Polling a partial batch does not
restart the interval. A complete batch is accepted even if polling was delayed.
If the batch is still incomplete at timeout, the receiver drains the queued
bytes into the frame buffer, logs the incomplete frame and resumes seeking.
This can discard a later marker mixed into the incomplete batch.

A failed read resets the parser and reports a communication error. Because
a failed UART read can consume bytes, every read attempt restarts the 20 ms
quiet interval for pending replies, including a failed timeout drain.
Replies require an empty UART while seeking the next marker.

The bound applies to all system types and source addresses. It describes
this implementation's storage capacity, not a protocol maximum for every
Navien model. No NPE/NCB-specific decoding, checksum selection, or command
timing is changed. Packet-type-specific minimum lengths and general noise
recovery are outside this change.

The native regression suite uses the water/gas captures already recorded in
`src/checksum.cpp`, including cascade packets with source `51`. For example,
this complete water frame has a 34-byte payload and checksum `65`:

```text
f7 05 50 50 90 22 42 00 00 25 14 56 49 49 00 00 00 00 00 00
88 c2 00 20 02 00 00 00 21 03 99 08 00 02 00 00 00 00 00 00 65
```

It routes to the water-status callback with source `50`. The DHW setpoint at
offset 11 is `56` (86 half-degrees, or 43 °C); the inlet and outlet values are
both `49` (36.5 °C). See [the test instructions](../tests/README.md) to run
the parser against these captures and malformed inputs without hardware.
