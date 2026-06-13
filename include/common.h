#ifndef __COMMON_H_
#define __COMMON_H_

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/msg.h>
#include <sys/wait.h>
#include <time.h>
#include <signal.h>
#include <errno.h>

/* =============== Enumerations =============== */

typedef enum {
    RED = 0,
    YELLOW,
    GREEN
} LightState;

typedef enum {
    DONT_WALK = 0,
    WALK
} PedState;

typedef enum {
    SIGNAL_N_SR = 0,   /* North straight/right */
    SIGNAL_N_LT,       /* North left-turn */
    SIGNAL_S_SR,       /* South straight/right */
    SIGNAL_S_LT,       /* South left-turn */
    SIGNAL_E_SR,       /* East straight/right */
    SIGNAL_E_LT,       /* East left-turn */
    SIGNAL_W_SR,       /* West straight/right */
    SIGNAL_W_LT,       /* West left-turn */
    NUM_SIGNALS        /* = 8 */
} SignalID;

typedef enum {
    DIR_NORTH = 0,
    DIR_SOUTH,
    DIR_EAST,
    DIR_WEST,
    NUM_DIRS
} Direction;

/* Phases per reference doc Section 7 (with NOTE applied: left turns split per-direction
 * because reference Section 6 lists ALL left-vs-left as conflicting). */
typedef enum {
    PHASE_NS_STRAIGHT = 0,   /* N_SR + S_SR green; parallel allowed */
    PHASE_N_LEFT,            /* N_LT only green */
    PHASE_S_LEFT,            /* S_LT only green */
    PHASE_EW_STRAIGHT,       /* E_SR + W_SR green */
    PHASE_E_LEFT,            /* E_LT only green */
    PHASE_W_LEFT,            /* W_LT only green */
    PHASE_PEDESTRIAN,        /* all vehicle signals red; pedestrian WALK */
    PHASE_EMERGENCY,         /* emergency direction green only */
    PHASE_ALL_RED,           /* transient transition state */
    NUM_PHASES
} Phase;

typedef enum {
    LOG_LIGHT_CHANGE = 1,
    LOG_VEHICLE_DETECT,
    LOG_PEDESTRIAN_REQ,
    LOG_EMERGENCY_START,
    LOG_EMERGENCY_END,
    LOG_PHASE_CHANGE,
    LOG_TIMING_VIOLATION,
    LOG_SAFETY_VIOLATION,
    LOG_IPC_FAILURE,
    LOG_SYSTEM_START,
    LOG_SYSTEM_SHUTDOWN
} LogEventType;

/* Event message types */
#define EVENT_VEHICLE    1
#define EVENT_PEDESTRIAN 2
#define EVENT_EMERGENCY  3
#define EVENT_CLEAR_EMG  4

/* Message queue indices */
#define MQ_COMMANDS    0
#define MQ_STATUS      1
#define MQ_EVENTS      2
#define MQ_LOG         3
#define NUM_MQ         4

/* Semaphore indices */
#define SEM_SHM_WRITE   0
#define SEM_PHASE_READY 1
#define SEM_LOG_MUTEX   2
#define NUM_SEMS        3

/* Log message max length */
#define LOG_MSG_MAX 256

/* =============== Shared Memory Struct =============== */

typedef struct {
    /* Signal states (indexed by SignalID 0-7) */
    LightState signal_state[NUM_SIGNALS];

    /* Phase tracking */
    Phase active_phase;
    Phase next_phase;
    int phase_elapsed_sec;
    int phase_duration_sec;
    time_t phase_start_time;
    time_t last_state_change_time;

    /* Vehicle state (indexed by Direction 0-3) */
    int vehicle_count[NUM_DIRS];
    time_t dir_green_last_time[NUM_DIRS];

    /* live queue lengths from the graphics sim (cars waiting per approach) */
    int sim_waiting[NUM_DIRS];
    int sim_lt_waiting[NUM_DIRS];   /* left-turn subset */

    /* Pedestrian state */
    int ped_request[NUM_DIRS];      /* 1 = pending button press, 0 = idle */
    int ped_crossing_active;        /* 1 = pedestrian phase active */
    PedState ped_signal[NUM_DIRS];  /* WALK / DONT_WALK per crosswalk */
    time_t ped_request_time[NUM_DIRS]; /* when each request was made */
    int ped_clearance_active;       /* 1 if pedestrians still in crosswalk */

    /* Emergency state */
    int emergency_active;
    Direction emergency_dir;        /* travel direction */
    Direction emergency_from;       /* entry arm */
    Direction emergency_to;         /* exit arm */
    time_t emergency_start_time;

    /* Violation counters */
    int safety_violation_count;
    int timing_violation_count;

    /* System status */
    int system_running;

    /* Config mirror */
    int min_green_sec;
    int first_ns_green_sec;         /* first NS phase only */
    int yellow_sec;
    int all_red_sec;
    int ped_crossing_sec;
    int ped_clearance_sec;
    int max_wait_sec;
    int emergency_response_sec;
} IntersectionState;

/* =============== Message Structs =============== */

/* Command message: controller -> traffic lights */
typedef struct {
    long mtype;          /* signal_id + 1 (range 1-8) */
    SignalID signal_id;
    LightState new_state;
    int duration_ms;
    int seq_num;
} CommandMsg;

/* Status message: traffic lights -> controller */
typedef struct {
    long mtype;          /* always 1 */
    SignalID signal_id;
    LightState current_state;
    int seq_num;
    int pid;
} StatusMsg;

/* Event message: detectors -> controller */
typedef struct {
    long mtype;          /* EVENT_VEHICLE, EVENT_PEDESTRIAN, EVENT_EMERGENCY, EVENT_CLEAR_EMG */
    Direction direction;
    int count;
    time_t timestamp;
    int priority;
} EventMsg;

/* Log message: all processes -> logger */
typedef struct {
    long mtype;                  /* always 1 */
    LogEventType event_type;
    time_t timestamp;
    long timestamp_ms;           /* millisecond component (0-999) */
    pid_t source_pid;
    char message[LOG_MSG_MAX];
} LogMsg;

/* =============== Union for semctl =============== */

union semun {
    int val;
    struct semid_ds *buf;
    unsigned short *array;
};

/* =============== Global IPC Resources =============== */

extern int g_sem_id;
extern int g_shm_id;
extern int g_mqid[NUM_MQ];
extern IntersectionState *g_shared;

/* =============== Helper functions =============== */

const char *phase_to_string(Phase p);
const char *signal_to_string(SignalID s);
const char *direction_to_string(Direction d);
const char *light_state_to_string(LightState ls);
Direction opposite_direction(Direction d);
void set_log_timestamp(LogMsg *msg);

/* Safety / right-turn helpers (reference Section 6, 3.3) */
int signals_conflict(SignalID a, SignalID b);
int is_safe_state(const IntersectionState *s);
int can_turn_right(Direction from, const IntersectionState *s);
int ped_conflicts_with_signal(Direction ped_dir, SignalID sig);

/* Returns 1 if pedestrian crosswalk `ped_dir` is safe during phase `p`
 * (no moving vehicle crosses through it). Used to set ped_signal[]
 * automatically on each phase entry. */
int ped_safe_during_phase(Phase p, Direction ped_dir);

/* Right-turn helpers */
Direction right_turn_target(Direction from);
SignalID  right_turn_target_signal(Direction from);
Direction right_turn_ped_to_check(Direction from);

#endif  