#ifndef ATHRILL_RISCV_STATE_H
#define ATHRILL_RISCV_STATE_H

#include "target_cpu.h"
#include "athrill_state.h"

void riscv_core_state(TargetCoreType *core, const AthrillStateIo *io);
void riscv_core_loaded(TargetCoreType *core);

#endif
