// Regression tests for:
//  1. error paths must not leave the timer signal blocked (preemption keeps working)
//  2. threads that terminate themselves must be freed (no leaks, checked with ASan)
#include "uthreads.h"
#include <cstdio>
#include <cstdlib>

static volatile int finished = 0;

static void self_terminating() {
    finished++;
    uthread_terminate(uthread_get_tid());
}

static void spin_forever() {
    for (;;) {}
}

int main() {
    if (uthread_init(1000) != 0) return 1;

    // 1. An invalid call must fail and keep preemption alive.
    if (uthread_block(0) != -1) { printf("FAIL: blocking main should fail\n"); return 1; }
    int spinner = uthread_spawn(spin_forever);
    int start = uthread_get_total_quantums();
    while (uthread_get_total_quantums() < start + 5) {}   // needs working preemption
    uthread_terminate(spinner);

    // 2. Many threads that terminate themselves.
    for (int round = 0; round < 50; round++) {
        for (int i = 0; i < 10; i++) uthread_spawn(self_terminating);
        while (finished < (round + 1) * 10) {}
    }
    printf("PASS: %d threads terminated themselves\n", finished);
    uthread_terminate(0);
}
