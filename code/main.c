#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#include "jobs.h"
#include "net.h"
#include "workers.h"

static int parse_port(int argc, char *argv[]) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <port>\n", argv[0]);
        return -1;
    }
    int port = atoi(argv[1]);
    if (port <= 0 || port > 65535) {
        fprintf(stderr, "invalid port: %s\n", argv[1]);
        return -1;
    }
    return port;
}

int main(int argc, char *argv[]) {
    int port = parse_port(argc, argv);
    if (port < 0) {
        return 1;
    }

    raise_open_file_limit();

    int server_fd = open_listen_socket(port);
    if (server_fd < 0) {
        return 1;
    }

    if (start_workers() != 0) {
        return 1;
    }

    for (;;) {
        int client_fd = accept(server_fd, NULL, NULL);
        if (client_fd < 0) {
            perror("accept");
            continue;
        }

        easy_packet *packet = receive_request(client_fd);
        if (packet == NULL) {
            close(client_fd);
            continue;
        }
        submit_request(client_fd, packet);
        free(packet);
    }
}
