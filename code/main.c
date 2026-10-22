#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>
#include <errno.h>
#include <signal.h>
#include <pthread.h>

#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>


#define LONESHA256_IMPLEMENTATION
#include "lonesha256.h"
#include "packet.h"

#define THREADS 4

int request_bytes = 49;
int response_bytes = 8;

int server_socket = -1;
int client_request_sockets[THREADS];
pthread_t thread_array[THREADS];
bool thread_finished[THREADS] = { false };

// this code helps us shutdown and clos all sockets.
static volatile sig_atomic_t shutdown_requested = 0;
void handle_signal(int signal_number)
{
    (void)signal_number; // this is just to get rid of compiler warnings.
    shutdown_requested = 1;
}

uint64_t reverse_hashing_function(easy_packet *easy_packet) {
    uint64_t answer = 0;

    // if start is set to 0, it breaks, it appears to be the provided packet senders fault.
    printf("start is: %" PRIu64 ", end is: %" PRIu64 "\n", easy_packet->start, easy_packet->end);
    fflush(stdout);

    for (uint64_t i = easy_packet->start; i < easy_packet->end; i++) {
        uint8_t brute_hash[32];
        char brute_message[32];
        sprintf(brute_message, "%ld", i);

        uint64_t candidate_le = htole64(i);
        lonesha256(brute_hash, (const unsigned char *)&candidate_le, sizeof(candidate_le));
        if (memcmp(brute_hash, easy_packet->hash, sizeof(brute_hash)) == 0) {
            answer = i;
            printf("success, message is: %s\n", brute_message);
            break;
        }
    }

    // if no answer was found we just return the defaul guess of 0;
    return htobe64(answer);
}

int handle_client_request(int client_request_socket) {
    printf("Handling the request has finally started\n");
    uint8_t buffer[request_bytes];
    ssize_t recieved_bytes = 0;

    // Make sure to fully recieve the packet.
    while (recieved_bytes < request_bytes) {
        ssize_t recv_result;
        uint8_t *recieved_buffer_index = recieved_bytes + buffer;
        recv_result = recv(client_request_socket, recieved_buffer_index, sizeof(buffer) - recieved_bytes, 0);
        if (recv_result == -1) {
            perror("listen");
            close(client_request_socket);
            return -1;
        } else if(recv_result > 0) {
            recieved_bytes += recv_result;
        } else {
            break; // client there are no more bytes to recieve, shouldnt reach this point
        }
    }
    printf("we got the packet from the client\n");

    easy_packet *packet = easy_packet_create(buffer);

    uint64_t answer_be = reverse_hashing_function(packet);
    printf("we calculated the return value for the client\n");
    ssize_t sent_bytes = 0;

    // We also make sure to fully send the answer although very unlikely this fails with something like a uint64_t.    
    while (sent_bytes < response_bytes) {
        ssize_t send_result;
        uint8_t *answer_ptr = sent_bytes + (uint8_t *)&answer_be;

        send_result = send(client_request_socket, answer_ptr, sizeof(answer_be) - sent_bytes, 0);
        if (send_result == -1) {
            // It might not always make sense to just quit, but will do for now.
            perror("send");
            close(client_request_socket); 
            return -1;
        } else if(send_result > 0) {
            sent_bytes += send_result;
        } else {
            // Case: 0 new bytes sent.
        }
    }
    printf("we finished sending the response to client\n");

    // after we finish sending our result, we close connection.
    close(client_request_socket);
    return 0;
}

void* handle_connection(void *input) {
    int thread_idx = *(int *)input;
    free((int *)input);
    int client_request_socket = client_request_sockets[thread_idx];
    int temp_result = handle_client_request(client_request_socket);
    int *result = malloc(sizeof(*result));
    *result = temp_result;
    thread_finished[thread_idx] = true;
    pthread_exit(result);
}

