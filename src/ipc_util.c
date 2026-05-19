#include "ipc_util.h"
#include "common.h"

void sem_mutex_lock(int semid, int sem_num) {
    struct sembuf op = {(unsigned short)sem_num, -1, 0};
    if (semop(semid, &op, 1) == -1) {
        perror("semop(lock)");
    }
}

void sem_mutex_unlock(int semid, int sem_num) {
    struct sembuf op = {(unsigned short)sem_num, 1, 0};
    if (semop(semid, &op, 1) == -1) {
        perror("semop(unlock)");
    }
}

void sem_wait_for(int semid, int sem_num) {
    struct sembuf op = {(unsigned short)sem_num, -1, 0};
    if (semop(semid, &op, 1) == -1) {
        perror("semop(wait)");
    }
}

void sem_signal(int semid, int sem_num) {
    struct sembuf op = {(unsigned short)sem_num, 1, 0};
    if (semop(semid, &op, 1) == -1) {
        perror("semop(signal)");
    }
}

void sem_set_val(int semid, int sem_num, int val) {
    union semun arg;
    arg.val = val;
    if (semctl(semid, sem_num, SETVAL, arg) == -1) {
        perror("semctl(SETVAL)");
    }
}

int sem_get_val(int semid, int sem_num) {
    int val = semctl(semid, sem_num, GETVAL, 0);
    if (val == -1) {
        perror("semctl(GETVAL)");
        return -1;
    }
    return val;
}
