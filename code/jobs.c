#include <endian.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cache.h"
#include "jobs.h"
#include "net.h"

#define CHUNK_SIZE (1u << 20)

static job *jobs = NULL;
static uint64_t next_seq = 0;
static pthread_mutex_t jobs_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t jobs_cond = PTHREAD_COND_INITIALIZER;

static bool more_urgent(const job *a, const job *b) {
    if (a->priority != b->priority) {
        return a->priority > b->priority;
    }
    return a->seq < b->seq;
}

static job *pick_job(void) {
    job *best = NULL;
    for (job *j = jobs; j != NULL; j = j->next_job) {
        if (!atomic_load(&j->found) && j->next < j->end && (best == NULL || more_urgent(j, best))) {
            best = j;
        }
    }
    return best;
}

static job *find_job(const uint8_t hash[32]) {
    for (job *j = jobs; j != NULL; j = j->next_job) {
        if (memcmp(j->hash, hash, 32) == 0) {
            return j;
        }
    }
    return NULL;
}

static void remove_job(job *target) {
    for (job **link = &jobs; *link != NULL; link = &(*link)->next_job) {
        if (*link == target) {
            *link = target->next_job;
            return;
        }
    }
}

static bool join_running_job(job *j, int client_fd, uint8_t priority) {
    int *fds = realloc(j->fds, (j->nfds + 1) * sizeof(int));
    if (fds == NULL) {
        return false;
    }
    j->fds = fds;
    j->fds[j->nfds++] = client_fd;
    if (priority > j->priority) {
        j->priority = priority;
    }
    return true;
}

static bool add_new_job(int client_fd, const easy_packet *packet) {
    job *j = calloc(1, sizeof(*j));
    int *fds = malloc(sizeof(int));
    if (j == NULL || fds == NULL) {
        free(j);
        free(fds);
        return false;
    }
    memcpy(j->hash, packet->hash, 32);
    j->next = packet->start;
    j->end = packet->end;
    j->priority = packet->priority;
    j->seq = next_seq++;
    atomic_init(&j->found, false);
    j->fds = fds;
    j->fds[0] = client_fd;
    j->nfds = 1;
    j->next_job = jobs;
    jobs = j;
    pthread_cond_broadcast(&jobs_cond);
    return true;
}

void submit_request(int client_fd, const easy_packet *packet) {
    uint64_t answer_be;
    // an empty range would never finish
    if (packet->start >= packet->end) {
        send_answer(client_fd, htobe64(0));
        return;
    }
    if (cache_lookup(packet->hash, &answer_be)) {
        send_answer(client_fd, answer_be);
        return;
    }

    pthread_mutex_lock(&jobs_lock);
    job *running = find_job(packet->hash);
    bool queued = (running != NULL && join_running_job(running, client_fd, packet->priority))
               || add_new_job(client_fd, packet);
    pthread_mutex_unlock(&jobs_lock);

    if (!queued) {
        close(client_fd);
    }
}

chunk take_chunk(void) {
    pthread_mutex_lock(&jobs_lock);
    job *j;
    while ((j = pick_job()) == NULL) {
        pthread_cond_wait(&jobs_cond, &jobs_lock);
    }
    chunk c = {
        .job = j,
        .from = j->next,
        .to = (j->end - j->next > CHUNK_SIZE) ? j->next + CHUNK_SIZE : j->end,
    };
    j->next = c.to;
    j->running++;
    pthread_mutex_unlock(&jobs_lock);
    return c;
}

static void deliver_answer(job *j) {
    uint64_t answer_be = htobe64(atomic_load(&j->found) ? j->answer : 0);
    cache_insert(j->hash, answer_be);
    for (int k = 0; k < j->nfds; k++) {
        send_answer(j->fds[k], answer_be);
    }
    free(j->fds);
    free(j);
}

void finish_chunk(chunk c, bool hit, uint64_t answer) {
    job *j = c.job;
    pthread_mutex_lock(&jobs_lock);
    if (hit) {
        j->answer = answer;
        atomic_store(&j->found, true);
    }
    j->running--;
    // last worker out sends the answer
    bool finished = (atomic_load(&j->found) || j->next >= j->end) && j->running == 0;
    if (finished) {
        remove_job(j);
    }
    pthread_mutex_unlock(&jobs_lock);

    if (finished) {
        deliver_answer(j);
    }
}
