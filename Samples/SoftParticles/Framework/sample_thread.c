//
// Threads for the samples: see sample_thread.h. POSIX threads where the
// platform has them, Win32's on Windows (written against Microsoft's
// documentation; not verified yet: the Windows pass at the user's call).
// One source in crgpusamples/Framework/, copied into each sample; never
// edit a copy.
//

#if !defined(_WIN32)
// clock_gettime and the POSIX threads under C17 with no extensions.
#define _POSIX_C_SOURCE 200809L
#endif

#include "sample_thread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#include <process.h>
#include <windows.h>

struct sample_thread {
	HANDLE handle;
	sample_thread_fn fn;
	void *user;
	int status;
};

struct sample_mutex {
	SRWLOCK lock;
};

struct sample_semaphore {
	HANDLE handle;
};

static char thread_error[128];

static void set_error(const char *what) {
	const DWORD code = GetLastError();
	snprintf(thread_error, sizeof(thread_error), "%s failed (Win32 error %lu)", what, (unsigned long) code);
}

static unsigned __stdcall thread_main(void *user) {
	sample_thread *thread = (sample_thread *) user;
	thread->status        = thread->fn(thread->user);
	return 0;
}

sample_thread *sample_thread_create(sample_thread_fn fn, const char *name, void *user) {
	(void) name;
	sample_thread *thread = (sample_thread *) calloc(1, sizeof(sample_thread));
	if (!thread) {
		snprintf(thread_error, sizeof(thread_error), "out of memory");
		return NULL;
	}
	thread->fn     = fn;
	thread->user   = user;
	thread->handle = (HANDLE) _beginthreadex(NULL, 0, thread_main, thread, 0, NULL);
	if (!thread->handle) {
		set_error("_beginthreadex");
		free(thread);
		return NULL;
	}
	return thread;
}

void sample_thread_wait(sample_thread *thread, int *out_status) {
	if (!thread)
		return;
	WaitForSingleObject(thread->handle, INFINITE);
	CloseHandle(thread->handle);
	if (out_status)
		*out_status = thread->status;
	free(thread);
}

sample_mutex *sample_mutex_create(void) {
	sample_mutex *mutex = (sample_mutex *) calloc(1, sizeof(sample_mutex));
	if (!mutex) {
		snprintf(thread_error, sizeof(thread_error), "out of memory");
		return NULL;
	}
	InitializeSRWLock(&mutex->lock);
	return mutex;
}

void sample_mutex_lock(sample_mutex *mutex) { AcquireSRWLockExclusive(&mutex->lock); }
void sample_mutex_unlock(sample_mutex *mutex) { ReleaseSRWLockExclusive(&mutex->lock); }
void sample_mutex_destroy(sample_mutex *mutex) { free(mutex); }

sample_semaphore *sample_semaphore_create(uint32_t initial) {
	sample_semaphore *semaphore = (sample_semaphore *) calloc(1, sizeof(sample_semaphore));
	if (!semaphore) {
		snprintf(thread_error, sizeof(thread_error), "out of memory");
		return NULL;
	}
	semaphore->handle = CreateSemaphoreW(NULL, (LONG) initial, LONG_MAX, NULL);
	if (!semaphore->handle) {
		set_error("CreateSemaphoreW");
		free(semaphore);
		return NULL;
	}
	return semaphore;
}

void sample_semaphore_wait(sample_semaphore *semaphore) { WaitForSingleObject(semaphore->handle, INFINITE); }
void sample_semaphore_signal(sample_semaphore *semaphore) { ReleaseSemaphore(semaphore->handle, 1, NULL); }

void sample_semaphore_destroy(sample_semaphore *semaphore) {
	if (!semaphore)
		return;
	CloseHandle(semaphore->handle);
	free(semaphore);
}

// Interlocked calls are full barriers.
int sample_atomic_get(sample_atomic_int *atomic) { return (int) InterlockedCompareExchange((volatile LONG *) &atomic->value, 0, 0); }
void sample_atomic_set(sample_atomic_int *atomic, int value) { InterlockedExchange((volatile LONG *) &atomic->value, (LONG) value); }

uint64_t sample_ticks_ns(void) {
	LARGE_INTEGER frequency;
	LARGE_INTEGER counter;
	QueryPerformanceFrequency(&frequency);
	QueryPerformanceCounter(&counter);
	const uint64_t seconds = (uint64_t) counter.QuadPart / (uint64_t) frequency.QuadPart;
	const uint64_t rest    = (uint64_t) counter.QuadPart % (uint64_t) frequency.QuadPart;
	return seconds * 1000000000ull + rest * 1000000000ull / (uint64_t) frequency.QuadPart;
}

#else

