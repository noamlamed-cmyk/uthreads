/*
 * User-Level Threads Library (uthreads)
 *
 * Preemptive round-robin scheduling of user-level threads inside a single
 * process. Each thread gets its own stack; context switches are performed with
 * sigsetjmp/siglongjmp, and preemption is driven by a virtual timer
 * (SIGVTALRM) that fires once per quantum.
 */
#include "uthreads.h"

#include <csetjmp>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <list>
#include <sys/time.h>
#include <unordered_map>
#include <vector>

#define JB_SP 6
#define JB_PC 7

typedef unsigned long address_t;

enum ThreadState { READY, RUNNING, BLOCKED, SLEEPING, SLEEPING_BLOCKED };

struct Thread {
    int tid;
    sigjmp_buf context;
    ThreadState state;
    int thread_time = 0;
    char* stack = nullptr;

    ~Thread() { free(stack); }
};

/* ---- Library state ---- */
static std::list<Thread*> ready_list;
static std::unordered_map<int, Thread*> blocked_map;
static std::unordered_map<int, int> sleeping;          // tid -> quantums left
static std::vector<Thread*> tid_lst(MAX_THREAD_NUM, nullptr);
static Thread* running = nullptr;
static Thread* pending_delete = nullptr;               // thread that terminated itself
static int thread_counter = 1;
static int total_time = 0;
static struct itimerval timer;


/* ---- Helpers ---- */

// Mask the timer signal while the library's data structures are being changed.
static void block() {
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGVTALRM);
    sigprocmask(SIG_BLOCK, &set, nullptr);
}

static void unblock() {
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGVTALRM);
    sigprocmask(SIG_UNBLOCK, &set, nullptr);
}

static int library_error(const char* msg) {
    std::cerr << "thread library error: " << msg << "\n";
    unblock();
    return -1;
}

static bool invalid_tid(int tid) {
    return tid < 0 || tid >= MAX_THREAD_NUM || tid_lst[tid] == nullptr;
}

// A thread that terminates itself is still running on its own stack, so it
// can only be freed after we have switched to another thread.
static void release_pending() {
    if (pending_delete != nullptr && pending_delete != running) {
        delete pending_delete;
        pending_delete = nullptr;
    }
}

static bool reset_timer() {
    return setitimer(ITIMER_VIRTUAL, &timer, nullptr) == 0;
}

/* A translation is required when using an address of a variable.
   Used as a black box (provided by the course). */
static address_t translate_address(address_t addr) {
    address_t ret;
    asm volatile("xor    %%fs:0x30,%0\n"
                 "rol    $0x11,%0\n"
            : "=g" (ret)
            : "0" (addr));
    return ret;
}

// Save the running thread's context and jump to the first READY thread.
static void switch_to_next() {
    int ret = sigsetjmp(running->context, 1);
    if (ret == 0) {
        if (!ready_list.empty()) {
            Thread* next = ready_list.front();
            ready_list.pop_front();
            next->state = RUNNING;
            running = next;
            siglongjmp(running->context, 1);
        }
    } else {
        release_pending();   // we are back on a live thread's stack
    }
}

// Called on every quantum (sig == SIGVTALRM) and directly by the library
// (sig == -1) when the running thread blocks, sleeps or terminates.
static void timer_handler(int sig) {
    total_time++;
    if (sig != -1) {
        release_pending();
        running->state = READY;
        ready_list.push_back(running);
    }
    running->thread_time++;

    // Wake up threads whose sleep time is over.
    auto it = sleeping.begin();
    while (it != sleeping.end()) {
        if (--it->second == 0) {
            Thread* t = tid_lst[it->first];
            if (t->state == SLEEPING) {
                t->state = READY;
                ready_list.push_back(t);
            } else if (t->state == SLEEPING_BLOCKED) {
                t->state = BLOCKED;
            }
            it = sleeping.erase(it);
        } else {
            ++it;
        }
    }
    switch_to_next();
}

static int give_tid() {
    for (int i = 0; i < MAX_THREAD_NUM; i++) {
        if (tid_lst[i] == nullptr) {
            return i;
        }
    }
    return -1;
}


/* ---- Public API (see uthreads.h) ---- */

int uthread_init(int quantum_usecs) {
    if (quantum_usecs <= 0) {
        std::cerr << "thread library error: invalid quantum_usecs\n";
        return -1;
    }

    struct sigaction sa = {};
    sa.sa_handler = &timer_handler;
    sigemptyset(&sa.sa_mask);
    sigaddset(&sa.sa_mask, SIGVTALRM);
    if (sigaction(SIGVTALRM, &sa, nullptr) < 0) {
        std::cerr << "thread library error: sigaction failed\n";
        return -1;
    }

    // Fire after one quantum, then every quantum.
    timer.it_value.tv_sec = quantum_usecs / 1000000;
    timer.it_value.tv_usec = quantum_usecs % 1000000;
    timer.it_interval = timer.it_value;
    if (!reset_timer()) {
        std::cerr << "thread library error: set timer failed\n";
        return -1;
    }

    // The main thread uses the process's regular stack and PC.
    Thread* main_thread = new Thread;
    main_thread->tid = 0;
    main_thread->state = RUNNING;
    running = main_thread;
    tid_lst[0] = main_thread;
    sigsetjmp(main_thread->context, 1);
    sigemptyset(&main_thread->context->__saved_mask);
    return 0;
}

