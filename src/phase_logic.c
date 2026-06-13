#include "phase_logic.h"
#include "ipc_util.h"

/* ============================================================================
 *  Per-phase GREEN signal table.  Any signal NOT listed is RED.
 *  Aligned with reference document Section 7 + Section 6 NOTE
 *  (left turns split per-direction because all left-vs-left conflict).
 * ============================================================================ */
static const SignalID phase_green_signals[NUM_PHASES][3] = {
    /* PHASE_NS_STRAIGHT */ { SIGNAL_N_SR, SIGNAL_S_SR, -1 },
    /* PHASE_N_LEFT      */ { SIGNAL_N_LT, -1, -1 },
    /* PHASE_S_LEFT      */ { SIGNAL_S_LT, -1, -1 },
    /* PHASE_EW_STRAIGHT */ { SIGNAL_E_SR, SIGNAL_W_SR, -1 },
    /* PHASE_E_LEFT      */ { SIGNAL_E_LT, -1, -1 },
    /* PHASE_W_LEFT      */ { SIGNAL_W_LT, -1, -1 },
    /* PHASE_PEDESTRIAN  */ { -1, -1, -1 },   /* all vehicle RED */
    /* PHASE_EMERGENCY   */ { -1, -1, -1 },   /* set dynamically */
    /* PHASE_ALL_RED     */ { -1, -1, -1 }
};

int is_signal_green_in_phase(SignalID sig, Phase p) {
    if (p == PHASE_EMERGENCY) {
        if (g_shared->emergency_active) {
            switch (g_shared->emergency_dir) {
                case DIR_NORTH: return sig == SIGNAL_N_SR;
                case DIR_SOUTH: return sig == SIGNAL_S_SR;
                case DIR_EAST:  return sig == SIGNAL_E_SR;
                case DIR_WEST:  return sig == SIGNAL_W_SR;
                default: return 0;
            }
        }
        return 0;
    }
    for (int i = 0; i < 3; i++) {
        if ((int)phase_green_signals[p][i] == (int)sig) return 1;
        if ((int)phase_green_signals[p][i] == -1) break;
    }
    return 0;
}

void apply_phase(Phase p) {
    LightState states[NUM_SIGNALS];

    /* write the new state under the mutex */
    sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);

    for (int i = 0; i < NUM_SIGNALS; i++) {
        states[i] = is_signal_green_in_phase(i, p) ? GREEN : RED;
        g_shared->signal_state[i] = states[i];
    }

    /* Pedestrian signal handling per reference Section 14:
     * Activate WALK on every crosswalk that is SAFE during this phase
     * (consulting the static safety table).  Pedestrians can therefore
     * cross during left-turn phases on crosswalks not used by the turning car.
     *
     * Clear ped_request[] for any direction whose crosswalk just became WALK
     * (the implicit request is now being served).  */
    for (int d = 0; d < NUM_DIRS; d++) {
        if (ped_safe_during_phase(p, (Direction)d)) {
            g_shared->ped_signal[d] = WALK;
            g_shared->ped_request[d] = 0;
        } else {
            g_shared->ped_signal[d] = DONT_WALK;
        }
    }

    g_shared->active_phase = p;
    g_shared->phase_start_time = time(NULL);
    g_shared->phase_elapsed_sec = 0;
    g_shared->last_state_change_time = time(NULL);

    sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);

    /* send commands after releasing the mutex - msgsnd can block, and a
     * traffic light needs the mutex to drain it (avoids deadlock) */
    for (int i = 0; i < NUM_SIGNALS; i++) {
        CommandMsg cmd;
        cmd.mtype = i + 1;
        cmd.signal_id = i;
        cmd.new_state = states[i];
        cmd.duration_ms = 0;
        cmd.seq_num = 0;

        if (msgsnd(g_mqid[MQ_COMMANDS], &cmd, sizeof(cmd) - sizeof(long), 0) == -1) {
            perror("msgsnd(MQ_COMMANDS)");
            LogMsg log_msg;
            log_msg.mtype = 1;
            log_msg.event_type = LOG_IPC_FAILURE;
            set_log_timestamp(&log_msg);
            log_msg.source_pid = getpid();
            snprintf(log_msg.message, sizeof(log_msg.message),
                "Failed to send command to signal %s", signal_to_string(i));
            msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);
        }
    }
}

