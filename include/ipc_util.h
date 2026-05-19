#ifndef __IPC_UTIL_H_
#define __IPC_UTIL_H_

void sem_mutex_lock(int semid, int sem_num);
void sem_mutex_unlock(int semid, int sem_num);
void sem_wait_for(int semid, int sem_num);
void sem_signal(int semid, int sem_num);
void sem_set_val(int semid, int sem_num, int val);
int sem_get_val(int semid, int sem_num);

#endif
