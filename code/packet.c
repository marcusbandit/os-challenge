/*
 * packet.c
 *
 *  Created on: 24 Sept 2026
 *      Author: jnord
 */
#include <inttypes.h>
#include "packet.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

easy_packet *easy_packet_create(uint8_t *_packet) {
    easy_packet *packet = malloc(sizeof(*packet));
    if (packet == NULL) {
        return NULL;
    }

    /*printf("start bytes: ");
    for (int i = 32; i < 40; i++)
        printf("%02x ", _packet[i]);
    printf("\n");
    printf("end bytes: ");
    for (int i = 40; i < 48; i++)
        printf("%02x ", _packet[i]);
    printf("\n");*/
    //uint256_t a;
    uint8_t hash[32];
    uint64_t start;
    uint64_t end;
    uint8_t priority;
        //htole64(be64toh(big));
    memcpy(hash, _packet, 32);
    memcpy(&start, _packet + 32, 8);
    memcpy(&end, _packet + 40, 8);
    memcpy(&priority, _packet + 48, 1);

    //printf("start is: %" PRIu64 ", end is: %" PRIu64 "\n", start, end);
    start = htole64(be64toh(start));
    end = htole64(be64toh(end));
    //printf("UPDATED:\nstart is: %" PRIu64 ", end is: %" PRIu64 "\n", start, end);
    memcpy(packet->hash, &hash, sizeof(hash));
    packet->start = start;
    packet->end = end;
    packet->priority = priority;

    return (packet);
}
