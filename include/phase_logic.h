#ifndef __PHASE_LOGIC_H_
#define __PHASE_LOGIC_H_

#include "common.h"

void apply_phase(Phase p);
void transition_to(Phase next);
Phase choose_next_phase(void);
void verify_no_conflicts(void);
int is_signal_green_in_phase(SignalID sig, Phase p);

#endif
