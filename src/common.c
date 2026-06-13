#include "common.h"
#include <sys/time.h>

void set_log_timestamp(LogMsg *msg) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    msg->timestamp = tv.tv_sec;
    msg->timestamp_ms = tv.tv_usec / 1000;
}

const char *phase_to_string(Phase p) {
    switch (p) {
        case PHASE_NS_STRAIGHT:  return "NS_STRAIGHT";
        case PHASE_N_LEFT:       return "N_LEFT";
        case PHASE_S_LEFT:       return "S_LEFT";
        case PHASE_EW_STRAIGHT:  return "EW_STRAIGHT";
        case PHASE_E_LEFT:       return "E_LEFT";
        case PHASE_W_LEFT:       return "W_LEFT";
        case PHASE_PEDESTRIAN:   return "PEDESTRIAN";
        case PHASE_EMERGENCY:    return "EMERGENCY";
        case PHASE_ALL_RED:      return "ALL_RED";
        default:                 return "UNKNOWN";
    }
}

/* ============================================================================
 * Conflict matrix per reference document Section 6
 *   Two vehicle signals CONFLICT if their paths intersect and they cannot
 *   both be GREEN simultaneously.
 * ============================================================================ */
int signals_conflict(SignalID a, SignalID b) {
    if (a == b) return 0;
    /* Non-conflicting pairs: parallel same-axis straights */
    if ((a == SIGNAL_N_SR && b == SIGNAL_S_SR) ||
        (a == SIGNAL_S_SR && b == SIGNAL_N_SR)) return 0;
    if ((a == SIGNAL_E_SR && b == SIGNAL_W_SR) ||
        (a == SIGNAL_W_SR && b == SIGNAL_E_SR)) return 0;
    /* Everything else in the matrix conflicts:
     *   - any NS straight vs any EW straight/left
     *   - any EW straight vs any NS straight/left
     *   - any X_STRAIGHT vs opposing X_LEFT (e.g. N_SR vs S_LT)
     *   - any two left turns (all cross at center)
     *   - X_SR vs X_LT same direction (same-lane conflict in this design) */
    return 1;
}

int is_safe_state(const IntersectionState *s) {
    for (int i = 0; i < NUM_SIGNALS; i++) {
        if (s->signal_state[i] != GREEN) continue;
        for (int j = i + 1; j < NUM_SIGNALS; j++) {
            if (s->signal_state[j] != GREEN) continue;
            if (signals_conflict(i, j)) return 0;
        }
    }
    /* Check pedestrian-vs-vehicle safety per Section 4 */
    for (int d = 0; d < NUM_DIRS; d++) {
        if (s->ped_signal[d] != WALK) continue;
        for (int sig = 0; sig < NUM_SIGNALS; sig++) {
            LightState ls = s->signal_state[sig];
            if (ls == RED) continue;  /* only RED is safe vs pedestrian */
            if (ped_conflicts_with_signal((Direction)d, (SignalID)sig)) return 0;
        }
    }
    return 1;
}

/* Pedestrian crosswalk vs vehicle signal conflict (PHYSICAL).
 *
 * PED_X is unsafe when any vehicle signal is GREEN/YELLOW whose path ENTERS
 * or EXITS the X arm of the intersection.
 *
 * Entry/exit per signal (DIR_X = direction of travel):
 *   N_SR (going north):   enters S arm, exits N arm
 *   S_SR (going south):   enters N arm, exits S arm
 *   E_SR (going east):    enters W arm, exits E arm
 *   W_SR (going west):    enters E arm, exits W arm
 *   N_LT (northbound LT): enters S arm, exits W arm
 *   S_LT (southbound LT): enters N arm, exits E arm
 *   E_LT (eastbound LT):  enters W arm, exits N arm
 *   W_LT (westbound LT):  enters E arm, exits S arm
 */
