#include "common.h"
#include "ipc_util.h"
#include "phase_logic.h"

extern int g_sem_id;
extern int g_shm_id;
extern int g_mqid[NUM_MQ];
extern IntersectionState *g_shared;

static void on_terminate(int sig) {
    (void)sig;
    if (g_shared) {
        shmdt(g_shared);
    }
    _exit(0);
}

void run_intersection_control(void) {
    signal(SIGTERM, on_terminate);

    /* Attach to shared memory */
    g_shared = (IntersectionState *)shmat(g_shm_id, 0, 0);
    if (g_shared == (IntersectionState *)-1) {
        perror("shmat");
        _exit(1);
    }

    printf("[Control] Started (PID %d)\n", getpid());

    /* Initialize with first phase */
    apply_phase(PHASE_NS_STRAIGHT);

    EventMsg event;

    /* 0 = the startup NS phase (uses first_ns_green_sec); bumped each transition */
    long phase_index = 0;

    while (g_shared->system_running) {
        /* Non-blocking receive of events.  msgtyp=0 means "any message,
         * FIFO order" which lets us receive vehicle/pedestrian/emergency
         * messages regardless of mtype. */
        while (msgrcv(g_mqid[MQ_EVENTS], &event, sizeof(event) - sizeof(long),
                      0, IPC_NOWAIT) != -1) {
            if (event.mtype == EVENT_VEHICLE) {
                sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
                g_shared->vehicle_count[event.direction] += event.count;
                sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);
            } else if (event.mtype == EVENT_PEDESTRIAN) {
                sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
                g_shared->ped_request[event.direction] = 1;
                sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);
            } else if (event.mtype == EVENT_EMERGENCY) {
                /* direction = travel direction; derive the entry/exit arms */
                sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
                g_shared->emergency_active = 1;
                g_shared->emergency_dir = event.direction;
                g_shared->emergency_from = opposite_direction(event.direction);
                g_shared->emergency_to = event.direction;
                g_shared->emergency_start_time = time(NULL);
                sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);

                LogMsg log_msg;
                log_msg.mtype = 1;
                log_msg.event_type = LOG_EMERGENCY_START;
                set_log_timestamp(&log_msg);
                log_msg.source_pid = getpid();
                snprintf(log_msg.message, sizeof(log_msg.message),
                    "Emergency vehicle entering from %s, heading to %s",
                    direction_to_string(g_shared->emergency_from),
                    direction_to_string(g_shared->emergency_to));
                msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);
            } else if (event.mtype == EVENT_CLEAR_EMG) {
                sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
                g_shared->emergency_active = 0;
                sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);

                LogMsg log_msg;
                log_msg.mtype = 1;
                log_msg.event_type = LOG_EMERGENCY_END;
                set_log_timestamp(&log_msg);
                log_msg.source_pid = getpid();
                snprintf(log_msg.message, sizeof(log_msg.message),
                    "Emergency vehicle cleared");
                msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);
            }
        }

        /* Check if pedestrian crossing should end */
        if (g_shared->ped_crossing_active) {
            time_t ped_elapsed = time(NULL) - g_shared->phase_start_time;
            if (ped_elapsed >= g_shared->ped_crossing_sec) {
                sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
                g_shared->ped_crossing_active = 0;
                sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);
            }
        }

        /* emergency: interrupt the schedule now. transition_to() still
         * runs green -> yellow -> all-red before the emergency green. */
        if (g_shared->emergency_active &&
            g_shared->active_phase != PHASE_EMERGENCY) {
            transition_to(PHASE_EMERGENCY);
            verify_no_conflicts();
            phase_index++;
            sleep(1);
            continue;
        }

        /* emergency over: go back to the normal rotation */
        if (!g_shared->emergency_active &&
            g_shared->active_phase == PHASE_EMERGENCY) {
            sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
            g_shared->dir_green_last_time[g_shared->emergency_dir] = time(NULL);
            sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);
            Phase next = choose_next_phase();
            transition_to(next);
            verify_no_conflicts();
            phase_index++;
            sleep(1);
            continue;
        }

        /* first phase is fixed length; later ones get a small extension
         * based on how many vehicles are waiting */
        int phase_dur;
        if (phase_index == 0) {
            phase_dur = g_shared->first_ns_green_sec;
        } else {
            phase_dur = g_shared->min_green_sec;
            int max_vehicles = 0;
            for (int i = 0; i < NUM_DIRS; i++) {
                if (g_shared->vehicle_count[i] > max_vehicles) {
                    max_vehicles = g_shared->vehicle_count[i];
                }
            }
            /* +1s per 5 vehicles, capped at min_green */
            int extension = (max_vehicles > 5) ? (max_vehicles / 5) : 0;
            phase_dur += (extension < g_shared->min_green_sec)
                         ? extension : g_shared->min_green_sec;
        }

        /* Check if current phase duration exceeded */
        time_t phase_elapsed = time(NULL) - g_shared->phase_start_time;
        if (phase_elapsed >= phase_dur) {
            /* still in emergency: keep the lights, just reset the timer */
            if (g_shared->emergency_active &&
                g_shared->active_phase == PHASE_EMERGENCY) {
                sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
                g_shared->phase_start_time = time(NULL);
                sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);
                sleep(1);
                continue;
            }

            /* Update last green time for active direction(s) */
            sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);

                        switch (g_shared->active_phase) {
                case PHASE_NS_STRAIGHT:
                    g_shared->dir_green_last_time[DIR_NORTH] = time(NULL);
                    g_shared->dir_green_last_time[DIR_SOUTH] = time(NULL);
                    if (g_shared->vehicle_count[DIR_NORTH] > 0)
                        g_shared->vehicle_count[DIR_NORTH]--;
                    if (g_shared->vehicle_count[DIR_SOUTH] > 0)
                        g_shared->vehicle_count[DIR_SOUTH]--;
                    break;
                case PHASE_N_LEFT:
                    g_shared->dir_green_last_time[DIR_NORTH] = time(NULL);
                    if (g_shared->vehicle_count[DIR_NORTH] > 0)
                        g_shared->vehicle_count[DIR_NORTH]--;
                    break;
                case PHASE_S_LEFT:
                    g_shared->dir_green_last_time[DIR_SOUTH] = time(NULL);
                    if (g_shared->vehicle_count[DIR_SOUTH] > 0)
                        g_shared->vehicle_count[DIR_SOUTH]--;
                    break;
                case PHASE_EW_STRAIGHT:
                    g_shared->dir_green_last_time[DIR_EAST] = time(NULL);
                    g_shared->dir_green_last_time[DIR_WEST] = time(NULL);
                    if (g_shared->vehicle_count[DIR_EAST] > 0)
                        g_shared->vehicle_count[DIR_EAST]--;
                    if (g_shared->vehicle_count[DIR_WEST] > 0)
                        g_shared->vehicle_count[DIR_WEST]--;
                    break;
                case PHASE_E_LEFT:
                    g_shared->dir_green_last_time[DIR_EAST] = time(NULL);
                    if (g_shared->vehicle_count[DIR_EAST] > 0)
                        g_shared->vehicle_count[DIR_EAST]--;
                    break;
                case PHASE_W_LEFT:
                    g_shared->dir_green_last_time[DIR_WEST] = time(NULL);
                    if (g_shared->vehicle_count[DIR_WEST] > 0)
                        g_shared->vehicle_count[DIR_WEST]--;
                    break;
                case PHASE_EMERGENCY:
                    g_shared->dir_green_last_time[g_shared->emergency_dir] = time(NULL);
                    break;
                default:
                    break;
            }

            sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);

            /* Choose and transition to next phase */
            Phase next = choose_next_phase();
            transition_to(next);
            verify_no_conflicts();
            phase_index++;
        }

        sleep(1);
    }

    shmdt(g_shared);
    _exit(0);
}
