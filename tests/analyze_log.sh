#!/usr/bin/env bash
# Analyze traffic_log.txt for safety, timing, and correctness properties.
LOG="${1:-traffic_log.txt}"

if [ ! -f "$LOG" ]; then echo "Log file $LOG not found"; exit 1; fi

echo "=== SUMMARY: $LOG ($(wc -l < "$LOG") lines) ==="
echo ""

echo "--- Event counts ---"
grep -oE '\[[A-Z_]+\]' "$LOG" | sort | uniq -c | sort -rn | head -20
echo ""

echo "--- TC-2.1: Safety violations (must be 0) ---"
SV=$(grep -c "SAFETY_VIOLATION" "$LOG")
echo "Count: $SV"
if [ "$SV" -gt 0 ]; then
    echo "FAIL - violations detected:"
    grep "SAFETY_VIOLATION" "$LOG" | head -5
fi
echo ""

echo "--- TC-2.2: Verify yellow precedes red (per-signal check) ---"
for sig in N_SR N_LT S_SR S_LT E_SR E_LT W_SR W_LT; do
    # Extract this signal's state changes in order
    states=$(grep "Signal $sig changed" "$LOG" | grep -oE 'to (RED|YELLOW|GREEN)' | awk '{print $2}')
    # Look for GREEN immediately followed by RED (no YELLOW between)
    prev=""
    bad=0
    while read -r s; do
        if [ "$prev" = "GREEN" ] && [ "$s" = "RED" ]; then
            bad=$((bad+1))
        fi
        prev="$s"
    done <<< "$states"
    if [ "$bad" -eq 0 ]; then
        echo "  $sig: PASS"
    else
        echo "  $sig: FAIL - $bad GREEN->RED transitions without YELLOW"
    fi
done
echo ""

echo "--- TC-3.2: Yellow duration accuracy ---"
# For each yellow->red transition, compute duration
python3 - <<'PY' "$LOG"
import re, sys
log = open(sys.argv[1]).read()
# extract timestamp + signal + state
pat = re.compile(r'\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)\.(\d{3})\].*Signal (\w+) changed to (\w+)')
events = []
for line in log.splitlines():
    m = pat.search(line)
    if not m: continue
    ts, ms, sig, state = m.groups()
    # convert to seconds since epoch (rough)
    import time
    t = time.mktime(time.strptime(ts, '%Y-%m-%d %H:%M:%S')) + int(ms)/1000.0
    events.append((t, sig, state))

# For each yellow event, find the next state change for same signal
yellow_times = {}
durations = []
for t, sig, state in events:
    if state == 'YELLOW':
        yellow_times[sig] = t
    elif sig in yellow_times and state in ('RED', 'GREEN'):
        dur = t - yellow_times[sig]
        durations.append(dur)
        del yellow_times[sig]

if not durations:
    print("  No complete yellow durations found")
else:
    print(f"  n={len(durations)}  mean={sum(durations)/len(durations):.3f}s  min={min(durations):.3f}s  max={max(durations):.3f}s")
PY
echo ""

echo "--- TC-2.3: All-red gap verification ---"
python3 - <<'PY' "$LOG"
import re, sys, time
log = open(sys.argv[1]).read()
# Track signal states over time; find periods where all 8 are RED between phases
pat = re.compile(r'\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)\.(\d{3})\].*Signal (\w+) changed to (\w+)')
events = []
for line in log.splitlines():
    m = pat.search(line)
    if not m: continue
    ts, ms, sig, state = m.groups()
    t = time.mktime(time.strptime(ts, '%Y-%m-%d %H:%M:%S')) + int(ms)/1000.0
    events.append((t, sig, state))

state = {s: 'RED' for s in ['N_SR','N_LT','S_SR','S_LT','E_SR','E_LT','W_SR','W_LT']}
all_red_start = None
gaps = []
for t, sig, st in events:
    if sig not in state: continue
    state[sig] = st
    is_all_red = all(v == 'RED' for v in state.values())
    if is_all_red and all_red_start is None:
        all_red_start = t
    elif not is_all_red and all_red_start is not None:
        gaps.append(t - all_red_start)
        all_red_start = None
print(f"  n={len(gaps)}  mean={sum(gaps)/len(gaps):.3f}s  min={min(gaps):.3f}s  max={max(gaps):.3f}s" if gaps else "  no gaps recorded")
short = [g for g in gaps if g < 0.5]
print(f"  Gaps shorter than 0.5s: {len(short)} (expected: 0 between conflicting phases)")
PY
echo ""

echo "--- TC-2.4 Pedestrian safety check ---"
PED_REQ=$(grep -c "PEDESTRIAN_REQ" "$LOG")
PED_PHASE=$(grep -c "Phase changed to PEDESTRIAN" "$LOG")
echo "  Pedestrian requests:  $PED_REQ"
echo "  Pedestrian phases:    $PED_PHASE"
echo ""

echo "--- Phase distribution ---"
grep "Phase changed to" "$LOG" | grep -oE "to [A-Z_]+" | sort | uniq -c
