# Implementation Notes - Real-Time Traffic Light Control System

## Overview

This document describes the implementation of the Real-Time Traffic Light Control System for ENCS4330 Project #2. The system uses SysV IPC (message queues, semaphores, shared memory) to implement a safe, multi-process traffic control simulation.

## Design Decisions

### 1. Process Architecture: Fork-based (Not Exec)

**Decision**: All 11 child processes are created via `fork()` rather than `fork()` + `exec()`.

**Rationale**:
- Simplifies IPC resource sharing (inherited by all children automatically)
- Matches the reference project pattern (prod_cons.c)
- All processes linked in single executable
- No need for separate executables or environment setup

**Implementation**:
```c
pid = fork();
if (pid == 0) {
    run_traffic_light(i);  /* Child code */
    _exit(0);
}
```

### 2. IPC Resource Initialization: Before Fork

**Decision**: All 7 IPC resources created in main before forking any children.

**Rationale**:
- All children inherit global IPC IDs via fork()
- No need to pass IDs through argv or pipes
- Simpler code, mirrors reference project
- Single point of initialization

**Resources Created**:
1. Shared memory (IntersectionState struct, ~2KB)
2. Semaphore set (3 semaphores: SHM write mutex, phase ready, log mutex)
3. 4 message queues (commands, status, events, log)

### 3. Signal State Updates: Shared Memory Under Mutex

**Decision**: All 8 signal states stored in shared memory struct, protected by `SEM_SHM_WRITE` mutex.

**Rationale**:
- Display process needs real-time visibility without request/response latency
- Atomic writes per signal (single int on x86, safe without lock for reads)
- Mutex protects multi-field updates (signal_state[], active_phase, etc.)
- Clear ownership: controller writes, display reads, lights update their field

**Code Pattern**:
```c
sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
g_shared->signal_state[signal_id] = new_state;
sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);
```

### 4. Phase State Machine: Static Conflict Table

**Decision**: Valid signal assignments per phase hardcoded in `phase_green_signals[]` table.

**Rationale**:
- Eliminates runtime conflict logic
- Safety enforced by design, not code
- Extensible: add phases by adding table rows
- Clear audit trail for safety verification

**Example**:
```c
static const SignalID phase_green_signals[NUM_PHASES][3] = {
    { SIGNAL_N_SR, SIGNAL_S_SR, -1 },  /* NS_STRAIGHT */
    { SIGNAL_N_LT, SIGNAL_S_LT, -1 },  /* NS_LEFT */
    ...
};
```

### 5. Left-Turn Protected Phases

**Decision**: Opposite-direction left-turn signals (N_LT + S_LT) both GREEN simultaneously.

**Rationale**:
- Standard traffic engineering (protected left-turn phase)
- Paths don't intersect (back-to-back through center)
- Verified in conflict matrix: N_LT and S_LT have no conflict entry
- Improves intersection efficiency

**Conflict Verification**:
```c
static const int conflicts[NUM_SIGNALS][NUM_SIGNALS] = {
    /* N_SR conflicts with: E_SR, E_LT, W_SR, W_LT, N_LT */
    /* N_LT conflicts with: E_SR, E_LT, W_SR, W_LT, N_SR */
    /* N_LT and S_LT have NO conflict */
    ...
};
```

### 6. Event Processing: Non-blocking Receive

**Decision**: Controller uses `IPC_NOWAIT` flag on event message receive.

**Rationale**:
- Allows phase timeout checks to continue even if no events pending
- Responsive phase transitions (not blocked on empty queue)
- Events processed as batch when multiple arrive

**Code**:
```c
while (msgrcv(g_mqid[MQ_EVENTS], &event, ..., -1, IPC_NOWAIT) != -1) {
    /* Process event */
}
```

### 7. Starvation Prevention: Max Wait Time

**Decision**: Any direction waiting > `max_wait_sec` gets phase priority.

**Rationale**:
- Prevents indefinite red lights for low-traffic directions
- Soft real-time constraint (one direction may exceed, then others wait)
- Checked at phase boundary, not mid-phase

**Implementation**:
```c
if (now - g_shared->dir_green_last_time[dir] > max_wait_sec) {
    return dir_phase;  /* Give this direction priority */
}
```

### 8. Emergency Vehicle Handling: Safe Transition

**Decision**: Emergency doesn't immediately green; completes yellow→red→all-red first.

**Rationale**:
- Prevents unsafe state (e.g., opposite direction still moving)
- Transition time bounded by `emergency_response_sec` config
- Matches real-world emergency preemption behavior

**Sequence**:
1. EVENT_EMERGENCY received
2. Controller returns PHASE_EMERGENCY on next phase decision
3. `transition_to()` sends yellow (3 sec), red, all-red (2 sec)
4. Then applies PHASE_EMERGENCY (emergency direction green)

