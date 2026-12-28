/* sceKernelReleaseWaitThread in the scheduler: every kind of wait ends early, the released
 * thread can tell, and a release that ended a delay carries over to one later wait. */
#define _CRT_SECURE_NO_WARNINGS
#include "recomp.h"
#include "perf_stats.h"
#include "test_platform.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ERR_ILLEGAL_THID 0x80020197u
#define ERR_UNKNOWN_THID 0x80020198u
#define ERR_NOT_WAIT 0x800201a6u

#define TEST_OBJ 0x54455354u
#define STACK_SIZE 0x1000u
#define LONG_DELAY_US 60000000u
#define MAX_VBLANKS 100000u

/* ---- what sched.c needs from the rest of the runtime ---- */
uint8_t *g_mem;
uint8_t g_scratchpad[SR_SCRATCHPAD_SIZE];
int g_sr_gpu_vram_read_watch;
int g_sr_gpu_vram_write_watch;

struct SrBlockAlloc {
    uint32_t next;
};
static SrBlockAlloc s_allocator = {0x08810000u};
static uint32_t s_next_uid = 0x100u;
static uint32_t s_vblanks;
static int s_failures;
static int s_finished;

void sr_gpu_vram_read(uint32_t address, uint32_t bytes) { (void)address; (void)bytes; }
void sr_gpu_vram_dirty(uint32_t address, uint32_t bytes) { (void)address; (void)bytes; }
void sr_gpu_vram_prepare_write(uint32_t address, uint32_t bytes) { (void)address; (void)bytes; }
void sr_oor(uint32_t address, uint32_t value, int store) {
    fprintf(stderr, "unexpected out-of-range %s at 0x%08x = 0x%08x\n",
            store ? "store" : "read", address, value);
    abort();
}

uint32_t sr_ba_alloc(SrBlockAlloc *a, uint32_t *size, int from_top, const char *tag) {
    uint32_t start = a->next;
    (void)from_top;
    (void)tag;
    *size = (*size + 0xffu) & ~0xffu;
    a->next += *size;
    return start;
}
uint32_t sr_ba_alloc_at(SrBlockAlloc *a, uint32_t position, uint32_t size, const char *tag) {
    (void)a; (void)size; (void)tag;
    return position;
}
int sr_ba_free(SrBlockAlloc *a, uint32_t position) { (void)a; (void)position; return 1; }
SrBlockAlloc *sr_kmem_user(void) { return &s_allocator; }
uint32_t sr_hle_stack_top(int which) { (void)which; return 0x08808000u; }
uint32_t sr_alloc_uid_type(uint32_t type) { (void)type; return s_next_uid++; }
void sr_register_uid_type(uint32_t uid, uint32_t type) { (void)uid; (void)type; }
void sr_unregister_uid(uint32_t uid) { (void)uid; }
int sr_cb_run_pending(CpuState *s, uint32_t uid) { (void)s; (void)uid; return 0; }
void sr_ge_run_interrupts(CpuState *s) { (void)s; }
void sr_intr_run_vblank(CpuState *s) { (void)s; }
uint32_t sr_present_count(void) { return 0; }
SrPerfCategory sr_perf_current(void) { return SR_PERF_SCHEDULER; }
SrPerfCategory sr_perf_switch(SrPerfCategory category) { return category; }
void sr_perf_counter_add(SrPerfCounter counter, uint64_t value) { (void)counter; (void)value; }

void sr_vblank_tick(void);
void sr_vblank_tick(void) {
    if (++s_vblanks > MAX_VBLANKS) {
        fprintf(stderr, "FAIL: a thread is still waiting\n");
        exit(1);
    }
}

/* ---- tests ---- */
static void check(int ok, const char *what) {
    if (ok) return;
    fprintf(stderr, "FAIL: %s\n", what);
    s_failures++;
}

enum { WAIT_SLEEP, WAIT_OBJECT, WAIT_TIMED_OBJECT, WAIT_DELAY };

static int s_resumed;
static int s_released;
static int s_timed_out;

