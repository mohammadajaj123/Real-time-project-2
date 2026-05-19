#include "common.h"
#include "ipc_util.h"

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

void run_pedestrian(void) {
    signal(SIGTERM, on_terminate);

    /* Attach to shared memory */
    g_shared = (IntersectionState *)shmat(g_shm_id, 0, 0);
    if (g_shared == (IntersectionState *)-1) {
        perror("shmat");
        _exit(1);
    }

    printf("[Pedestrian] Started (PID %d)\n", getpid());

    srand(getpid() + time(NULL));

    while (g_shared->system_running) {
        /* Random sleep: 10-30 seconds (pedestrians are less frequent) */
        sleep(rand() % 20 + 10);

        /* Random crossing direction */
        Direction dir = rand() % NUM_DIRS;

        /* Set pedestrian request in shared memory (debounce: don't reset
         * request_time if a request is already pending for this direction) */
        sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
        if (!g_shared->ped_request[dir]) {
            g_shared->ped_request[dir] = 1;
            g_shared->ped_request_time[dir] = time(NULL);
        }
        sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);

        /* Send event */
        EventMsg event;
        event.mtype = EVENT_PEDESTRIAN;
        event.direction = dir;
        event.count = 0;
        event.timestamp = time(NULL);
        event.priority = 0;

        if (msgsnd(g_mqid[MQ_EVENTS], &event, sizeof(event) - sizeof(long), 0) == -1) {
            perror("msgsnd(MQ_EVENTS)");
        }

        /* Log event */
        LogMsg log_msg;
        log_msg.mtype = 1;
        log_msg.event_type = LOG_PEDESTRIAN_REQ;
        set_log_timestamp(&log_msg);
        log_msg.source_pid = getpid();
        snprintf(log_msg.message, sizeof(log_msg.message),
            "Pedestrian crossing requested for %s", direction_to_string(dir));
        msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);
    }

    shmdt(g_shared);
    _exit(0);
}
