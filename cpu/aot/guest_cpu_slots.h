// SPDX-License-Identifier: GPL-2.0-or-later
// What the ahead-of-time engine has besides guest_cpu.h (from src/guest_cpu.h of Bloodborne-Android).
#pragma once
#include "guest_cpu.h"
#pragma GCC visibility push(default)
extern "C" {
typedef struct {
    uint64_t gpr[GUEST_GPRS];
    uint64_t rip;
    uint64_t rflags;
    uint32_t mxcsr, reserved;
    uint8_t ymm[16][32];
} GuestRegsEx;
enum { GUEST_HOOK_CONTINUE = 0, GUEST_HOOK_JUMP = 1, GUEST_HOOK_RETURN = 2 };
typedef uint32_t (*GuestHookEx)(void* context, GuestRegsEx* regs);
}
#pragma GCC visibility pop
