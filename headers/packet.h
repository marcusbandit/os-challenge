/*
 * packet.h
 *
 *  Created on: 24 Sept 2026
 *      Author: jnord
 */
#include <stdint.h>

#ifndef PACKET_H_
#define PACKET_H_

typedef struct {
  uint8_t hash[32];
  uint64_t start;
  uint64_t end;
  uint8_t priority;
} easy_packet;

easy_packet *easy_packet_create(uint8_t *packet);

#endif /* PACKET_H_ */
