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

void run_emergency(void) {
    signal(SIGTERM, on_terminate);

    /* Attach to shared memory */
    g_shared = (IntersectionState *)shmat(g_shm_id, 0, 0);
    if (g_shared == (IntersectionState *)-1) {
        perror("shmat");
        _exit(1);
    }

    printf("[Emergency] Started (PID %d)\n", getpid());

    srand(getpid() + time(NULL));

    while (g_shared->system_running) {
        /* Random sleep: 30-90 seconds (emergencies are rare) */
        sleep(rand() % 60 + 30);

        /* Random direction */
        Direction dir = rand() % NUM_DIRS;

        /* Send emergency event */
        EventMsg event;
        event.mtype = EVENT_EMERGENCY;
        event.direction = dir;
        event.count = 0;
        event.timestamp = time(NULL);
        event.priority = 1;

        if (msgsnd(g_mqid[MQ_EVENTS], &event, sizeof(event) - sizeof(long), 0) == -1) {
            perror("msgsnd(emergency)");
        }

        /* Simulate emergency vehicle passing: wait then clear */
        int response_time = g_shared->emergency_response_sec + 5;
        sleep(response_time);

        /* Send clear event */
        EventMsg clear_event;
        clear_event.mtype = EVENT_CLEAR_EMG;
        clear_event.direction = dir;
        clear_event.count = 0;
        clear_event.timestamp = time(NULL);
        clear_event.priority = 0;

        if (msgsnd(g_mqid[MQ_EVENTS], &clear_event, sizeof(clear_event) - sizeof(long), 0) == -1) {
            perror("msgsnd(clear)");
        }
    }

    shmdt(g_shared);
    _exit(0);
}
