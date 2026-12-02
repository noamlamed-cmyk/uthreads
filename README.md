# uthreads — User-Level Threads Library in C++

A static library that implements **preemptive user-level threads**: many threads of execution inside a single Linux process, scheduled entirely in user space. The kernel sees just one thread.

Each thread gets its own stack. The library performs context switches itself with `sigsetjmp`/`siglongjmp`, and a virtual timer (`SIGVTALRM`) preempts the running thread at the end of every quantum.

```cpp
#include "uthreads.h"

void worker() {
    printf("thread %d running\n", uthread_get_tid());
    uthread_sleep(2);                         // yield for 2 quantums
    uthread_terminate(uthread_get_tid());
}

int main() {
    uthread_init(100000);                     // quantum = 100 ms
    uthread_spawn(worker);
    uthread_spawn(worker);
    while (uthread_get_total_quantums() < 10) {}
    uthread_terminate(0);                     // ends the process
}
```

## How it works

**Thread states**

```
            spawn                    quantum expires
              │                ┌──────────────────────┐
              ▼                ▼                      │
           READY ─────────► RUNNING ──────────────────┘
             ▲   scheduled     │  │
     resume  │                 │  │ sleep(n)
             │          block  │  ▼
          BLOCKED ◄────────────┘ SLEEPING ──(n quantums)──► READY
             ▲                    │
             └──── block ─────────┴──► SLEEPING_BLOCKED (needs both wake-up and resume)
```

- **Round-robin scheduler**: a FIFO ready queue. When a quantum ends, the running thread moves to the back of the queue and the first READY thread runs next.
- **Context switch**: the current CPU context is saved with `sigsetjmp`, then the next thread's context is restored with `siglongjmp`. For a new thread, the saved stack pointer and program counter are rewritten to point at its freshly allocated stack and entry function.
- **Preemption**: `setitimer(ITIMER_VIRTUAL)` sends `SIGVTALRM` every quantum. The signal handler is the scheduler. When a thread blocks, sleeps or terminates itself, the timer is reset so the next thread gets a full quantum.
- **Critical sections**: every API call masks `SIGVTALRM` with `sigprocmask` while it changes the library's data structures, so a context switch can't happen in the middle of an update.
- **Safe self-termination**: a thread that terminates itself is still running on its own stack, so its memory is released only after the switch to the next thread.

## API

| Function | Description |
|---|---|
| `uthread_init(quantum_usecs)` | Initialize the library; the calling code becomes the main thread (tid 0) |
| `uthread_spawn(entry_point)` | Create a thread and return its id |
| `uthread_terminate(tid)` | Terminate a thread (tid 0 terminates the whole process) |
| `uthread_block(tid)` / `uthread_resume(tid)` | Block or resume a thread |
| `uthread_sleep(n)` | Put the running thread to sleep for `n` quantums |
| `uthread_get_tid()` | Return the calling thread's id |
| `uthread_get_total_quantums()` / `uthread_get_quantums(tid)` | Quantum counters |

Up to `MAX_THREAD_NUM` (100) threads, each with a `STACK_SIZE` (4 KB) stack. The smallest free id is reused.

## Build & test

Linux x86-64 only: the context switch relies on glibc's `jmp_buf` layout and pointer mangling.

```bash
make            # builds libuthreads.a
make test       # scheduling, sleep/block/resume and termination tests
make asan       # memory checks with AddressSanitizer (uses larger stacks)
```

`tests/test_fixes.cpp` is a regression test I wrote for two bugs fixed after the course: an error path that left the timer signal masked (which stopped preemption), and a leak of threads that terminate themselves.

## Project context

Operating Systems course, the Hebrew University of Jerusalem (final grade: 99). The interface (`uthreads.h`) and the `translate_address` helper were provided by the course; the implementation in `uthreads.cpp` is my own. `test1`–`test7` and the `asan_*` tests are test programs that were shared in the course.