#include <errno.h>
#include <pthread.h>
#include <time.h>

struct sample_thread {
	pthread_t handle;
	sample_thread_fn fn;
	void *user;
	int status;
};

struct sample_mutex {
	pthread_mutex_t lock;
};

// A counting semaphore over a mutex and a condition: POSIX's unnamed
// semaphores are deprecated on Apple platforms.
struct sample_semaphore {
	pthread_mutex_t lock;
	pthread_cond_t changed;
	uint32_t count;
};

static char thread_error[128];

static void set_error(const char *what, int code) { snprintf(thread_error, sizeof(thread_error), "%s: %s", what, strerror(code)); }

static void *thread_main(void *user) {
	sample_thread *thread = (sample_thread *) user;
	thread->status        = thread->fn(thread->user);
	return NULL;
}

sample_thread *sample_thread_create(sample_thread_fn fn, const char *name, void *user) {
	(void) name;
	sample_thread *thread = (sample_thread *) calloc(1, sizeof(sample_thread));
	if (!thread) {
		set_error("sample_thread_create", ENOMEM);
		return NULL;
	}
	thread->fn       = fn;
	thread->user     = user;
	const int result = pthread_create(&thread->handle, NULL, thread_main, thread);
	if (result != 0) {
		set_error("pthread_create", result);
		free(thread);
		return NULL;
	}
	return thread;
}

void sample_thread_wait(sample_thread *thread, int *out_status) {
	if (!thread)
		return;
	pthread_join(thread->handle, NULL);
	if (out_status)
		*out_status = thread->status;
	free(thread);
}

sample_mutex *sample_mutex_create(void) {
	sample_mutex *mutex = (sample_mutex *) calloc(1, sizeof(sample_mutex));
	if (!mutex) {
		set_error("sample_mutex_create", ENOMEM);
		return NULL;
	}
	const int result = pthread_mutex_init(&mutex->lock, NULL);
	if (result != 0) {
		set_error("pthread_mutex_init", result);
		free(mutex);
		return NULL;
	}
	return mutex;
}

void sample_mutex_lock(sample_mutex *mutex) { pthread_mutex_lock(&mutex->lock); }
void sample_mutex_unlock(sample_mutex *mutex) { pthread_mutex_unlock(&mutex->lock); }

void sample_mutex_destroy(sample_mutex *mutex) {
	if (!mutex)
		return;
	pthread_mutex_destroy(&mutex->lock);
	free(mutex);
}

sample_semaphore *sample_semaphore_create(uint32_t initial) {
	sample_semaphore *semaphore = (sample_semaphore *) calloc(1, sizeof(sample_semaphore));
	if (!semaphore) {
		set_error("sample_semaphore_create", ENOMEM);
		return NULL;
	}
	int result = pthread_mutex_init(&semaphore->lock, NULL);
	if (result != 0) {
		set_error("pthread_mutex_init", result);
		free(semaphore);
		return NULL;
	}
	result = pthread_cond_init(&semaphore->changed, NULL);
	if (result != 0) {
		set_error("pthread_cond_init", result);
		pthread_mutex_destroy(&semaphore->lock);
		free(semaphore);
		return NULL;
	}
	semaphore->count = initial;
	return semaphore;
}

void sample_semaphore_wait(sample_semaphore *semaphore) {
	pthread_mutex_lock(&semaphore->lock);
	while (semaphore->count == 0)
		pthread_cond_wait(&semaphore->changed, &semaphore->lock);
	semaphore->count -= 1;
	pthread_mutex_unlock(&semaphore->lock);
}

void sample_semaphore_signal(sample_semaphore *semaphore) {
	pthread_mutex_lock(&semaphore->lock);
	semaphore->count += 1;
	pthread_cond_signal(&semaphore->changed);
	pthread_mutex_unlock(&semaphore->lock);
}

void sample_semaphore_destroy(sample_semaphore *semaphore) {
	if (!semaphore)
		return;
	pthread_cond_destroy(&semaphore->changed);
	pthread_mutex_destroy(&semaphore->lock);
	free(semaphore);
}

// Sequentially consistent: a full barrier, as SDL's atomics are.
int sample_atomic_get(sample_atomic_int *atomic) { return __atomic_load_n(&atomic->value, __ATOMIC_SEQ_CST); }
void sample_atomic_set(sample_atomic_int *atomic, int value) { __atomic_store_n(&atomic->value, value, __ATOMIC_SEQ_CST); }

uint64_t sample_ticks_ns(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint64_t) now.tv_sec * 1000000000ull + (uint64_t) now.tv_nsec;
}

#endif

const char *sample_thread_error(void) { return thread_error[0] ? thread_error : "unknown"; }
