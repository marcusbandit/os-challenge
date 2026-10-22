#define _GNU_SOURCE
#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/resource.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#define LONESHA256_IMPLEMENTATION
#include "lonesha256.h"
#include "packet.h"
#include "sample_packet_provider.h"

#define REQUEST_BYTES 49
#define CACHE_SIZE 65536
#define CHUNK_SIZE (1u << 20)

typedef struct {
    bool used;
    uint8_t hash[32];
    uint64_t answer_be;
} cache_entry;

static cache_entry answer_cache[CACHE_SIZE];
static pthread_mutex_t cache_lock = PTHREAD_MUTEX_INITIALIZER;

static unsigned cache_slot(const uint8_t *hash) {
    uint32_t key;
    memcpy(&key, hash, sizeof(key));
    return key % CACHE_SIZE;
}

static bool cache_lookup(const uint8_t *hash, uint64_t *answer_be) {
    unsigned slot = cache_slot(hash);
    bool hit = false;
    pthread_mutex_lock(&cache_lock);
    if (answer_cache[slot].used && memcmp(answer_cache[slot].hash, hash, 32) == 0) {
        *answer_be = answer_cache[slot].answer_be;
        hit = true;
    }
    pthread_mutex_unlock(&cache_lock);
    return hit;
}

static void cache_insert(const uint8_t *hash, uint64_t answer_be) {
    unsigned slot = cache_slot(hash);
    pthread_mutex_lock(&cache_lock);
    answer_cache[slot].used = true;
    memcpy(answer_cache[slot].hash, hash, 32);
    answer_cache[slot].answer_be = answer_be;
    pthread_mutex_unlock(&cache_lock);
}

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

static job *jobs = NULL;
static uint64_t next_seq = 0;
static pthread_mutex_t jobs_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t jobs_cond = PTHREAD_COND_INITIALIZER;

static void send_answer(int fd, uint64_t answer_be) {
    // client might be gone already, don't die on SIGPIPE
    if (send(fd, &answer_be, sizeof(answer_be), MSG_NOSIGNAL) < 0) {
        perror("send");
    }
    close(fd);
}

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

static void remove_job(job *target) {
    for (job **link = &jobs; *link != NULL; link = &(*link)->next_job) {
        if (*link == target) {
            *link = target->next_job;
            return;
        }
    }
}

static void *worker(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&jobs_lock);
        job *j;
        while ((j = pick_job()) == NULL) {
            pthread_cond_wait(&jobs_cond, &jobs_lock);
        }
        uint64_t from = j->next;
        uint64_t to = (j->end - from > CHUNK_SIZE) ? from + CHUNK_SIZE : j->end;
        j->next = to;
        j->running++;
        pthread_mutex_unlock(&jobs_lock);

        bool hit = false;
        uint64_t answer = 0;
        for (uint64_t i = from; i < to; i++) {
            // someone else may have found it already
            if ((i & 1023) == 0 && atomic_load_explicit(&j->found, memory_order_relaxed)) {
                break;
            }
            uint8_t brute_hash[32];
            uint64_t candidate_le = htole64(i);
            lonesha256(brute_hash, (const unsigned char *)&candidate_le, sizeof(candidate_le));
            if (memcmp(brute_hash, j->hash, sizeof(brute_hash)) == 0) {
                hit = true;
                answer = i;
                break;
            }
        }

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
            uint64_t answer_be = htobe64(atomic_load(&j->found) ? j->answer : 0);
            cache_insert(j->hash, answer_be);
            for (int k = 0; k < j->nfds; k++) {
                send_answer(j->fds[k], answer_be);
            }
            free(j->fds);
            free(j);
        }
    }
    return NULL;
}

static void submit_request(int client_fd, const easy_packet *packet) {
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
    for (job *j = jobs; j != NULL; j = j->next_job) {
        if (memcmp(j->hash, packet->hash, 32) == 0) {
            int *fds = realloc(j->fds, (j->nfds + 1) * sizeof(int));
            if (fds == NULL) {
                break;
            }
            j->fds = fds;
            j->fds[j->nfds++] = client_fd;
            if (packet->priority > j->priority) {
                j->priority = packet->priority;
            }
            pthread_mutex_unlock(&jobs_lock);
            return;
        }
    }

    job *j = calloc(1, sizeof(*j));
    int *fds = malloc(sizeof(int));
    if (j == NULL || fds == NULL) {
        pthread_mutex_unlock(&jobs_lock);
        free(j);
        free(fds);
        close(client_fd);
        return;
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
    pthread_mutex_unlock(&jobs_lock);
}

int main(int argc, char *argv[]) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <port>\n", argv[0]);
        return 1;
    }
    int port = atoi(argv[1]);
    if (port <= 0 || port > 65535) {
        fprintf(stderr, "invalid port: %s\n", argv[1]);
        return 1;
    }

    // one open socket per waiting client, so 1024 isn't enough
    struct rlimit files;
    if (getrlimit(RLIMIT_NOFILE, &files) == 0 && files.rlim_cur < files.rlim_max) {
        files.rlim_cur = files.rlim_max;
        if (setrlimit(RLIMIT_NOFILE, &files) != 0) {
            perror("setrlimit");
        }
    }

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);

    // if file descriptor is negative, socket creation failed somehow.
    if (server_fd < 0) {
        perror("socket");
        return 1;
    }

    int reuse = 1;
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
        perror("setsockopt");
    }

    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        perror("bind");
        close(server_fd);
        return 1;
    }

    if (listen(server_fd, 500) < 0) {
        perror("listen");
        close(server_fd);
        return 1;
    }

    cpu_set_t allowed;
    int cpus = 1;
    if (sched_getaffinity(0, sizeof(allowed), &allowed) == 0) {
        cpus = CPU_COUNT(&allowed);
    }
    for (int k = 0; k < cpus; k++) {
        pthread_t thread;
        if (pthread_create(&thread, NULL, worker, NULL) != 0) {
            perror("pthread_create");
            return 1;
        }
        pthread_detach(thread);
    }

    while (1 == 1) {
        int client_fd = accept(server_fd, NULL, NULL);
        if (client_fd < 0) {
            perror("accept");
            continue;
        }

        uint8_t request_packet[REQUEST_BYTES];
        ssize_t n = recv(client_fd, request_packet, sizeof(request_packet), MSG_WAITALL);
        if (n != REQUEST_BYTES) {
            if (n < 0) {
                perror("recv");
            } else {
                fprintf(stderr, "recv: got %zd bytes, expected %d\n", n, REQUEST_BYTES);
            }
            close(client_fd);
            continue;
        }

        easy_packet *packet = easy_packet_create(request_packet);
        if (packet == NULL) {
            close(client_fd);
            continue;
        }
        submit_request(client_fd, packet);
        free(packet);
    }
    close(server_fd);

    return 0;
}