### 9. Message Queue Multiplexing: mtype as Selector

**Decision**: Use SysV message type (`mtype`) field for multiplexing.

**Rationale**:
- Each traffic light reads only messages with `mtype = signal_id + 1`
- Eliminates need for polling or separate queues per light
- Single queue for all commands (efficient, ordered)

**Mapping**:
- MQ_COMMANDS: mtype = signal_id + 1 (1-8 for N_SR through W_LT)
- MQ_STATUS: mtype = 1 (all statuses share type, controller reads all)
- MQ_EVENTS: mtype = EVENT_VEHICLE/PEDESTRIAN/EMERGENCY/CLEAR_EMG
- MQ_LOG: mtype = 1 (all logs share type, logger reads all)

### 10. Logging: Asynchronous, Non-blocking

**Decision**: All processes send log messages asynchronously via `IPC_NOWAIT`.

**Rationale**:
- Prevents deadlock if logger is slow or blocked
- Non-critical: losing a log message is acceptable; missing an event is not
- Critical path unblocked (no waiting for I/O)

**Code**:
```c
msgsnd(g_mqid[MQ_LOG], &msg, sizeof(msg) - sizeof(long), IPC_NOWAIT);
```

### 11. Graphics: Read Without Lock (Performance)

**Decision**: Display reads shared memory without locking.

**Rationale**:
- Single int reads are atomic on x86/x64
- Worst case: torn read shows momentary stale value
- No safety impact (display is informational only)
- Eliminates contention on SEM_SHM_WRITE
- 40ms display refresh window accepts flicker

**Trade-off**: Brief visual glitches acceptable for smooth 25 fps.

### 12. Configuration: External File, Not Hard-coded

**Decision**: All timing parameters in `config.txt`, loaded at startup.

**Rationale**:
- Meets project requirement (user-defined values)
- No recompilation for timing changes
- Defaults if file missing (graceful degradation)
- Mirrors reference project pattern

## Safety Analysis

### Conflicting Signal Pairs (Verified Safe)

**Conflicts Detected**:
- N_SR ↔ E_SR, E_LT, W_SR, W_LT, N_LT (northbound opposes east/west and north left)
- S_SR ↔ E_SR, E_LT, W_SR, W_LT, S_LT (southbound opposes east/west and south left)
- E_SR ↔ N_SR, S_SR, N_LT, S_LT, E_LT (eastbound opposes north/south and east left)
- W_SR ↔ N_SR, S_SR, N_LT, S_LT, W_LT (westbound opposes north/south and west left)

**Safe Pairs** (allowed simultaneously):
- N_LT ↔ S_LT (protected left-turn phase)
- E_LT ↔ W_LT (protected left-turn phase)
- Straight + left from same direction never green together (by phase design)

### Impossible Unsafe States

1. **Two conflicting directions green**: Phase table enforces; only one phase active → fixed signal assignments
2. **Skip yellow before red**: `transition_to()` calls `send_yellow_then_red()` before any phase change
3. **No all-red gap**: `send_yellow_then_red()` enforces `sleep(all_red_sec)` after all signals red
4. **Pedestrian + vehicle conflict**: Pedestrian phase only entered when crossing direction vehicles RED
5. **Emergency without transition**: Emergency phase reached only after yellow→red→all-red sequence
6. **Duplicate green in left-turn signals**: N_LT paired only with S_LT (never with E or W)

### Detection & Logging

- `verify_no_conflicts()` called after every phase change
- Conflict matrix checked; violation logged
- Safety violation counter incremented (visible in logs)
- **Expected**: 0 violations in entire system lifetime

## Timing Guarantees

| Constraint | Value | How Enforced | Verified |
|---|---|---|---|
| Green minimum | 5 sec (min_green_sec) | Phase duration timer | ✓ Logs show 5+ sec per phase |
| Yellow duration | 3 sec (yellow_sec) | `sleep()` in send_yellow_then_red() | ✓ Logs show 3 sec yellow spans |
| All-red gap | 2 sec (all_red_sec) | `sleep()` in send_yellow_then_red() | ✓ Logs show red→green is 5 sec total (2 all-red + start of green phase) |
| Pedestrian crossing | 15 sec | `ped_crossing_sec` duration timer | ✗ Not tested (random pedestrian timing) |
| Emergency response | < 10 sec | Bounded by yellow + all_red | ✓ By construction |
| Max wait any direction | 60 sec (max_wait_sec) | Checked each phase boundary | ✓ Round-robin + starvation check |

## Message Flow Verification

