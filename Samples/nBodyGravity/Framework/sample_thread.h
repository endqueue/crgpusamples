//
// Threads for the samples that record on threads of their own
// (Multithreading, nBodyGravity): a thread, a mutex, a counting semaphore,
// an atomic int and a clock, each the one a sample needs and no more, as
// Microsoft's samples take Win32's (CreateThread, CreateEvent,
// InterlockedExchange). The platform's own underneath: POSIX threads on
// Apple platforms, Linux and Android, Win32's on Windows (sample_thread.c).
// No SDL, so a host that links none (an app) runs them too.
//
// Part of the framework: one source in crgpusamples/Framework/, copied into
// each sample; never edit a copy.
//

#ifndef SAMPLE_THREAD_H
#define SAMPLE_THREAD_H

#include <stdbool.h>
#include <stdint.h>

typedef struct sample_thread sample_thread;
typedef struct sample_mutex sample_mutex;
typedef struct sample_semaphore sample_semaphore;

// What a thread runs; its return value is what sample_thread_wait gives.
typedef int (*sample_thread_fn)(void *user);

// Starts `fn(user)` on a new thread; `name` is for debuggers (borrowed for
// the call). NULL on failure (sample_thread_error says why).
sample_thread *sample_thread_create(sample_thread_fn fn, const char *name, void *user);
// Waits for the thread to return, writes its return value to *out_status
// unless NULL, and frees it; takes NULL.
void sample_thread_wait(sample_thread *thread, int *out_status);

// A mutex; NULL on failure.
sample_mutex *sample_mutex_create(void);
void sample_mutex_lock(sample_mutex *mutex);
void sample_mutex_unlock(sample_mutex *mutex);
// Takes NULL.
void sample_mutex_destroy(sample_mutex *mutex);

// A counting semaphore starting at `initial`; NULL on failure.
sample_semaphore *sample_semaphore_create(uint32_t initial);
// Waits until the count is above 0, then takes one.
void sample_semaphore_wait(sample_semaphore *semaphore);
// Adds one, waking a waiter.
void sample_semaphore_signal(sample_semaphore *semaphore);
// Takes NULL.
void sample_semaphore_destroy(sample_semaphore *semaphore);

// An int read and written whole by several threads, each access a full
// barrier. Frozen.
typedef struct sample_atomic_int {
	int value;
} sample_atomic_int;

int sample_atomic_get(sample_atomic_int *atomic);
void sample_atomic_set(sample_atomic_int *atomic, int value);

// The last thread call's failure, in words (static, for a print).
const char *sample_thread_error(void);

// A monotonic clock, in nanoseconds from an unspecified start.
uint64_t sample_ticks_ns(void);

#endif