static void waiter(uint32_t kind) {
    s_timed_out = 0;
    switch (kind) {
    case WAIT_SLEEP: sched_thread_sleep(); break;
    case WAIT_OBJECT: sched_block_on(TEST_OBJ); break;
    case WAIT_TIMED_OBJECT:
        s_timed_out = sched_block_on_timeout(TEST_OBJ, LONG_DELAY_US);
        break;
    default: sched_delay_current(LONG_DELAY_US); break;
    }
    s_released = sched_take_released();
    check(!sched_take_released(), "a release is reported once");
    s_resumed = 1;
}

/* Priority 16 runs before the main test thread (32), so the thread is waiting on return. */
static uint32_t start_waiter(uint32_t kind) {
    s_resumed = s_released = 0;
    uint32_t uid = sched_create_hle_thread("waiter", 16, STACK_SIZE, waiter, kind);
    sched_preempt();
    check(!s_resumed, "the thread waits");
    return uid;
}

static void test_release(uint32_t kind, const char *name) {
    uint32_t uid = start_waiter(kind);
    uint32_t vblanks = s_vblanks;
    check(sched_release_wait(uid) == 0, name);
    sched_preempt();
    check(s_resumed && s_released && !s_timed_out, name);
    check(s_vblanks == vblanks, "a released wait ends at once");
    check(sched_release_wait(uid) == ERR_NOT_WAIT, "a finished thread is not waiting");
}

static void test_normal_wakes(void) {
    uint32_t uid = start_waiter(WAIT_SLEEP);
    sched_thread_wakeup(uid);
    sched_preempt();
    check(s_resumed && !s_released, "a wakeup is not a release");

    start_waiter(WAIT_OBJECT);
    check(sched_wake(TEST_OBJ) == 1, "one thread waits on the object");
    sched_preempt();
    check(s_resumed && !s_released, "a signal is not a release");

    start_waiter(WAIT_DELAY);
    sched_delay_current(LONG_DELAY_US * 2u);
    check(s_resumed && !s_released, "a delay that ran out is not a release");
}

static int s_carried;

/* arg = what the thread does between the released delay and the check */
static void carry_waiter(uint32_t arg) {
    sched_delay_current(LONG_DELAY_US);
    if (sched_take_released()) sched_carry_release();
    if (arg) sched_delay_current(1);
    s_carried = sched_take_carried_release();
    check(!sched_take_carried_release(), "a release carries over to one wait");
    s_resumed = 1;
}

static void test_carry(uint32_t other_wait, int expected, const char *what) {
    s_resumed = s_carried = 0;
    uint32_t uid = sched_create_hle_thread("carry", 16, STACK_SIZE, carry_waiter, other_wait);
    sched_preempt();
    check(sched_release_wait(uid) == 0, what);
    sched_delay_current(1000);
    check(s_resumed && s_carried == expected, what);
}

static void main_thread(void) {
    check(sched_release_wait(0) == ERR_ILLEGAL_THID, "thread 0 cannot be released");
    check(sched_release_wait(sched_current_uid()) == ERR_ILLEGAL_THID,
          "a thread cannot release itself");
    check(sched_release_wait(0x7fffu) == ERR_UNKNOWN_THID, "unknown thread");

    test_release(WAIT_SLEEP, "release a sleeping thread");
    test_release(WAIT_OBJECT, "release an untimed wait");
    test_release(WAIT_TIMED_OBJECT, "release a timed wait");
    test_release(WAIT_DELAY, "release a delay");
    test_normal_wakes();
    test_carry(0, 1, "a released delay carries over");
    test_carry(1, 0, "another wait drops the carried release");
    s_finished = 1;
}

void dispatch(CpuState *s, uint32_t target) {
    (void)s;
    (void)target;
    main_thread();
}

int main(void) {
    static CpuState cpu;
    g_mem = (uint8_t *)calloc(1, 0x04000000u);
    if (!g_mem) return 2;
    sr_test_set_env("SR_NOVBPACE", "1");   /* virtual time: long delays take no real time */
    sched_init(&cpu);
    sched_run(0x08804000u, 0, 0, 1);
    check(s_finished, "the main test thread finished");
    if (s_failures) return 1;
    puts("release_wait_test: ok");
    return 0;
}
