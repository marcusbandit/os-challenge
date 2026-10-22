#ifndef NET_H_
#define NET_H_

#include <stdint.h>

#include "packet.h"

void raise_open_file_limit(void);

int open_listen_socket(int port);

easy_packet *receive_request(int client_fd);

void send_answer(int client_fd, uint64_t answer_be);

#endif