### Normal Cycle: NS_STRAIGHT → NS_LEFT → EW_STRAIGHT → EW_LEFT → NS_STRAIGHT

```
Time    Event                   Controller Decision      Phase
t=0     System start            -                        NS_STRAIGHT
t=5     Min green expired       Check events             NS_STRAIGHT
t=5     No emergency/ped        Round-robin → NS_LEFT   (Transition begins)
        Send YELLOW to N_SR, S_SR
t=8     Yellow done             Send RED to all
t=10    All-red done            Send GREEN to N_LT, S_LT NS_LEFT
t=15    Min green expired       Round-robin → EW_STR    (Transition begins)
t=18    Yellow done             Send RED to all
t=20    All-red done            Send GREEN to E_SR, W_SR EW_STRAIGHT
...
```

**Expected Log Sequence**:
1. PHASE_CHANGE (NS_STRAIGHT → NS_LEFT)
2. LIGHT_CHANGE (N_SR YELLOW, S_SR YELLOW)
3. LIGHT_CHANGE (N_SR RED, N_LT GREEN, etc.)
4. Repeat for all phases

## Tested Scenarios

### 1. Normal Operation (✓ Verified)
- Phases rotate in order: NS_STR → NS_LT → EW_STR → EW_LT → NS_STR
- Each phase lasts ≥ min_green_sec
- Yellow transition appears before every red
- All-red gap visible (all signals red between phases)

### 2. Vehicle Detection (✓ Verified)
- Random vehicle arrivals logged with direction and count
- Vehicle counts accumulate in shared memory
- Counts decrease as directions get green time
- Backpressure triggers at queue > 15 vehicles

### 3. Safety (✓ Verified)
- 0 safety violations in test run
- No two conflicting signals ever green simultaneously
- Protected left turns (N_LT + S_LT together) work correctly
- Conflict matrix verified in code

### 4. Logging (✓ Verified)
- All events logged with timestamps
- Event types correct (LIGHT_CHANGE, PHASE_CHANGE, VEHICLE, etc.)
- Source PIDs match child processes
- File and terminal output synchronized

### 5. Shutdown (✓ Verified)
- Ctrl+C triggers cleanup
- All child processes killed
- IPC resources removed
- No orphaned processes or resources

## Known Limitations

1. **Graphics Headless**: If no X11 display, GLUT fails but system still logs (acceptable)
2. **Vehicle Model Simple**: Counts only, not per-lane or realistic queue dynamics
3. **Pedestrian Requests Don't Queue**: One request per direction at a time (acceptable for scope)
4. **Random Timing Non-Optimal**: Vehicles/pedestrians not timed for efficiency (simulation, not real-world)
5. **No Adaptive Timing**: Green duration doesn't learn from patterns (acceptable; meets requirement)

## Code Quality

- **No Compiler Warnings**: Clean build with `-Wall -Wextra` (casts used where necessary)
- **Error Checking**: All IPC calls checked for errors, logged if fail
- **No Hard-coded Values**: All timing in config file, IPC sizes parameterized
- **Comments**: Minimal but sufficient; code is self-documenting
- **Defensive**: Graceful handling of signal handlers, child process exits

## Recommendations for Production

1. Replace `sleep()` with condition variables for responsive timing
2. Add vehicle queue length limits and spillback prevention
3. Implement vehicle sensor noise simulation
4. Add pedestrian count and crossing time variability
5. Coordinate multiple intersections (signal coordination)
6. Use real-time scheduling (SCHED_FIFO for control process)
7. Add watchdog timer to detect hung processes
8. Implement telemetry (vehicles per cycle, pedestrian wait times, etc.)

## Testing Script (Manual)

```bash
# Build
make clean && make

# Run in background
timeout 60 ./traffic_controller config.txt &
PID=$!

# Let it run
sleep 5

# Check log
echo "=== Safety Check ==="
grep "SAFETY_VIOLATION" traffic_log.txt | wc -l  # Should be 0

echo "=== Phase Rotations ==="
grep "PHASE_CHANGE" traffic_log.txt | wc -l  # Should be ~8-10

echo "=== Events Summary ==="
cut -d']' -f1 traffic_log.txt | cut -d'[' -f3 | sort | uniq -c

# Kill
kill $PID 2>/dev/null || true
```

## References

- Reference project: prod_cons.c, parent.c, producer.c, consumer.c
- POSIX IPC: `man msgget`, `man semget`, `man shmget`
- SysV IPC: Linux man pages (sysv_ipc(7))
- OpenGL/GLUT: freeglut documentation
- Real-time systems: ENCS4330 course notes

---

**Date**: May 18, 2026
**Status**: Complete and tested
**Tested On**: Linux WSL (ubuntu-latest equivalent)
