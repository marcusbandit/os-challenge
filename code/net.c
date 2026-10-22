#include <stdio.h>

#include <sys/resource.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#include "net.h"

#define REQUEST_BYTES 49

void raise_open_file_limit(void) {
    // one open socket per waiting client, so 1024 isn't enough
    struct rlimit files;
    if (getrlimit(RLIMIT_NOFILE, &files) == 0 && files.rlim_cur < files.rlim_max) {
        files.rlim_cur = files.rlim_max;
        if (setrlimit(RLIMIT_NOFILE, &files) != 0) {
            perror("setrlimit");
        }
    }
}

int open_listen_socket(int port) {
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("socket");
        return -1;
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
        return -1;
    }

    if (listen(server_fd, 500) < 0) {
        perror("listen");
        close(server_fd);
        return -1;
    }
    return server_fd;
}

easy_packet *receive_request(int client_fd) {
    uint8_t request_packet[REQUEST_BYTES];
    ssize_t n = recv(client_fd, request_packet, sizeof(request_packet), MSG_WAITALL);
    if (n != REQUEST_BYTES) {
        if (n < 0) {
            perror("recv");
        } else {
            fprintf(stderr, "recv: got %zd bytes, expected %d\n", n, REQUEST_BYTES);
        }
        return NULL;
    }
    return easy_packet_create(request_packet);
}

void send_answer(int client_fd, uint64_t answer_be) {
    // client might be gone already, don't die on SIGPIPE
    if (send(client_fd, &answer_be, sizeof(answer_be), MSG_NOSIGNAL) < 0) {
        perror("send");
    }
    close(client_fd);
}
