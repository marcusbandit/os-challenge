#define _GNU_SOURCE
#include <endian.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>

#define LONESHA256_IMPLEMENTATION
#include "lonesha256.h"
#include "jobs.h"
#include "workers.h"

static bool search_chunk(chunk c, uint64_t *answer) {
    for (uint64_t i = c.from; i < c.to; i++) {
        // someone else may have found it already
        if ((i & 1023) == 0 && atomic_load_explicit(&c.job->found, memory_order_relaxed)) {
            return false;
        }
        uint8_t brute_hash[32];
        uint64_t candidate_le = htole64(i);
        lonesha256(brute_hash, (const unsigned char *)&candidate_le, sizeof(candidate_le));
        if (memcmp(brute_hash, c.job->hash, sizeof(brute_hash)) == 0) {
            *answer = i;
            return true;
        }
    }
    return false;
}

static void *worker(void *arg) {
    (void)arg;
    for (;;) {
        chunk c = take_chunk();
        uint64_t answer = 0;
        bool hit = search_chunk(c, &answer);
        finish_chunk(c, hit, answer);
    }
    return NULL;
}

int start_workers(void) {
    cpu_set_t allowed;
    int cpus = 1;
    if (sched_getaffinity(0, sizeof(allowed), &allowed) == 0) {
        cpus = CPU_COUNT(&allowed);
    }
    for (int k = 0; k < cpus; k++) {
        pthread_t thread;
        if (pthread_create(&thread, NULL, worker, NULL) != 0) {
            perror("pthread_create");
            return -1;
        }
        pthread_detach(thread);
    }
    return 0;
}