void send_yellow_then_red(void) {
    time_t start;
    int yellow_duration = g_shared->yellow_sec;
    int all_red_duration = g_shared->all_red_sec;
    int ped_clearance = g_shared->ped_clearance_sec;
    int was_green[NUM_SIGNALS];
    int had_green = 0;

    /* yellow. ped_signal goes DONT_WALK now so no new pedestrians start;
     * the ones already crossing finish during yellow + all-red + clearance */
    sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
    for (int d = 0; d < NUM_DIRS; d++) {
        g_shared->ped_signal[d] = DONT_WALK;
    }
    for (int i = 0; i < NUM_SIGNALS; i++) {
        was_green[i] = (g_shared->signal_state[i] == GREEN);
        if (was_green[i]) {
            had_green = 1;
            g_shared->signal_state[i] = YELLOW;
        }
    }
    g_shared->active_phase = PHASE_ALL_RED;
    sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);

    /* send outside the mutex (see apply_phase) */
    for (int i = 0; i < NUM_SIGNALS; i++) {
        if (!was_green[i]) continue;
        CommandMsg cmd;
        cmd.mtype = i + 1;
        cmd.signal_id = i;
        cmd.new_state = YELLOW;
        cmd.duration_ms = 0;
        cmd.seq_num = 0;
        if (msgsnd(g_mqid[MQ_COMMANDS], &cmd, sizeof(cmd) - sizeof(long), 0) == -1) {
            perror("msgsnd(YELLOW)");
        }
    }

    /* Only wait if we actually had any green signal to yellow */
    start = time(NULL);
    if (had_green) {
        while (time(NULL) - start < yellow_duration) {
            usleep(100000);
        }
    }

    /* all-red */
    sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
    for (int i = 0; i < NUM_SIGNALS; i++) {
        g_shared->signal_state[i] = RED;
    }
    sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);

    for (int i = 0; i < NUM_SIGNALS; i++) {
        CommandMsg cmd;
        cmd.mtype = i + 1;
        cmd.signal_id = i;
        cmd.new_state = RED;
        cmd.duration_ms = 0;
        cmd.seq_num = 0;
        if (msgsnd(g_mqid[MQ_COMMANDS], &cmd, sizeof(cmd) - sizeof(long), 0) == -1) {
            perror("msgsnd(RED)");
        }
    }

    /* All-red gap */
    start = time(NULL);
    while (time(NULL) - start < all_red_duration) {
        usleep(100000);
    }

    /* EXTRA: Pedestrian clearance buffer 
     * Wait until pedestrians clear OR timeout at ped_clearance_sec */
    start = time(NULL);
    int waited = 0;
    while (waited < ped_clearance) {
        /* Check if graphics process reports pedestrians still active */
        if (!g_shared->ped_clearance_active) {
            /* No pedestrians in crosswalk, can proceed early */
            break;
        }
        sleep(1);
        waited++;
    }

    LogMsg log_msg;
    log_msg.mtype = 1;
    log_msg.event_type = LOG_PHASE_CHANGE;
    set_log_timestamp(&log_msg);
    log_msg.source_pid = getpid();
    snprintf(log_msg.message, sizeof(log_msg.message),
        "Yellow+AllRed+Clearance completed (%ds+%ds+%ds)",
        yellow_duration, all_red_duration, waited);
    msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);
}

void transition_to(Phase next) {
    send_yellow_then_red();
    apply_phase(next);
    if (next == PHASE_PEDESTRIAN) {
        sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
        g_shared->ped_crossing_active = 1;
        sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);
    } else {
        sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
        g_shared->ped_crossing_active = 0;
        sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);
    }

    LogMsg log_msg;
    log_msg.mtype = 1;
    log_msg.event_type = LOG_PHASE_CHANGE;
    set_log_timestamp(&log_msg);
    log_msg.source_pid = getpid();
    snprintf(log_msg.message, sizeof(log_msg.message),
        "Phase changed to %s", phase_to_string(next));
    msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);
}