int uthread_spawn(thread_entry_point entry_point) {
    block();
    release_pending();
    if (entry_point == nullptr) {
        return library_error("entry point is null");
    }
    if (thread_counter >= MAX_THREAD_NUM) {
        return library_error("exceeded the maximum number of threads");
    }
    char* stack = static_cast<char*>(malloc(STACK_SIZE));
    if (stack == nullptr) {
        return library_error("failed to allocate a stack");
    }

    Thread* thread = new Thread;
    thread->tid = give_tid();
    thread->state = READY;
    thread->stack = stack;
    tid_lst[thread->tid] = thread;
    thread_counter++;

    // Point the saved context at the new stack and the entry function.
    address_t sp = (address_t) thread->stack + STACK_SIZE - sizeof(address_t);
    address_t pc = (address_t) entry_point;
    sigsetjmp(thread->context, 1);
    (thread->context->__jmpbuf)[JB_SP] = translate_address(sp);
    (thread->context->__jmpbuf)[JB_PC] = translate_address(pc);
    sigemptyset(&thread->context->__saved_mask);

    ready_list.push_back(thread);
    unblock();
    return thread->tid;
}

int uthread_terminate(int tid) {
    block();
    release_pending();
    if (invalid_tid(tid)) {
        return library_error("no thread with this id");
    }

    if (tid == 0) {   // terminating the main thread ends the process
        for (int i = 0; i < MAX_THREAD_NUM; i++) {
            if (tid_lst[i] != nullptr && tid_lst[i] != running) {
                delete tid_lst[i];
            }
            tid_lst[i] = nullptr;
        }
        delete pending_delete;
        exit(0);
    }

    Thread* thread = tid_lst[tid];
    tid_lst[tid] = nullptr;
    thread_counter--;
    sleeping.erase(tid);
    blocked_map.erase(tid);

    if (thread->state == RUNNING) {
        // Freed by the next thread that runs (we are still on its stack).
        pending_delete = thread;
        if (!reset_timer()) {
            return library_error("set timer failed");
        }
        timer_handler(-1);   // does not return
    }

    if (thread->state == READY) {
        ready_list.remove(thread);
    }
    delete thread;
    unblock();
    return 0;
}

int uthread_block(int tid) {
    block();
    release_pending();
    if (invalid_tid(tid)) {
        return library_error("no thread with this id");
    }
    if (tid == 0) {
        return library_error("the main thread cannot be blocked");
    }

    Thread* thread = tid_lst[tid];
    blocked_map[tid] = thread;
    if (thread->state == RUNNING) {
        if (!reset_timer()) {
            return library_error("set timer failed");
        }
        thread->state = BLOCKED;
        timer_handler(-1);
    } else if (thread->state == SLEEPING) {
        thread->state = SLEEPING_BLOCKED;
    } else if (thread->state == READY) {
        thread->state = BLOCKED;
        ready_list.remove(thread);
    }
    unblock();
    return 0;
}

int uthread_resume(int tid) {
    block();
    release_pending();
    if (invalid_tid(tid)) {
        return library_error("no thread with this id");
    }

    Thread* thread = tid_lst[tid];
    if (thread->state == BLOCKED) {
        thread->state = READY;
        ready_list.push_back(thread);
        blocked_map.erase(tid);
    } else if (thread->state == SLEEPING_BLOCKED) {
        thread->state = SLEEPING;
        blocked_map.erase(tid);
    }
    unblock();
    return 0;
}

int uthread_sleep(int num_quantums) {
    block();
    release_pending();
    if (running->tid == 0) {
        return library_error("the main thread cannot sleep");
    }

    running->state = SLEEPING;
    // +1 because the quantum that starts right now is not counted.
    sleeping[running->tid] = num_quantums + 1;
    if (!reset_timer()) {
        return library_error("set timer failed");
    }
    timer_handler(-1);
    unblock();
    return 0;
}

int uthread_get_tid() {
    return running->tid;
}

int uthread_get_total_quantums() {
    return total_time + 1;
}

int uthread_get_quantums(int tid) {
    block();
    if (invalid_tid(tid)) {
        return library_error("no thread with this id");
    }
    int quantums = tid_lst[tid]->thread_time;
    if (running->tid == tid) {
        quantums++;   // include the current quantum
    }
    unblock();
    return quantums;
}
