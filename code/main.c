#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LONESHA256_IMPLEMENTATION
#include "lonesha256.h"
#include "packet.h"
#include "sample_packet_provider.h"

// sha-256 quick reference guide
/*
Original message
      ↓
    SHA-256
      ↓
     HASH A

Received message
      ↓
    SHA-256
      ↓
     HASH B

HASH A == HASH B → probably unchanged
 */

int main(void) {
  uint8_t packet[49];
  provide_packet(packet);

  printf("testing\n");
  for (size_t i = 0; i < 49; i++) {
    printf("%02x ", packet[i]);
  }
  printf("\nprint unpackaged:\nhash: ");
  easy_packet *packet_aaa = easy_packet_create(packet);
  for (size_t i = 0; i < 32; i++) {
    printf("%02x ", packet_aaa->hash[i]);
  }
  printf("\nend: %" PRIu64, packet_aaa->start);
  printf("\nend: %" PRIu64, packet_aaa->end);
  printf("\npriorty: %d", packet_aaa->priority);
  printf("\ndone testing\n");

  for (uint64_t i = packet_aaa->start; i < packet_aaa->end; i++) {
    uint8_t brute_hash[32];
    char brute_message[32];
    sprintf(brute_message, "%d", (int)i);

    lonesha256(brute_hash, (const unsigned char *)brute_message,
               strlen(brute_message));
    // printf("Trying message: %d", i);
    if (memcmp(brute_hash, packet_aaa->hash, sizeof(brute_hash)) == 0) {
      printf(" - success, message is: %s\n", brute_message);
      break;
    } else {
      // printf(" - failure");
    }
    // printf("\n");
  }
  return 0;
}