void verify_no_conflicts(void) {
    sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);

    /* Use the centralized is_safe_state() helper from common.c */
    if (!is_safe_state(g_shared)) {
        /* Report specific offending pair */
        for (int i = 0; i < NUM_SIGNALS; i++) {
            if (g_shared->signal_state[i] != GREEN) continue;
            for (int j = i + 1; j < NUM_SIGNALS; j++) {
                if (g_shared->signal_state[j] != GREEN) continue;
                if (signals_conflict(i, j)) {
                    g_shared->safety_violation_count++;
                    LogMsg log_msg;
                    log_msg.mtype = 1;
                    log_msg.event_type = LOG_SAFETY_VIOLATION;
                    set_log_timestamp(&log_msg);
                    log_msg.source_pid = getpid();
                    snprintf(log_msg.message, sizeof(log_msg.message),
                        "SAFETY VIOLATION: %s and %s both green!",
                        signal_to_string(i), signal_to_string(j));
                    msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);
                }
            }
        }
        /* Check pedestrian conflicts too */
        for (int d = 0; d < NUM_DIRS; d++) {
            if (g_shared->ped_signal[d] != WALK) continue;
            for (int s = 0; s < NUM_SIGNALS; s++) {
                if (g_shared->signal_state[s] == RED) continue;
                if (ped_conflicts_with_signal((Direction)d, (SignalID)s)) {
                    g_shared->safety_violation_count++;
                    LogMsg log_msg;
                    log_msg.mtype = 1;
                    log_msg.event_type = LOG_SAFETY_VIOLATION;
                    set_log_timestamp(&log_msg);
                    log_msg.source_pid = getpid();
                    snprintf(log_msg.message, sizeof(log_msg.message),
                        "SAFETY VIOLATION: PED_%s WALK while %s not RED",
                        direction_to_string((Direction)d), signal_to_string(s));
                    msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);
                }
            }
        }
    }

    sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);
}

Phase choose_next_phase(void) {
    time_t now = time(NULL);

    /* Emergency priority */
    if (g_shared->emergency_active) {
        return PHASE_EMERGENCY;
    }

    /* Starvation prevention */
    for (int dir = 0; dir < NUM_DIRS; dir++) {
        if (now - g_shared->dir_green_last_time[dir] > g_shared->max_wait_sec) {
            Phase dir_phase = (dir == DIR_NORTH || dir == DIR_SOUTH) ?
                PHASE_NS_STRAIGHT : PHASE_EW_STRAIGHT;
            g_shared->timing_violation_count++;
            LogMsg log_msg;
            log_msg.mtype = 1;
            log_msg.event_type = LOG_TIMING_VIOLATION;
            set_log_timestamp(&log_msg);
            log_msg.source_pid = getpid();
            snprintf(log_msg.message, sizeof(log_msg.message),
                "TIMING: %s exceeded max_wait", direction_to_string(dir));
            msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);
            return dir_phase;
        }
    }

    /* Default round-robin: 6 vehicle phases, then ONE pedestrian phase, repeat.
     *   NS_STR -> N_LEFT -> S_LEFT -> EW_STR -> E_LEFT -> W_LEFT -> PEDESTRIAN
     *
     * The PEDESTRIAN phase (all vehicle signals RED, all 4 crosswalks WALK)
     * appears exactly once per full vehicle cycle, so pedestrians always have
     * a guaranteed safe long crossing once every ~60-90 seconds, instead of
     * popping up irregularly based on request timing.
     *
     * A left-turn phase is skipped only when nothing waits for it, in
     * either the detector count or the graphics sim. */
    static const Phase order[] = {
        PHASE_NS_STRAIGHT, PHASE_N_LEFT, PHASE_S_LEFT,
        PHASE_EW_STRAIGHT, PHASE_E_LEFT, PHASE_W_LEFT,
        PHASE_PEDESTRIAN
    };
    static const int order_len = sizeof(order) / sizeof(order[0]);
    /* start at NS_STRAIGHT's index: control already applied it at startup,
     * so the first call here advances to N_LEFT (no NS phase twice in a row) */
    static int idx = 0;

    for (int tries = 0; tries < order_len; tries++) {
        idx = (idx + 1) % order_len;
        Phase candidate = order[idx];

        if (candidate == PHASE_N_LEFT &&
            g_shared->vehicle_count[DIR_NORTH] == 0 &&
            g_shared->sim_lt_waiting[DIR_NORTH] == 0) continue;
        if (candidate == PHASE_S_LEFT &&
            g_shared->vehicle_count[DIR_SOUTH] == 0 &&
            g_shared->sim_lt_waiting[DIR_SOUTH] == 0) continue;
        if (candidate == PHASE_E_LEFT &&
            g_shared->vehicle_count[DIR_EAST] == 0 &&
            g_shared->sim_lt_waiting[DIR_EAST] == 0) continue;
        if (candidate == PHASE_W_LEFT &&
            g_shared->vehicle_count[DIR_WEST] == 0 &&
            g_shared->sim_lt_waiting[DIR_WEST] == 0) continue;

        return candidate;
    }

    return PHASE_NS_STRAIGHT;
}