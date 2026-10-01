// #include <stdlib.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
// #define LONESHA256_IMPLEMENTATION
#include "lonesha256.h"

/*
 * sample_packet_provider.c
 *
 *  Created on: 24 Sept 2026
 *      Author: jnord
 */

void provide_packet(uint8_t *packet) {
  int hidden_number = 111; // minimum is 100 in this example packet
  char message[32]; // fixed size: an int is at most ~11 chars, VLAs don't compile on MSVC
  sprintf(message, "%d", hidden_number);

  uint8_t hash[32];
  uint64_t start;
  uint64_t end;
  uint8_t priority;

  // get the hash
  lonesha256(hash, (const unsigned char *)message, strlen(message));

  // hardcode stupid values
  start = hidden_number - 100;
  end = hidden_number + 100;
  priority = 1;

  memcpy(packet, hash, 32);
  memcpy(packet + 32, &start, 8);
  memcpy(packet + 40, &end, 8);
  memcpy(packet + 48, &priority, 1);
}
