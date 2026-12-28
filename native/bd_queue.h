// A bounded queue of events with payloads, from OS callbacks to one Blood thread.
#pragma once
#include "bd.h"
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
typedef SRWLOCK BdLock;
typedef CONDITION_VARIABLE BdCond;
#define BD_LOCK_INIT SRWLOCK_INIT
#define BD_COND_INIT CONDITION_VARIABLE_INIT
#define bd_lock(l) AcquireSRWLockExclusive(l)
#define bd_unlock(l) ReleaseSRWLockExclusive(l)
#define bd_signal(c) WakeConditionVariable(c)
static inline int bd_cond_wait(BdCond *c, BdLock *l, uint32_t ms) { return SleepConditionVariableSRW(c, l, ms, 0) != 0; }
#else
#include <errno.h>
#include <pthread.h>
#include <time.h>
typedef pthread_mutex_t BdLock;
typedef pthread_cond_t BdCond;
#define BD_LOCK_INIT PTHREAD_MUTEX_INITIALIZER
#define BD_COND_INIT PTHREAD_COND_INITIALIZER
#define bd_lock(l) pthread_mutex_lock(l)
#define bd_unlock(l) pthread_mutex_unlock(l)
#define bd_signal(c) pthread_cond_signal(c)
static inline int bd_cond_wait(BdCond *c, BdLock *l, uint32_t ms) {
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000};
    return pthread_cond_timedwait_relative_np(c, l, &t) != ETIMEDOUT;
}
#endif

#define BD_QUEUE_MAX 512

typedef struct {
    BdEvent ev;
    uint8_t *data;
} BdItem;

typedef struct {
    BdLock lock;
    BdCond ready;
    BdItem items[BD_QUEUE_MAX];
    uint32_t head, count;
    uint32_t videos; // video frames waiting, so that capture can skip rather than queue
    BdItem current;  // what the reader got from its last wait; only the reader touches it
} BdQueue;

#define BD_QUEUE_INIT {.lock = BD_LOCK_INIT, .ready = BD_COND_INIT}

// Takes ownership of `data` (malloc). A full queue drops the event: nobody is reading.
static inline void bd_push_owned(BdQueue *q, BdEvent ev, uint8_t *data) {
    bd_lock(&q->lock);
    // Pointer moves replace each other: only the latest position matters.
    if (ev.kind == BD_MOVE && q->count) {
        BdItem *last = &q->items[(q->head + q->count - 1) % BD_QUEUE_MAX];
        if (last->ev.kind == BD_MOVE) {
            last->ev = ev;
            bd_unlock(&q->lock);
            return;
        }
    }
    if (q->count == BD_QUEUE_MAX) {
        bd_unlock(&q->lock);
        free(data);
        return;
    }
    BdItem *it = &q->items[(q->head + q->count++) % BD_QUEUE_MAX];
    it->ev = ev;
    it->data = data;
    if (ev.kind == BD_VIDEO) q->videos++;
    bd_signal(&q->ready);
    bd_unlock(&q->lock);
}

static inline void bd_push(BdQueue *q, BdEvent ev, const void *data, size_t len) {
    uint8_t *copy = NULL;
    if (len) {
        copy = malloc(len);
        if (!copy) return;
        memcpy(copy, data, len);
    }
    ev.len = (uint32_t)len;
    bd_push_owned(q, ev, copy);
}

static inline int32_t bd_queue_wait(BdQueue *q, BdEvent *ev, uint32_t timeout_ms) {
    free(q->current.data);
    q->current.data = NULL;
    bd_lock(&q->lock);
    while (!q->count) {
        if (!timeout_ms || !bd_cond_wait(&q->ready, &q->lock, timeout_ms)) {
            if (q->count) break;
            bd_unlock(&q->lock);
            return 0;
        }
    }
    q->current = q->items[q->head];
    q->items[q->head].data = NULL;
    q->head = (q->head + 1) % BD_QUEUE_MAX;
    q->count--;
    if (q->current.ev.kind == BD_VIDEO) q->videos--;
    bd_unlock(&q->lock);
    *ev = q->current.ev;
    return 1;
}

static inline void bd_queue_take(BdQueue *q, uint8_t *buf, size_t len) {
    if (q->current.data) memcpy(buf, q->current.data, len < q->current.ev.len ? len : q->current.ev.len);
}

static inline uint32_t bd_queue_videos(BdQueue *q) {
    bd_lock(&q->lock);
    uint32_t n = q->videos;
    bd_unlock(&q->lock);
    return n;
}

static inline void bd_queue_clear(BdQueue *q) {
    bd_lock(&q->lock);
    while (q->count) {
        free(q->items[q->head].data);
        q->items[q->head].data = NULL;
        q->head = (q->head + 1) % BD_QUEUE_MAX;
        q->count--;
    }
    q->videos = 0;
    bd_unlock(&q->lock);
}

extern BdQueue bd_queues[BD_SIDES];
