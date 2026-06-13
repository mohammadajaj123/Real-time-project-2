#include "common.h"
#include "ipc_util.h"

extern int g_sem_id;
extern int g_shm_id;
extern int g_mqid[NUM_MQ];
extern IntersectionState *g_shared;

static FILE *logfile = NULL;

static void on_terminate(int sig) {
    (void)sig;
    if (logfile) {
        time_t now = time(NULL);
        struct tm *tm_info = localtime(&now);
        char time_str[32];
        strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", tm_info);
        fprintf(logfile, "[%s] Logger shutting down\n", time_str);
        fclose(logfile);
    }
    if (g_shared) {
        shmdt(g_shared);
    }
    _exit(0);
}

void run_logger(void) {
    signal(SIGTERM, on_terminate);

    /* Attach to shared memory */
    g_shared = (IntersectionState *)shmat(g_shm_id, 0, 0);
    if (g_shared == (IntersectionState *)-1) {
        perror("shmat");
        _exit(1);
    }

    /* Open log file */
    logfile = fopen("traffic_log.txt", "w");
    if (!logfile) {
        perror("fopen(traffic_log.txt)");
        _exit(1);
    }

    printf("[Logger] Started (PID %d), writing to traffic_log.txt\n", getpid());

    LogMsg msg;

    while (1) {
        /* Block on log message reception */
        if (msgrcv(g_mqid[MQ_LOG], &msg, sizeof(msg) - sizeof(long), 1, 0) == -1) {
            if (errno == EINTR) {
                break;
            }
            perror("msgrcv");
            continue;
        }

        /* Format timestamp with millisecond precision */
        char timestamp[40];
        struct tm *tm_info = localtime(&msg.timestamp);
        char base[32];
        strftime(base, sizeof(base), "%Y-%m-%d %H:%M:%S", tm_info);
        snprintf(timestamp, sizeof(timestamp), "%s.%03ld", base, msg.timestamp_ms);

        /* Format event type */
        const char *event_name;
        switch (msg.event_type) {
            case LOG_LIGHT_CHANGE:        event_name = "LIGHT_CHANGE"; break;
            case LOG_VEHICLE_DETECT:      event_name = "VEHICLE"; break;
            case LOG_PEDESTRIAN_REQ:      event_name = "PEDESTRIAN"; break;
            case LOG_EMERGENCY_START:     event_name = "EMERGENCY_START"; break;
            case LOG_EMERGENCY_END:       event_name = "EMERGENCY_END"; break;
            case LOG_PHASE_CHANGE:        event_name = "PHASE_CHANGE"; break;
            case LOG_TIMING_VIOLATION:    event_name = "TIMING_VIOLATION"; break;
            case LOG_SAFETY_VIOLATION:    event_name = "SAFETY_VIOLATION"; break;
            case LOG_IPC_FAILURE:         event_name = "IPC_FAILURE"; break;
            case LOG_SYSTEM_START:        event_name = "SYSTEM_START"; break;
            case LOG_SYSTEM_SHUTDOWN:     event_name = "SYSTEM_SHUTDOWN"; break;
            default:                      event_name = "UNKNOWN"; break;
        }

        /* Write to both file and terminal */
        char logline[512];
        snprintf(logline, sizeof(logline),
            "[%s] [%s] [PID %d] %s\n",
            timestamp, event_name, msg.source_pid, msg.message);

        sem_mutex_lock(g_sem_id, SEM_LOG_MUTEX);

        fprintf(stdout, "%s", logline);
        fflush(stdout);

        fprintf(logfile, "%s", logline);
        fflush(logfile);

        sem_mutex_unlock(g_sem_id, SEM_LOG_MUTEX);
    }

    if (logfile) {
        fprintf(logfile, "Logger exiting\n");
        fclose(logfile);
    }
    if (g_shared) {
        shmdt(g_shared);
    }
    _exit(0);
}
