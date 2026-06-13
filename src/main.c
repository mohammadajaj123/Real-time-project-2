#include "common.h"
#include "config.h"
#include "ipc_util.h"
#include "phase_logic.h"
#include "graphics.h"

/* Global IPC resources */
int g_sem_id = -1;
int g_shm_id = -1;
int g_mqid[NUM_MQ] = {-1, -1, -1, -1};
IntersectionState *g_shared = NULL;

/* Child PIDs */
static pid_t g_logger_pid = -1;
static pid_t g_control_pid = -1;
static pid_t g_vehicle_pid = -1;
static pid_t g_ped_pid = -1;
static pid_t g_emg_pid = -1;
static pid_t g_display_pid = -1;
static pid_t g_light_pids[NUM_SIGNALS] = {-1};

/* Forward declarations */
void run_traffic_light(int signal_id);
void run_intersection_control(void);
void run_vehicle_detection(void);
void run_pedestrian(void);
void run_emergency(void);
void run_logger(void);

static void cleanup_all(void);
static void on_signal(int sig);
static void on_child_exit(int sig);

static volatile int g_shutdown_requested = 0;

int main(int argc, char *argv[]) {
    Config cfg;

    if (argc != 2) {
        fprintf(stderr, "Usage: %s <config_file>\n", argv[0]);
        exit(1);
    }

    /* Load configuration */
    config_load(argv[1], &cfg);
    config_print(&cfg);

    /* Create shared memory */
    g_shm_id = shmget(IPC_PRIVATE, sizeof(IntersectionState), IPC_CREAT | 0666);
    if (g_shm_id == -1) {
        perror("shmget");
        exit(1);
    }

    g_shared = (IntersectionState *)shmat(g_shm_id, 0, 0);
    if (g_shared == (IntersectionState *)-1) {
        perror("shmat");
        exit(1);
    }

    /* Initialize shared memory */
    memset(g_shared, 0, sizeof(IntersectionState));
    g_shared->system_running = 1;
    for (int i = 0; i < NUM_SIGNALS; i++) {
        g_shared->signal_state[i] = RED;
    }
    g_shared->active_phase = PHASE_NS_STRAIGHT;
    for (int i = 0; i < NUM_DIRS; i++) {
        g_shared->dir_green_last_time[i] = time(NULL);
    }
    g_shared->phase_start_time = time(NULL);

    /* Copy config to shared memory */
    g_shared->min_green_sec = cfg.min_green_sec;
    g_shared->first_ns_green_sec = cfg.first_ns_green_sec;
    g_shared->yellow_sec = cfg.yellow_sec;
    g_shared->all_red_sec = cfg.all_red_sec;
    g_shared->ped_crossing_sec = cfg.ped_crossing_sec;
    g_shared->ped_clearance_sec = cfg.ped_clearance_sec;  /* NEW */
    g_shared->max_wait_sec = cfg.max_wait_sec;
    g_shared->emergency_response_sec = cfg.emergency_response_sec;

    /* Create semaphores */
    unsigned short start_vals[NUM_SEMS] = {1, 0, 1};
    union semun arg;
    arg.array = start_vals;

    g_sem_id = semget(IPC_PRIVATE, NUM_SEMS, IPC_CREAT | 0666);
    if (g_sem_id == -1) {
        perror("semget");
        exit(1);
    }

    if (semctl(g_sem_id, 0, SETALL, arg) == -1) {
        perror("semctl(SETALL)");
        exit(1);
    }

    /* Create message queues */
    for (int i = 0; i < NUM_MQ; i++) {
        g_mqid[i] = msgget(IPC_PRIVATE, IPC_CREAT | 0666);
        if (g_mqid[i] == -1) {
            perror("msgget");
            exit(1);
        }
    }

    printf("\n=== IPC Resources Created ===\n");
    printf("SharedMemory ID: %d\n", g_shm_id);
    printf("Semaphore Set ID: %d\n", g_sem_id);
    printf("MessageQueues: %d, %d, %d, %d\n", g_mqid[0], g_mqid[1], g_mqid[2], g_mqid[3]);

    /* Install signal handlers */
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGCHLD, on_child_exit);

    /* Log system start */
    LogMsg log_msg;
    log_msg.mtype = 1;
    log_msg.event_type = LOG_SYSTEM_START;
    set_log_timestamp(&log_msg);
    log_msg.source_pid = getpid();
    snprintf(log_msg.message, sizeof(log_msg.message), "System started");

    /* Fork processes in order */
    printf("\n=== Forking child processes ===\n");

    /* Logger must be first so others can send log messages */
    g_logger_pid = fork();
    if (g_logger_pid == -1) {
        perror("fork(logger)");
        exit(1);
    }
    if (g_logger_pid == 0) {
        run_logger();
        _exit(0);
    }
    printf("Logger forked (PID %d)\n", g_logger_pid);

    sleep(1);  /* Give logger time to start */

    /* Send system start log */
    msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), 0);

    /* Fork traffic lights (8 total) */
    for (int i = 0; i < NUM_SIGNALS; i++) {
        g_light_pids[i] = fork();
        if (g_light_pids[i] == -1) {
            perror("fork(traffic_light)");
            exit(1);
        }
        if (g_light_pids[i] == 0) {
            run_traffic_light(i);
            _exit(0);
        }
        printf("Traffic light %d forked (PID %d)\n", i, g_light_pids[i]);
    }

    sleep(1);

    /* Fork intersection control */
    g_control_pid = fork();
    if (g_control_pid == -1) {
        perror("fork(control)");
        exit(1);
    }
    if (g_control_pid == 0) {
        run_intersection_control();
        _exit(0);
    }
    printf("Intersection control forked (PID %d)\n", g_control_pid);

    /* Fork detectors */
    g_vehicle_pid = fork();
    if (g_vehicle_pid == -1) {
        perror("fork(vehicle)");
        exit(1);
    }
    if (g_vehicle_pid == 0) {
        run_vehicle_detection();
        _exit(0);
    }
    printf("Vehicle detection forked (PID %d)\n", g_vehicle_pid);

    g_ped_pid = fork();
    if (g_ped_pid == -1) {
        perror("fork(pedestrian)");
        exit(1);
    }
    if (g_ped_pid == 0) {
        run_pedestrian();
        _exit(0);
    }
    printf("Pedestrian detector forked (PID %d)\n", g_ped_pid);

    g_emg_pid = fork();
    if (g_emg_pid == -1) {
        perror("fork(emergency)");
        exit(1);
    }
    if (g_emg_pid == 0) {
        run_emergency();
        _exit(0);
    }
    printf("Emergency handler forked (PID %d)\n", g_emg_pid);

    /* Fork graphics */
    g_display_pid = fork();
    if (g_display_pid == -1) {
        perror("fork(graphics)");
        exit(1);
    }
    if (g_display_pid == 0) {
        graphics_run(g_shared);
        _exit(0);
    }
    printf("Graphics display forked (PID %d)\n", g_display_pid);

    printf("\n=== System running. Press Ctrl+C to stop. ===\n\n");

    /* Parent waits for signals */
    while (g_shared->system_running && !g_shutdown_requested) {
        sleep(1);
    }
    
    if (g_shutdown_requested) {
        printf("\nShutdown requested, cleaning up...\n");
    }
    cleanup_all();
    return 0;
}

