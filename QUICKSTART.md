# Quick Start Guide

## 30-Second Setup

```bash
cd /home/mohammad/projects/Real-time-project-2
make
./traffic_controller config.txt
```

That's it! The system will start with:
- OpenGL window showing animated intersection
- Traffic lights changing through phases
- Log file being written to `traffic_log.txt`
- 11 processes managing the intersection

**Press Ctrl+C to stop**

---

## What You'll See

### Terminal Output
```
=== Config ===
min_green_sec        = 5
yellow_sec           = 3
...

=== IPC Resources Created ===
SharedMemory ID: X
Semaphore Set ID: Y
MessageQueues: ...

=== Forking child processes ===
Logger forked (PID ...)
Traffic light 0 forked (PID ...)
...
```

### OpenGL Window (if display available)
- Dark grey background (road surface)
- 8 colored circles (traffic lights):
  - 🔴 RED = stop
  - 🟡 YELLOW = prepare to stop
  - 🟢 GREEN = go
- Status bar at bottom showing:
  - Current phase (NS_STRAIGHT, NS_LEFT, etc.)
  - Timer (seconds in current phase)
  - Vehicle counts per direction
  - Emergency status

### Log File (traffic_log.txt)
```
[2026-05-18 19:42:17] [SYSTEM_START] System started
[2026-05-18 19:42:19] [LIGHT_CHANGE] Signal N_SR changed to GREEN
[2026-05-18 19:42:22] [VEHICLE] 3 vehicle(s) detected from SOUTH
[2026-05-18 19:42:27] [PHASE_CHANGE] Phase changed to NS_LEFT
...
```

---

## Configuration

Edit `config.txt` to change timing (no recompilation needed):

```
min_green_sec        = 5      # How long green stays (minimum)
yellow_sec           = 3      # Yellow warning duration
all_red_sec          = 2      # Safety gap between phases
ped_crossing_sec     = 15     # Pedestrian crossing time
max_wait_sec         = 60     # Max wait before priority
emergency_response_sec = 10   # Max time to respond to emergency
```

Then rerun:
```bash
./traffic_controller config.txt
```

---

## Useful Commands

### Watch logs in real-time
```bash
tail -f traffic_log.txt
```

### Count events
```bash
grep "LIGHT_CHANGE" traffic_log.txt | wc -l  # Signal changes
grep "PHASE_CHANGE" traffic_log.txt | wc -l  # Phase transitions
grep "VEHICLE" traffic_log.txt | wc -l       # Vehicle arrivals
grep "SAFETY_VIOLATION" traffic_log.txt | wc -l  # Should be 0!
```

### View phase rotations
```bash
grep "PHASE_CHANGE" traffic_log.txt
```

### Rebuild from scratch
```bash
make clean && make
```

### Check running processes
```bash
ps aux | grep traffic_controller
# Should show parent + 11 children
```

---

## Understanding the Lights

### 4 Main Phases (rotate in order)

**1. NS_STRAIGHT** - Northbound and Southbound straight traffic
- 🟢 N_SR (North straight/right)
- 🟢 S_SR (South straight/right)
- 🔴 All others

**2. NS_LEFT** - Northbound and Southbound left turns
- 🟢 N_LT (North left turn → heading West)
- 🟢 S_LT (South left turn → heading East)
- 🔴 All others

**3. EW_STRAIGHT** - Eastbound and Westbound straight traffic
- 🟢 E_SR (East straight/right)
- 🟢 W_SR (West straight/right)
- 🔴 All others

**4. EW_LEFT** - Eastbound and Westbound left turns
- 🟢 E_LT (East left turn → heading North)
- 🟢 W_LT (West left turn → heading South)
- 🔴 All others

**Then repeat...**

### Safety Features In Action

1. **Yellow before red**: Watch for YELLOW state before RED
2. **All-red gap**: All signals RED between phases
3. **Protected left turns**: N_LT and S_LT GREEN together (safe!)
4. **No conflicts**: No two opposing directions ever both GREEN

---

## Example Session

```bash
# Terminal 1: Run the system
$ ./traffic_controller config.txt
=== Config ===
...
=== Forking child processes ===
...

# Terminal 2: Monitor logs
$ tail -f traffic_log.txt
[19:42:17] [SYSTEM_START] System started
[19:42:19] [LIGHT_CHANGE] Signal N_SR changed to GREEN
[19:42:22] [LIGHT_CHANGE] Signal S_SR changed to GREEN
[19:42:22] [VEHICLE] 3 vehicle(s) detected from SOUTH
[19:42:27] [LIGHT_CHANGE] Signal N_SR changed to YELLOW
[19:42:30] [LIGHT_CHANGE] Signal N_SR changed to RED
[19:42:32] [PHASE_CHANGE] Phase changed to NS_LEFT
[19:42:32] [LIGHT_CHANGE] Signal N_LT changed to GREEN
[19:42:32] [LIGHT_CHANGE] Signal S_LT changed to GREEN

# Terminal 1: Stop after 1 minute
^C
Shutting down...
All processes terminated
```

---

## Troubleshooting

| Problem | Solution |
|---------|----------|
| "Cannot connect to display" | Graphics need X11. System still works headless; logs will be written. Try `DISPLAY=:0 ./traffic_controller config.txt` |
| "Permission denied (IPC)" | A previous run left IPC resources. Check with `ipcs` and clean up stale resources with `ipcrm -m ID` etc. |
| Lights don't change | Check `traffic_log.txt` for errors. Normal phases take 5+ seconds each. |
| High CPU | Normal; tight event loops. Each process sleeps 1 second between iterations. |
| No log file | Check write permissions in current directory. System must be able to create `traffic_log.txt`. |

---

## What's Happening Behind the Scenes

1. **Main process**: Creates IPC, forks 11 children
2. **Traffic lights (×8)**: Wait for commands, update state
3. **Controller**: Makes phase decisions, sends commands
4. **Detectors**: Simulate vehicles/pedestrians/emergency vehicles
5. **Logger**: Records all events to file
6. **Graphics**: Displays intersection visually

All communication via:
- **Shared memory**: Current state (signals, phase, counts)
- **Message queues**: Commands, status, events, logs
- **Semaphores**: Protection for shared writes

---

## Project Information

- **Course**: ENCS4330 Real-Time Applications & Embedded Systems
- **School**: Birzeit University
- **Due**: May 20, 2026
- **Technology**: C, SysV IPC, OpenGL/GLUT
- **Status**: Complete and tested ✅

---

## Files Included

```
traffic_controller     - Main executable (run this)
config.txt            - Configuration (edit to change timing)
traffic_log.txt       - Log output (created at runtime)
Makefile              - Build instructions
README.md             - Full documentation
QUICKSTART.md         - This file
IMPLEMENTATION_NOTES.md - Design details
PROJECT_COMPLETION.md   - Verification report
include/              - Headers (5 files)
src/                  - Source code (12 files)
```

---

## Next Steps

1. **Run it**: `./traffic_controller config.txt`
2. **Observe**: Watch the OpenGL window or monitor `traffic_log.txt`
3. **Experiment**: Edit `config.txt` and try different timings
4. **Verify**: Check logs for safety violations (should be zero)
5. **Submit**: Zip the entire directory for submission

---

**Need help?** See README.md for detailed documentation.
