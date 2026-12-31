/* pool.h - small pthread pool implementing FbThreads for the tests (MIT License) */
#ifndef FB_TEST_POOL_H
#define FB_TEST_POOL_H
#include "engine.h"
#include <pthread.h>
#include <stdlib.h>

typedef struct Pool {
    FbThreads api;
    pthread_t t[64];
    pthread_mutex_t m;
    pthread_cond_t go, done;
    FbTask fn;
    void *arg;
    int count, next, busy, gen, quit, ids;
} Pool;

static void *pool_main(void *p) {
    Pool *q = p;
    int seen = 0;
    pthread_mutex_lock(&q->m);
    int id = ++q->ids;
    for (;;) {
        while (!q->quit && q->gen == seen) pthread_cond_wait(&q->go, &q->m);
        if (q->quit) break;
        seen = q->gen;
        pthread_mutex_unlock(&q->m);
        for (int i; (i = __atomic_fetch_add(&q->next, 1, __ATOMIC_RELAXED)) < q->count;) q->fn(q->arg, i, id);
        pthread_mutex_lock(&q->m);
        if (--q->busy == 0) pthread_cond_signal(&q->done);
    }
    pthread_mutex_unlock(&q->m);
    return NULL;
}

static void pool_run(FbThreads *self, FbTask fn, void *arg, int count) {
    Pool *q = (Pool *)self;
    if (count <= 0) return;
    pthread_mutex_lock(&q->m);
    q->fn = fn; q->arg = arg; q->count = count; q->next = 0;
    q->busy = q->api.max_threads - 1;
    ++q->gen;
    pthread_cond_broadcast(&q->go);
    pthread_mutex_unlock(&q->m);
    for (int i; (i = __atomic_fetch_add(&q->next, 1, __ATOMIC_RELAXED)) < count;) fn(arg, i, 0);
    pthread_mutex_lock(&q->m);
    while (q->busy) pthread_cond_wait(&q->done, &q->m);
    pthread_mutex_unlock(&q->m);
}

static Pool *pool_create(int n) {
    Pool *q = calloc(1, sizeof *q);
    q->api.max_threads = n < 1 ? 1 : (n > 64 ? 64 : n);
    q->api.run = pool_run;
    pthread_mutex_init(&q->m, NULL);
    pthread_cond_init(&q->go, NULL);
    pthread_cond_init(&q->done, NULL);
    for (int i = 1; i < q->api.max_threads; ++i) pthread_create(&q->t[i], NULL, pool_main, q);
    return q;
}

static void pool_free(Pool *q) {
    pthread_mutex_lock(&q->m);
    q->quit = 1;
    pthread_cond_broadcast(&q->go);
    pthread_mutex_unlock(&q->m);
    for (int i = 1; i < q->api.max_threads; ++i) pthread_join(q->t[i], NULL);
    free(q);
}
#endif