static void cleanup_all(void) {
    printf("\n\n=== Shutting down system ===\n");

    g_shared->system_running = 0;

    /* Log shutdown */
    LogMsg log_msg;
    log_msg.mtype = 1;
    log_msg.event_type = LOG_SYSTEM_SHUTDOWN;
    set_log_timestamp(&log_msg);
    log_msg.source_pid = getpid();
    snprintf(log_msg.message, sizeof(log_msg.message), "System shutting down");
    msgsnd(g_mqid[MQ_LOG], &log_msg, sizeof(log_msg) - sizeof(long), IPC_NOWAIT);

    /* Kill all children in reverse order */
    printf("Killing intersection control...\n");
    if (g_control_pid > 0) kill(g_control_pid, SIGTERM);

    printf("Killing vehicle detection...\n");
    if (g_vehicle_pid > 0) kill(g_vehicle_pid, SIGTERM);

    printf("Killing pedestrian detector...\n");
    if (g_ped_pid > 0) kill(g_ped_pid, SIGTERM);

    printf("Killing emergency handler...\n");
    if (g_emg_pid > 0) kill(g_emg_pid, SIGTERM);

    printf("Killing traffic lights...\n");
    for (int i = 0; i < NUM_SIGNALS; i++) {
        if (g_light_pids[i] > 0) kill(g_light_pids[i], SIGTERM);
    }

    printf("Killing graphics display...\n");
    if (g_display_pid > 0) kill(g_display_pid, SIGTERM);

    /* Give processes time to clean up */
    sleep(2);

    /* Reap children */
    int status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        printf("Reaped child PID %d\n", pid);
    }

    sleep(1);

    /* Kill logger last */
    printf("Killing logger...\n");
    if (g_logger_pid > 0) kill(g_logger_pid, SIGTERM);
    waitpid(g_logger_pid, &status, 0);

    /* Clean up IPC resources */
    printf("Cleaning up IPC resources...\n");

    if (g_shared) {
        shmdt(g_shared);
    }
    if (g_shm_id >= 0) {
        shmctl(g_shm_id, IPC_RMID, 0);
    }
    if (g_sem_id >= 0) {
        semctl(g_sem_id, 0, IPC_RMID, 0);
    }
    for (int i = 0; i < NUM_MQ; i++) {
        if (g_mqid[i] >= 0) {
            msgctl(g_mqid[i], IPC_RMID, 0);
        }
    }

    printf("Shutdown complete.\n");
    exit(0);
}

static void on_signal(int sig) {
    (void)sig;
    g_shutdown_requested = 1;
}

static void on_child_exit(int sig) {
    (void)sig;
    int status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        if (g_shared && g_shared->system_running) {
            fprintf(stderr, "Warning: child process %d exited unexpectedly\n", pid);
        }
    }
}
