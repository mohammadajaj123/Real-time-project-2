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

void run_vehicle_detection(void) {
    signal(SIGTERM, on_terminate);

    /* Attach to shared memory */
    g_shared = (IntersectionState *)shmat(g_shm_id, 0, 0);
    if (g_shared == (IntersectionState *)-1) {
        perror("shmat");
        _exit(1);
    }

    printf("[VehicleDetection] Started (PID %d)\n", getpid());

    srand(getpid() + time(NULL));

    while (g_shared->system_running) {
        /* Random sleep: 1-5 seconds */
        sleep(rand() % 5 + 1);

        /* Random direction */
        Direction dir = rand() % NUM_DIRS;

        /* Random vehicle count: 1-3 */
        int count = rand() % 3 + 1;

        /* Check backpressure: if too many vehicles queued, slow down */
        int vehicle_count = 0;
        sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
        vehicle_count = g_shared->vehicle_count[dir];
        sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);

        if (vehicle_count > 15) {
            sleep(3);  /* Backpressure: wait longer before adding more */
            continue;
        }

        /* Build and send event */
        EventMsg event;
        event.mtype = EVENT_VEHICLE;
        event.direction = dir;
        event.count = count;
        event.timestamp = time(NULL);
        event.priority = 0;

        if (msgsnd(g_mqid[MQ_EVENTS], &event, sizeof(event) - sizeof(long), 0) == -1) {
            perror("msgsnd(MQ_EVENTS)");
        }

        /* Log event */
        LogMsg log_msg;
        log_msg.mtype = 1;
        log_msg.event_type = LOG_VEHICLE_DETECT;
        set_log_timestamp(&log_msg);
        log_msg.source_pid = getpid();
        snprintf(log_msg.message, sizeof(log_msg.message),
            "%d vehicle(s) detected from %s", count, direction_to_string(dir));
        msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);
    }

    shmdt(g_shared);
    _exit(0);
}
