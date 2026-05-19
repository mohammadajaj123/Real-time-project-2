/* Inject specific events into a running traffic controller via MQ_EVENTS.
 * Usage: ./event_injector <events_mq_id> <event_type> <direction>
 *   event_type: V=vehicle, P=pedestrian, E=emergency, C=clear_emergency
 *   direction:  0=N 1=S 2=E 3=W
 */

#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <time.h>
#include "../include/common.h"

int main(int argc, char *argv[]) {
    if (argc != 4) {
        fprintf(stderr, "Usage: %s <events_mq_id> <type:V|P|E|C> <dir:0-3>\n", argv[0]);
        return 1;
    }
    int mqid = atoi(argv[1]);
    char type = argv[2][0];
    int dir = atoi(argv[3]);

    EventMsg msg;
    msg.direction = dir;
    msg.count = 1;
    msg.timestamp = time(NULL);
    msg.priority = 0;

    switch (type) {
        case 'V': msg.mtype = EVENT_VEHICLE; break;
        case 'P': msg.mtype = EVENT_PEDESTRIAN; break;
        case 'E': msg.mtype = EVENT_EMERGENCY; msg.priority = 1; break;
        case 'C': msg.mtype = EVENT_CLEAR_EMG; break;
        default: fprintf(stderr, "Bad event type\n"); return 1;
    }

    if (msgsnd(mqid, &msg, sizeof(msg) - sizeof(long), 0) == -1) {
        perror("msgsnd");
        return 2;
    }
    printf("Injected %c dir=%d at %ld\n", type, dir, time(NULL));
    return 0;
}
