/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the ScarletNX contributors */
/* The kernel's thread entry points for a service fixture that has no kernel (tests/CMakeLists.txt's network fixtures):
   bsd.c marks the guest thread stopped while it waits on the host, so that a game pause (kernel_hold) counts that wait
   as a thread running nothing. Nothing can be paused here, so the mark has no work to do */
#include "nx/hle/kernel/kernel.h"

KThread* kthread_cur(void) { return NULL; }
void kthread_block(KThread* t) { (void)t; }
void kthread_unblock(KThread* t) { (void)t; }
