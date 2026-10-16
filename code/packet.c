/*
 * packet.c
 *
 *  Created on: 24 Sept 2026
 *      Author: jnord
 */
#include "packet.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

easy_packet *easy_packet_create(uint8_t *_packet) {
    easy_packet *packet = malloc(sizeof(*packet));
    if (packet == NULL) {
        return NULL;
    }

    uint8_t hash[32];
    uint64_t start;
    uint64_t end;
    uint8_t priority;
        //htole64(be64toh(big));
    memcpy(hash, _packet, 32);
    memcpy(&start, _packet + 32, 8);
    memcpy(&end, _packet + 40, 8);
    memcpy(&priority, _packet + 48, 1);

    start = htole64(be64toh(start));
    end = htole64(be64toh(end));
    memcpy(packet->hash, &hash, sizeof(hash));
    packet->start = start;
    packet->end = end;
    packet->priority = priority;

    return (packet);
}