int ped_conflicts_with_signal(Direction ped_dir, SignalID sig) {
    switch (ped_dir) {
        case DIR_NORTH:   /* N arm: conflicts with any path entering or exiting N */
            return sig == SIGNAL_N_SR ||  /* exits N */
                   sig == SIGNAL_S_SR ||  /* enters from N */
                   sig == SIGNAL_S_LT ||  /* enters from N */
                   sig == SIGNAL_E_LT;    /* exits N */
        case DIR_SOUTH:   /* S arm */
            return sig == SIGNAL_N_SR ||  /* enters from S */
                   sig == SIGNAL_S_SR ||  /* exits S */
                   sig == SIGNAL_N_LT ||  /* enters from S */
                   sig == SIGNAL_W_LT;    /* exits S */
        case DIR_EAST:    /* E arm */
            return sig == SIGNAL_E_SR ||  /* exits E */
                   sig == SIGNAL_W_SR ||  /* enters from E */
                   sig == SIGNAL_S_LT ||  /* exits E */
                   sig == SIGNAL_W_LT;    /* enters from E */
        case DIR_WEST:    /* W arm */
            return sig == SIGNAL_W_SR ||  /* exits W */
                   sig == SIGNAL_E_SR ||  /* enters from W */
                   sig == SIGNAL_N_LT ||  /* exits W */
                   sig == SIGNAL_E_LT;    /* enters from W */
        default:
            return 0;
    }
}

/* ============================================================================
 * Pedestrian crosswalk WALK rules per FINAL spec Section 5 (SIMPLIFIED):
 *
 *   Rule A: All vehicle signals RED   -> all 4 crosswalks WALK
 *   Rule B: Exactly one LEFT signal G -> 3 OTHER crosswalks WALK
 *                                        (matching direction = DONT_WALK)
 *   Otherwise (any STRAIGHT, YELLOW, EMERGENCY): all crosswalks DONT_WALK
 *
 * Mapping is by signal-direction name: SIGNAL_N_LT green => PED_NORTH = DONT.
 * ============================================================================ */
int ped_safe_during_phase(Phase p, Direction ped_dir) {
    /* Physical safety: a crosswalk is UNSAFE if any active vehicle path
     * (entry OR exit) goes through it.
     *
     * Convention: DIR_X = direction of vehicle travel.
     *   PHASE_N_LEFT = N_LT green = northbound LT: enters S, exits W
     *   PHASE_S_LEFT = S_LT green = southbound LT: enters N, exits E
     *   PHASE_E_LEFT = E_LT green = eastbound LT:  enters W, exits N
     *   PHASE_W_LEFT = W_LT green = westbound LT:  enters E, exits S
     *
     * STRAIGHT phases additionally allow right-turners (controlled by own SR)
     * that cross perpendicular crosswalks, so all 4 are unsafe.
     *
     * [phase][ped_dir]:  1 = WALK, 0 = DONT_WALK
     */
    static const int table[NUM_PHASES][NUM_DIRS] = {
        /*                       N  S  E  W   */
        /* PHASE_NS_STRAIGHT */ {0, 0, 0, 0},  /* straight + right-turners cross all */
        /* PHASE_N_LEFT     */  {1, 0, 1, 0},  /* northbound LT: enters S, exits W   */
        /* PHASE_S_LEFT     */  {0, 1, 0, 1},  /* southbound LT: enters N, exits E   */
        /* PHASE_EW_STRAIGHT*/  {0, 0, 0, 0},  /* straight + right-turners cross all */
        /* PHASE_E_LEFT     */  {0, 1, 1, 0},  /* eastbound LT:  enters W, exits N   */
        /* PHASE_W_LEFT     */  {1, 0, 0, 1},  /* westbound LT:  enters E, exits S   */
        /* PHASE_PEDESTRIAN */  {1, 1, 1, 1},
        /* PHASE_EMERGENCY  */  {0, 0, 0, 0},
        /* PHASE_ALL_RED    */  {1, 1, 1, 1},
    };
    if (p < 0 || p >= NUM_PHASES) return 0;
    if (ped_dir < 0 || ped_dir >= NUM_DIRS) return 0;
    return table[p][ped_dir];
}

