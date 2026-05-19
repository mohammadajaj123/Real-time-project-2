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

void run_traffic_light(int signal_id) {
    signal(SIGTERM, on_terminate);

    /* Attach to shared memory */
    g_shared = (IntersectionState *)shmat(g_shm_id, 0, 0);
    if (g_shared == (IntersectionState *)-1) {
        perror("shmat");
        _exit(1);
    }

    CommandMsg cmd;
    StatusMsg status;

    printf("[Light %s] Started (PID %d)\n", signal_to_string(signal_id), getpid());

    /* Log startup */
    LogMsg log_msg;
    log_msg.mtype = 1;
    log_msg.event_type = LOG_LIGHT_CHANGE;
    set_log_timestamp(&log_msg);
    log_msg.source_pid = getpid();
    snprintf(log_msg.message, sizeof(log_msg.message),
        "Traffic light %s initialized", signal_to_string(signal_id));
    msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);

    while (1) {
        /* Block on command message for this signal (mtype = signal_id + 1) */
        if (msgrcv(g_mqid[MQ_COMMANDS], &cmd, sizeof(cmd) - sizeof(long),
                   signal_id + 1, 0) == -1) {
            perror("msgrcv");
            continue;
        }

        /* Update shared memory with new state */
        sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
        g_shared->signal_state[signal_id] = cmd.new_state;
        sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);

        /* Send status back */
        status.mtype = 1;
        status.signal_id = signal_id;
        status.current_state = cmd.new_state;
        status.seq_num = cmd.seq_num;
        status.pid = getpid();

        if (msgsnd(g_mqid[MQ_STATUS], &status, sizeof(status) - sizeof(long), 0) == -1) {
            perror("msgsnd(status)");
        }

        /* Log the change */
        log_msg.mtype = 1;
        log_msg.event_type = LOG_LIGHT_CHANGE;
        set_log_timestamp(&log_msg);
        log_msg.source_pid = getpid();
        snprintf(log_msg.message, sizeof(log_msg.message),
            "Signal %s changed to %s",
            signal_to_string(signal_id), light_state_to_string(cmd.new_state));
        msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);
    }

    shmdt(g_shared);
    _exit(0);
}
