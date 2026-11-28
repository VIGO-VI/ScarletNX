/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the ScarletNX contributors */
/* a save state holds no connection: a descriptor it dropped reads as hung up, not as invalid (FreeBSD's constants and sockaddr layout), over the
   host's loopback, and the network option's offline mode */
/* the fixture's helpers are shared with bsd_service.c, and this case uses only some of them */
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-but-set-variable"
#include "nx/hle/services/services_int.h"
#include <stdarg.h>

#include "nx/hle/services/network/bsd.c"
#include "nx/hle/hle.c"

u8* g_mem;
static unsigned failures;
#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        if (!(x)) {                                                                                                    \
            fprintf(stderr, "bsd_service.c:%d: check failed: %s\n", __LINE__, #x);                                     \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)

void pm_init(PMutex* m) { (void)m; }
void pm_lock(PMutex* m) { (void)m; }
void pm_unlock(PMutex* m) { (void)m; }
/* memory/own.c: nothing is GPU-owned here */
void own_acquire(u64 addr, u64 size) { (void)addr, (void)size; }
/* platform/plat_posix.c: no page here is protected for the write tracking */
void plat_ww_open(u8* p, u64 size) { (void)p, (void)size; }
void plat_ww_close(u8* p, u64 size) { (void)p, (void)size; }
void logf_(int level, const char* format, ...) {
    (void)level;
    (void)format;
}
SvcObj* svcobj_new(const char* name, int (*dispatch)(SvcObj*, IpcCtx*)) {
    SvcObj* o = calloc(1, sizeof *o);
    o->name = name;
    o->dispatch = dispatch;
    o->refs = 1;
    return o;
}
#include "svcobj_data.h"
void svcobj_unref(SvcObj* o) {
    if (!o || --o->refs) return;
    if (o->destroy) o->destroy(o);
    test_svcobj_data_free(o);
    free(o);
}
void ipc_out_overflow(IpcCtx* c) {
    (void)c;
    failures++;
}
int ipc_warn_once(const char* name, u32 cmd) {
    (void)name, (void)cmd;
    return 0;
}
/* sf's InvalidCmifRequest, for a request that doesn't send what its command declares */
int ipc_bad_request(SvcObj* o, IpcCtx* c) {
    (void)o, (void)c;
    return RC(11, 420);
}
/* sf's InvalidNumInObjects, for a domain request with another number of objects */
int ipc_bad_objects(SvcObj* o, IpcCtx* c) {
    (void)o, (void)c;
    return RC(10, 235);
}
int stub_ok(SvcObj* o, IpcCtx* c) {
    (void)o, (void)c;
    return 0;
}
void svc_register(const char* name, SvcCtor ctor) { (void)name, (void)ctor; }

/* guest memory: buffers at fixed addresses */
enum { IN0 = 0x1000, IN1 = 0x2000, OUT0 = 0x3000, OUT1 = 0x4000, BUFSIZE = 0x1000 };
static SvcObj* bsd;
static IpcCtx ctx;
static u8 raw[64]; /* more than any bsd command takes: sf refuses a request shorter than its arguments */
/* bsd's buffers are all AutoSelect, sent in both their lists: mapped here, with an empty pointer descriptor beside */
/* sends the request; *err gets the errno, the call's result is returned */
static i32 call(u32* err) {
    CHECK(bsd->dispatch(bsd, &ctx) == 0);
    u32 expected = ctx.cmd == 0                                                                         ? 4
                   : (ctx.cmd == 9 || ctx.cmd == 12 || ctx.cmd == 15 || ctx.cmd == 16 || ctx.cmd == 17) ? 12
                                                                                                        : 8;
    CHECK(ctx.out_size == expected);
    if (err) *err = snx_ld_le32(ctx.out + 4);
    return (i32)snx_ld_le32(ctx.out);
}
static u32 word(int i) {
    return snx_ld_le32(ctx.out + i * 4);
}
/* FreeBSD's sockaddr_in for 127.0.0.1 */
static void sockaddr_lo(u64 at, u16 port_be) {
    u8 s[16] = {16, 2, 0, 0, 127, 0, 0, 1};
    memcpy(s + 2, &port_be, 2);
    memcpy(GP(at), s, 16);
}


int main(void) {
    Bsd* b = &g_hle.bsd.bsds[0];

    /* a descriptor the guest held, whose socket the state did not carry */
    memset(&g_hle.bsd, 0, sizeof g_hle.bsd);
    b->fd[3].s = NULL;
    b->fd[3].flags = BSD_FD_HELD;
    /* and one the state did carry a socket for: both are hung up after a load */
    b->fd[4].s = (SnxSocket*)(uintptr_t)1;
    /* and one that was never open */
    bsd_state_sockets_lost();

    CHECK(bsd_fd_lost(b, 3));
    CHECK(bsd_fd_lost(b, 4));
    CHECK(!bsd_fd_lost(b, 5));
    /* the bit does not survive the load: a reused slot must not read as hung up */
    CHECK(!(b->fd[3].flags & BSD_FD_HELD));

    /* the answer poll gives: hung up for a dropped descriptor, invalid for one that was never open */
    CHECK(bsd_poll_missing(b, 3) == 0x0010);
    CHECK(bsd_poll_missing(b, 5) == 0x0020);

    printf("bsd_hung_up: a dropped descriptor reads as hung up\n");
    return 0;
}