/* Right-turn target direction (where a right-turning vehicle ends up) */
Direction right_turn_target(Direction from) {
    switch (from) {
        case DIR_NORTH: return DIR_EAST;   /* northbound right-turn heads east */
        case DIR_SOUTH: return DIR_WEST;
        case DIR_EAST:  return DIR_SOUTH;
        case DIR_WEST:  return DIR_NORTH;
        default:        return DIR_NORTH;
    }
}

/* Straight signal of the target direction (Condition A.ii in reference 3.3) */
SignalID right_turn_target_signal(Direction from) {
    switch (right_turn_target(from)) {
        case DIR_NORTH: return SIGNAL_N_SR;
        case DIR_SOUTH: return SIGNAL_S_SR;
        case DIR_EAST:  return SIGNAL_E_SR;
        case DIR_WEST:  return SIGNAL_W_SR;
        default:        return SIGNAL_N_SR;
    }
}

/* Pedestrian crosswalk a right-turning vehicle must yield to (Condition B) */
Direction right_turn_ped_to_check(Direction from) {
    /* The pedestrian crosswalk on the arm the car EXITS into */
    return right_turn_target(from);
}

/* Right-turn permission per reference Section 3.3.
 * 'from' is the direction the car is travelling. */
int can_turn_right(Direction from, const IntersectionState *s) {
    /* Right-turn target & conflicting crosswalk */
    SignalID own_str, target_str;
    Direction conflict_ped;
    switch (from) {
    case DIR_NORTH:  /* N to E (right) */
        own_str = SIGNAL_N_SR; target_str = SIGNAL_E_SR; conflict_ped = DIR_EAST; break;
    case DIR_SOUTH:  /* S to W */
        own_str = SIGNAL_S_SR; target_str = SIGNAL_W_SR; conflict_ped = DIR_WEST; break;
    case DIR_EAST:   /* E to S */
        own_str = SIGNAL_E_SR; target_str = SIGNAL_S_SR; conflict_ped = DIR_SOUTH; break;
    case DIR_WEST:   /* W to N */
        own_str = SIGNAL_W_SR; target_str = SIGNAL_N_SR; conflict_ped = DIR_NORTH; break;
    default: return 0;
    }
    /* pedestrian on the target crosswalk must be stopped */
    if (s->ped_signal[conflict_ped] != DONT_WALK) return 0;

    /* own straight signal green: protected turn, safe even in an emergency */
    if (s->signal_state[own_str] == GREEN) return 1;

    /* merging into the target lane is only allowed when there's no emergency */
    if (!s->emergency_active && s->signal_state[target_str] == GREEN) return 1;

    return 0;
}

const char *signal_to_string(SignalID s) {
    switch (s) {
        case SIGNAL_N_SR: return "N_SR";
        case SIGNAL_N_LT: return "N_LT";
        case SIGNAL_S_SR: return "S_SR";
        case SIGNAL_S_LT: return "S_LT";
        case SIGNAL_E_SR: return "E_SR";
        case SIGNAL_E_LT: return "E_LT";
        case SIGNAL_W_SR: return "W_SR";
        case SIGNAL_W_LT: return "W_LT";
        default:          return "UNKNOWN";
    }
}

const char *direction_to_string(Direction d) {
    switch (d) {
        case DIR_NORTH: return "NORTH";
        case DIR_SOUTH: return "SOUTH";
        case DIR_EAST:  return "EAST";
        case DIR_WEST:  return "WEST";
        default:        return "UNKNOWN";
    }
}

/* opposite compass direction */
Direction opposite_direction(Direction d) {
    switch (d) {
        case DIR_NORTH: return DIR_SOUTH;
        case DIR_SOUTH: return DIR_NORTH;
        case DIR_EAST:  return DIR_WEST;
        case DIR_WEST:  return DIR_EAST;
        default:        return DIR_NORTH;
    }
}

const char *light_state_to_string(LightState ls) {
    switch (ls) {
        case RED:    return "RED";
        case YELLOW: return "YELLOW";
        case GREEN:  return "GREEN";
        default:     return "UNKNOWN";
    }
}