#ifndef CACHE_H_
#define CACHE_H_

#include <stdbool.h>
#include <stdint.h>

bool cache_lookup(const uint8_t hash[32], uint64_t *answer_be);

void cache_insert(const uint8_t hash[32], uint64_t answer_be);

#endif