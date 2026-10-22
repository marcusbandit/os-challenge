#include <pthread.h>
#include <string.h>

#include "cache.h"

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

bool cache_lookup(const uint8_t hash[32], uint64_t *answer_be) {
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

void cache_insert(const uint8_t hash[32], uint64_t answer_be) {
    unsigned slot = cache_slot(hash);
    pthread_mutex_lock(&cache_lock);
    answer_cache[slot].used = true;
    memcpy(answer_cache[slot].hash, hash, 32);
    answer_cache[slot].answer_be = answer_be;
    pthread_mutex_unlock(&cache_lock);
}
