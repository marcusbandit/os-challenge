#include <inttypes.h>
#include <pthread.h>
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

uint64_t reverse_hashing_function(easy_packet *easy_packet) {
    bool found = false;
    uint64_t answer = 0;

    for (uint64_t i = easy_packet->start; i < easy_packet->end; i++) {
        uint8_t brute_hash[32];

        uint64_t candidate_le = htole64(i);
        lonesha256(brute_hash, (const unsigned char *)&candidate_le, sizeof(candidate_le));
        if (memcmp(brute_hash, easy_packet->hash, sizeof(brute_hash)) == 0) {
            answer = i;
            found = true;
            break;
        }
    }

    uint64_t answer_be;
    if (!found) {
        answer_be = htobe64(0); // submit a guess of 0 since we failed.
    } else {
        answer_be = htobe64(answer);
    }
    return answer_be;
}

static void *handle_client(void *arg) {
    int client_fd = (int)(intptr_t)arg;
    uint8_t request_packet[REQUEST_BYTES];

    ssize_t n = recv(client_fd, request_packet, sizeof(request_packet), MSG_WAITALL);
    if (n != REQUEST_BYTES) {
        if (n < 0) {
            perror("recv");
        } else {
            fprintf(stderr, "recv: got %zd bytes, expected %d\n", n, REQUEST_BYTES);
        }
        close(client_fd);
        return NULL;
    }

    easy_packet *packet = easy_packet_create(request_packet);
    if (packet == NULL) {
        close(client_fd);
        return NULL;
    }

    uint64_t answer_be;
    if (!cache_lookup(packet->hash, &answer_be)) {
        answer_be = reverse_hashing_function(packet);
        cache_insert(packet->hash, answer_be);
    }
    free(packet);

    // client might be gone already, don't die on SIGPIPE
    if (send(client_fd, &answer_be, sizeof(answer_be), MSG_NOSIGNAL) < 0) {
        perror("send");
    }
    close(client_fd);
    return NULL;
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

    while (1 == 1) {
        int client_fd = accept(server_fd, NULL, NULL);
        if (client_fd < 0) {
            perror("accept");
            continue;
        }

        pthread_t thread;
        if (pthread_create(&thread, NULL, handle_client, (void *)(intptr_t)client_fd) != 0) {
            perror("pthread_create");
            close(client_fd);
            continue;
        }
        pthread_detach(thread);
    }
    close(server_fd);

    return 0;
}