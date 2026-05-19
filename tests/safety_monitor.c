/* Safety monitor: reads shared memory and checks for forbidden state combinations.
 * Usage: ./safety_monitor <shm_id> <duration_seconds>
 * Exit code: 0 = no violations, 1 = violations detected */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <time.h>
#include "../include/common.h"

int main(int argc, char *argv[]) {
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <shm_id> <duration_sec>\n", argv[0]);
        return 2;
    }

    int shm_id = atoi(argv[1]);
    int duration = atoi(argv[2]);

    IntersectionState *s = (IntersectionState *)shmat(shm_id, 0, SHM_RDONLY);
    if (s == (IntersectionState *)-1) {
        perror("shmat");
        return 2;
    }

    int violations = 0;
    int checks = 0;
    time_t start = time(NULL);

    /* Conflict pairs (forbidden simultaneous greens) */
    static const int pairs[][2] = {
        {SIGNAL_N_SR, SIGNAL_E_SR}, {SIGNAL_N_SR, SIGNAL_W_SR},
        {SIGNAL_S_SR, SIGNAL_E_SR}, {SIGNAL_S_SR, SIGNAL_W_SR},
        {SIGNAL_N_SR, SIGNAL_E_LT}, {SIGNAL_N_SR, SIGNAL_W_LT},
        {SIGNAL_S_SR, SIGNAL_E_LT}, {SIGNAL_S_SR, SIGNAL_W_LT},
        {SIGNAL_N_LT, SIGNAL_E_SR}, {SIGNAL_N_LT, SIGNAL_W_SR},
        {SIGNAL_S_LT, SIGNAL_E_SR}, {SIGNAL_S_LT, SIGNAL_W_SR},
        {SIGNAL_N_LT, SIGNAL_E_LT}, {SIGNAL_N_LT, SIGNAL_W_LT},
        {SIGNAL_S_LT, SIGNAL_E_LT}, {SIGNAL_S_LT, SIGNAL_W_LT},
        {SIGNAL_N_SR, SIGNAL_N_LT}, {SIGNAL_S_SR, SIGNAL_S_LT},
        {SIGNAL_E_SR, SIGNAL_E_LT}, {SIGNAL_W_SR, SIGNAL_W_LT},
        {-1, -1}
    };

    while (time(NULL) - start < duration) {
        checks++;
        for (int i = 0; pairs[i][0] >= 0; i++) {
            int a = pairs[i][0], b = pairs[i][1];
            if (s->signal_state[a] == GREEN && s->signal_state[b] == GREEN) {
                violations++;
                fprintf(stderr, "VIOLATION at %ld: %d and %d both GREEN\n",
                        time(NULL), a, b);
            }
        }
        usleep(100000); /* 100ms */
    }

    printf("checks=%d violations=%d\n", checks, violations);
    shmdt(s);
    return violations > 0 ? 1 : 0;
}
