#ifndef JOBS_H_
#define JOBS_H_

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "packet.h"

typedef struct job {
    uint8_t hash[32];
    uint64_t end;
    uint64_t next;
    uint8_t priority;
    uint64_t seq;
    int running;
    atomic_bool found;
    uint64_t answer;
    int *fds;
    int nfds;
    struct job *next_job;
} job;

typedef struct {
    job *job;
    uint64_t from;
    uint64_t to;
} chunk;

void submit_request(int client_fd, const easy_packet *packet);

chunk take_chunk(void);

void finish_chunk(chunk c, bool hit, uint64_t answer);

#endif