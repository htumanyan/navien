# Instantaneous gas input

The optional **Current Gas Usage kW** sensor copies the filtered value from
`gas_current_btu`. The legacy entity keeps its historical `BTU` label, but
the value represents a rate in BTU/h. Divide by 3,412 to get kW of gas input.
This conversion does not affect cumulative Therms or CCF.

In this NPE status frame from the trace corpus, bytes 22–23 (zero-based)
are `08 46`, or 17,928 in little-endian order.

```text
F7 05 50 0F 90 2A 45 00 01 01 14 03 1F 00 5D 58 58 00 00 00 48 01 08 46 A0 48 00 00 01 08 53 23 6A C7 22 00 59 03 00 00 00 00 A6 49 00 00 01 00 B9
```

The legacy filter gives 17,928 × 3.968 = 71,138 BTU/h, about 20.85 kW.
Byte 20 is `48` (36% capacity). The 240A2 cascade capture also shows
41,709 at 82.5% capacity, about 165,501 BTU/h or 48.51 kW.
On a live NPE at 34% capacity, 68,174 BTU/h corresponds to 19.98 kW.
The old extra multiplier reported 199.81 kW for that sample.

## Checking another model

Commit `3777d37` describes a unit reporting one tenth of the expected input.
The captures above do not establish the wire scale for all models, including
NCB boilers. Compare several steady readings with the unit's rated gas input
and capacity percentage. If the legacy value is consistently ten times too
small, retain the previous copy filter (`return x * 10.0 / 3412.0;`) in
that installation. Do not apply the correction to both filters.
