#ifndef ATHRILL_RISCV_XLEN_H
#define ATHRILL_RISCV_XLEN_H

#include "std_types.h"

#ifndef CPU_CONFIG_XLEN
#define CPU_CONFIG_XLEN 64
#endif

#if CPU_CONFIG_XLEN == 64
typedef uint64 RiscvReg;
typedef sint64 RiscvSreg;
typedef __int128 RiscvWide;
typedef unsigned __int128 RiscvUwide;
#elif CPU_CONFIG_XLEN == 32
typedef uint32 RiscvReg;
typedef sint32 RiscvSreg;
typedef sint64 RiscvWide;
typedef uint64 RiscvUwide;
#else
#error "CPU_CONFIG_XLEN must be 32 or 64"
#endif

#define RISCV_XLEN_MIN ((RiscvReg)1U << (CPU_CONFIG_XLEN - 1))

#endif