void* persistent_connection_handler(void *input) {
    (void)input;
    while(shutdown_requested == 0) {
        // we dont need to worry about addig a delay to the loop because accept waits until a connection is found before returning.
        // basically accept the next request in our queued backlog.
        // the null values are because we want to keep using the previosly defined adress for server_socket 
        int client_request_socket = accept(server_socket, NULL, NULL);

        if (client_request_socket == -1) {
            //perror("accept failed");
            // This error could be cause by there simply being no requests at the moment, 
            // we will just ignore it and continue the loop.
        } else {
            printf("We recieved a request\n");
            // we now a have a socket we can pass to a function that then will handle it from here.
            // wait for an available thread for the request;
            
            // check all threads to see if any are unused
            bool found_available_thread = false;
            int ii = -1;
            while (!found_available_thread) {
                ii++;
                ii = ii % THREADS;
                if (client_request_sockets[ii] == -1 ) {
                    found_available_thread = true;
                    client_request_sockets[ii] = client_request_socket;
                }
            }
            printf("We found a free thread for the request\n");
            
            pthread_t tid;
            int *ii_ptr = malloc(sizeof(*ii_ptr));
            *ii_ptr = ii;
            pthread_create(&tid, NULL, handle_connection, ii_ptr);
            thread_array[ii] = tid;
        }
    }
    pthread_exit(NULL);
}

void shutdown_cleanup() {
    if (server_socket != -1) {
        shutdown(server_socket, SHUT_RDWR);
        close(server_socket);
        server_socket= -1;
    }

    for (int i = 0; i < THREADS; i++)
    {
        if (client_request_sockets[i] != -1) {
            close(client_request_sockets[i]);
            client_request_sockets[i]= -1;
        }
    }
}

int main(void) {     
    struct sigaction sa = {0};
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);

    if (sigaction(SIGINT, &sa, NULL) == -1 ||
        sigaction(SIGTERM, &sa, NULL) == -1) {
        perror("sigaction");
        return 1;
    }

    printf("Main started, PID is: %d",getpid());
    fflush(stdout);

    // AF_INET = IPv4
    // SOCK_STREAM = typical option for tcp connections

    // socket is an endpoint, basically the destination we want the client to connect to
    server_socket = socket(AF_INET, SOCK_STREAM, 0);

    // INADDR_ANY = 0, which means all local networks on machine when used.
    // htons(5003) = host to network long, basically POSIX version of "htobe32()""
    
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(5003); // Hardcoded port for the client
    addr.sin_addr.s_addr = htonl(INADDR_ANY);


    // Ensure we dont have to wait for previous adress session thingy to expire
    int opt = 1; // option for reuseing old adress so you dont have to wait
    if (setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) == -1) {
        perror("setsockopt");
        close(server_socket);
        return 1;
    }

    // Bind our socket to address options like port, ip, to the OS.
    int bind_result = bind(server_socket, (struct sockaddr *)&addr, sizeof(addr));
    if (bind_result == -1) {
        perror("bind");
        close(server_socket);
        server_socket = -1;
        return 1;
    }

    // Tell OS to start listen for requests and storing them in internal an internal queue
    int listen_result = listen(server_socket, 500); // hardcode a backlog of 500 requests.
    if (listen_result == -1) {
        perror("listen");
        close(server_socket);
        server_socket = -1;
        return 1;
    }

    //init all client sockets to be -1 to denote that they are free
    for (int i = 0; i < THREADS; i++)
    {
        client_request_sockets[i] = -1;
    }

 
    /*NOTES: 
    *   I should have a specific thread just for handling accepts since it freezes.
    *   This is because, otherwise i have to wait for a new connection before i can check for finished threads
    */
    pthread_t persistent_connection_handler_threadID;
    pthread_create(&persistent_connection_handler_threadID, NULL, persistent_connection_handler, NULL);

    while (shutdown_requested == 0) {    
        
        // find a finished thread
        int i = -1;
        while (shutdown_requested == 0) {
            i++;
            i = i % THREADS;
            if (client_request_sockets[i] != -1 && thread_finished[i] == true) {
                break;
            }
        }
        if (shutdown_requested == 1)
        {
            break;
        }
        thread_finished[i] = false;
        client_request_sockets[i] = -1;
        void *thread_result;    
        int result = pthread_join(thread_array[i], &thread_result);
        
        if (result != 0 || *(int *)thread_result == -1) {
            close(server_socket);
            server_socket = -1;
            free(thread_result);
            break;
        }
        free(thread_result);
    }
    
    shutdown_cleanup();
    pthread_join(persistent_connection_handler_threadID, NULL);

    return 0;
}



    // OLD WORKING CODE FOR TCP
    /*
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
*/
