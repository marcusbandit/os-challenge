#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#define LONESHA256_IMPLEMENTATION
#include "lonesha256.h"
#include "packet.h"
#include "sample_packet_provider.h"

uint64_t reverse_hashing_function(easy_packet *easy_packet) {
    int answer = -1;

    // if start is set to 0, it breaks, it appears to be the provided packet senders fault.
    printf("start is: %" PRIu64 ", end is: %" PRIu64 "\n", easy_packet->start, easy_packet->end);

        for (uint64_t i = easy_packet->start; i < easy_packet->end; i++) {
            uint8_t brute_hash[32];
            char brute_message[32];
            sprintf(brute_message, "%d", (int)i);

            uint64_t candidate_le = htole64(i);
            lonesha256(brute_hash, (const unsigned char *)&candidate_le, sizeof(candidate_le));
            if (memcmp(brute_hash, easy_packet->hash, sizeof(brute_hash)) == 0) {
                answer = i;
                printf("success, message is: %s\n", brute_message);
                break;
            }
        }

        uint64_t answer_be;
        if (answer == -1) {
            printf("No matching message found in the given range.\n");
            answer_be = htobe64(0); // submit a guess of 0 since we failed.
        } else {
            answer_be = htobe64(answer);
        }
    return answer_be;
}

int main(void) {
    // the goal here is to first recieve a single request and return some data and have the tcp close.
    int request_bytes = 49;
    //int response_bytes = 8;

    uint8_t request_packet[request_bytes];
    //char response_packet[response_bytes];

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    int client_fd;
    
    // if file descriptor is negative, socket creation failed somehow.
    if (server_fd < 0) {
        perror("socket");
        return 1;
    }

    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(5003); // Hardcoding the port for now to work with the client.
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

    // Wait for a client to connect
    while (1 == 1) {
        client_fd = accept(server_fd, NULL, NULL);
    
        if (client_fd < 0) {
            perror("accept");
            close(server_fd);
            continue;
        }

        // Receive data from the connected client
        ssize_t n = recv(client_fd, request_packet, sizeof(request_packet), MSG_WAITALL);
        if (n < 0) {
            perror("recv");
        } else {
            
            printf("Received %zd bytes from client\n", n);

            easy_packet *packet_aaa = easy_packet_create(request_packet);

            uint64_t answer_be = reverse_hashing_function(packet_aaa);

            // Send the 8-byte response
            if (send(client_fd, &answer_be, sizeof(answer_be), 0) < 0) {
                perror("send");
            }
            close(client_fd);
        }   
    }
    close(client_fd);
    close(server_fd);

    return 0;
}