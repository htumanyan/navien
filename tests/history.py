"""Generate test-only C++ data from the offline trace corpus."""
import json
from collections import Counter
from pathlib import Path

data = json.loads(Path(__file__).with_name("navien_trace_corpus.json").read_text())
fixtures = data["fixtures"]
index = {f["id"]: i for i, f in enumerate(fixtures)}
events = {o["id"]: index[o["fixture_id"]] for o in data["occurrences"]}
assert len(index) == len(fixtures) == 144
assert len(events) == len(data["occurrences"]) == 530
assert len(data["sessions"]) == 43 and len(data["behavior_evidence"]) == 40
assert all(o["source_id"] in data["sources"] for o in data["occurrences"])
counts = Counter(events.values())

print("static const Spec specs[] = {")
for i, f in enumerate(fixtures):
    raw = bytes.fromhex(f["raw_hex"])
    assert len(raw) == f["byte_count"] <= 90 and counts[i] == f["occurrence_count"]
    shape = f["shape"]
    kind = f["kind"] if shape == "complete" else shape
    checks = {}
    values = []
    if shape == "complete":
        assert len(raw) == raw[5] + 7 and raw[-1] == f["checksum"]["recorded_byte"]
        checks = f["checksum"]["calculated_by_seed"]
    if shape == "missing_checksum":
        assert len(raw) == raw[5] + 6
        checks = f["checksum"]["calculated_if_completed"]
    if kind == "water_status":
        w = f["expected_decode"]["water_payload"]
        values = [w[k] for k in (
            "set_temp_c_wire_field", "outlet_temp_c_wire_field", "inlet_temp_c_wire_field",
            "flow_lpm", "capacity_percent", "power_on", "scheduled_allowed", "hotbutton_running_flag")]
    if kind == "gas_status":
        g = f["expected_decode"]["gas_payload"]
        values = [g[k] for k in (
            "dhw_set_temp_c_wire_field", "outlet_temp_c_wire_field", "inlet_temp_c_wire_field",
            "sh_set_temp_c_wire_field", "heat_capacity_percent", "device_type_raw",
            "current_gas_raw_u16le", "hotbutton_enabled_flag")]
    octets = ", ".join(map(str, raw))
    fields = ", ".join(str(float(v)) + "f" for v in values)
    print(f'  {{"{f["id"]}", Kind::{kind}, {len(raw)}, {{{octets}}}, '
          f'{checks.get("4B", -1)}, {checks.get("62", -1)}, {{{fields}}}}},')
print("};")
print("static const int streams[] = {")
for session in data["sessions"]:
    ids = [events[key] for key in session["events"]]
    if session.get("duplicate_waveform_of"):
        continue
    if session["sequence_type"] in ("full_capture_timed_uart_groups", "contiguous_source_bytes"):
        print("  " + ", ".join(map(str, ids)) + ", -1,")
print("};")
