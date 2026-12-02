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

#define THREADS 8
#define BACKLOG_SIZE 500
#define HASH_TABLE_SIZE 16384 // 2^14 plenty of size for only storing correct answers.

typedef struct linked_list_hash_table_entry linked_list_hash_table_entry_t;
struct linked_list_hash_table_entry {
    uint8_t hash[32];
    uint64_t answer;

    linked_list_hash_table_entry_t *next;
};
static linked_list_hash_table_entry_t *hash_table[HASH_TABLE_SIZE];
static pthread_mutex_t hash_table_mutex = PTHREAD_MUTEX_INITIALIZER;

typedef struct client_request client_request_t;
struct client_request {
    int socket;
    uint64_t client_request_index;
    easy_packet packet;
    client_request_t *next;
};

typedef struct {
    int socket;
    easy_packet packet;
    uint64_t worker_request_index;
} worker_request_t;

typedef struct  {
    bool succeeded;
    uint64_t answer;
} reverse_hashing_result;

static client_request_t *client_requests;
static pthread_mutex_t client_requests_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t request_changed = PTHREAD_COND_INITIALIZER; // helps the main thread sleep when no new requests are added.

static uint64_t client_request_entries = 0; // for each now request sent by the client we use give it this value and increment it.
// Marked volatile so loop optimizations wont stop it from being re-read from memory during the loops its in.
static volatile uint64_t current_request_index = 0;  // managed by the main thread, read by other threads to see if they should end. 

static uint64_t running_request_index; // only ever accessed in main thread so doesnt need mutex stuff.
enum RequestStatus {
    FINISHED,
    RUNNING,
    READY,
};
static enum RequestStatus active_request = READY;

static int request_bytes = 49;
static int response_bytes = 8;

static int server_socket = -1;

/* NOTES:
*
*   This has major issues with keeping track of which requests are what because of priority queue being messed up.
*   EDIT: i think i fixed the bug but still need to refactor it definetely.
*   Therefore i need to refactor it to more easily find a fix those bugs.
*   
*   TODO: 
*       Linked List Hash Table "ONLY" for succeeded entries.
*/


//int client_request_sockets[THREADS];
//pthread_t thread_array[THREADS];
//bool thread_finished[THREADS] = { false };

/* this code helps us shutdown and close all sockets.
static volatile sig_atomic_t shutdown_requested = 0;
void handle_signal(int signal_number)
{
    (void)signal_number; // since we havent implemented a specific shutdown from signal number, void it to please he compiler
    shutdown_requested = 1;
}*/

uint64_t client_requests_size() {
    uint64_t size = 0;
    client_request_t *next = client_requests;
    while(next != NULL) {
        size++;
        next = next->next;
    }
    return size;
}

uint16_t hash_mod(const uint8_t hash[32]) {
    uint32_t remainder = 0;

    for (int i = 0; i < 32; i++) {
        remainder = (remainder * 256 + hash[i]) % HASH_TABLE_SIZE;
    }

    return (uint16_t)remainder;
}

linked_list_hash_table_entry_t *hash_table_read(easy_packet *easy_packet) {
    uint16_t table_index = hash_mod(easy_packet->hash);

    linked_list_hash_table_entry_t *entry = hash_table[table_index];
    while (entry != NULL)
    {   
        if (memcmp(entry->hash, easy_packet->hash, sizeof(entry->hash)) == 0) {
            //Case: found a match.
            return entry;
        }
        entry = entry->next;
    }
    //Case no match found:
    return NULL;
}

void hash_table_add(easy_packet *easy_packet, uint64_t answer) {
    uint16_t table_index = hash_mod(easy_packet->hash);
    linked_list_hash_table_entry_t *new_entry = malloc(sizeof(*new_entry));
    // Case malloc failed, just dont add the entry its fine.
    if (new_entry == NULL) {
        return;
    }

    new_entry->next = NULL;
    new_entry->answer = answer;
    memcpy(new_entry->hash, easy_packet->hash, sizeof(new_entry->hash));

    // Case There is no base entry at this index: add one to begin with.
    if (hash_table[table_index] == NULL) {
        hash_table[table_index] = new_entry;
        return;
    }
    
    // find a free spot at chosen table_index.
    linked_list_hash_table_entry_t *entry = hash_table[table_index]; // not NULL
    while (entry->next != NULL)
    {
        entry = entry->next;
    }

    // Case unoccupied entry found: Add the new entry.
    entry->next = new_entry;
}

// need to ensure this thing handle segments that dont contian the answer later for when i split the package up
reverse_hashing_result reverse_hashing_function(easy_packet *easy_packet, uint64_t local_request_index) {
    reverse_hashing_result result;
    result.succeeded = false;
    result.answer = 0;

    // if start is set to 0, it breaks, it appears to be the provided packet senders fault.
    //printf("start is: %" PRIu64 ", end is: %" PRIu64 "\n", easy_packet->start, easy_packet->end);
    //fflush(stdout);

    for (uint64_t i = easy_packet->start; i < easy_packet->end; i++) {
        uint8_t brute_hash[32];

        uint64_t candidate_le = htole64(i);
        lonesha256(brute_hash, (const unsigned char *)&candidate_le, sizeof(candidate_le));
        if (memcmp(brute_hash, easy_packet->hash, sizeof(brute_hash)) == 0) {
            result.answer = i;
            result.succeeded = true;
            pthread_mutex_lock(&client_requests_mutex);
            current_request_index++;
            pthread_mutex_unlock(&client_requests_mutex);
            char brute_message[32];
            sprintf(brute_message, "%ld", i);
            //printf("success, message is: %s\n", brute_message);

            // Add the successful hash and answer to hash map
            pthread_mutex_lock(&hash_table_mutex);
            hash_table_add(easy_packet, i);
            pthread_mutex_unlock(&hash_table_mutex);
            break;
        }
        // if another thread already succeded we can just stop searching here and let the thread die.
        if (current_request_index != local_request_index) {
            //printf("returning early, should be time saved\n");
            return result;
        }
    }

    // if no answer was found we just return the defaul guess of 0;
    result.answer = htobe64(result.answer);
    return result;
}



void* request_worker(void *input) {
    // store the request index so we can quit if the index changes meaning some other thread found the answer.
    worker_request_t worker_request_local = *(worker_request_t *)input;
    free(input);
    worker_request_t *worker_request = malloc(sizeof(*worker_request));
    *worker_request = worker_request_local;

    easy_packet *packet = malloc(sizeof(*packet));
    *packet = worker_request->packet;

    //printf("Worker created for task index: %ld, for socket: %d\n", worker_request->worker_request_index, worker_request->socket);
    reverse_hashing_result result;
    // check if an answer has been found first

    pthread_mutex_lock(&hash_table_mutex);
    linked_list_hash_table_entry_t *hash_table_entry = hash_table_read(packet);
    if (hash_table_entry != NULL) {
        result.answer = hash_table_entry->answer;
    }
    pthread_mutex_unlock(&hash_table_mutex);

    if (hash_table_entry != NULL) { 
        // Case table entry match found:  
        pthread_mutex_lock(&client_requests_mutex);   
        if (current_request_index == worker_request->worker_request_index) {
            current_request_index++;
            //printf("Found matching entry: %ld\n", result.answer);
            result.succeeded = true;
        } else {
            //printf("Found matching entry, on duplicate thread, ignoring: %ld\n", result.answer);
            result.succeeded = false;
        }
        result.answer = htobe64(result.answer);
        pthread_mutex_unlock(&client_requests_mutex);
        
    } else {
        // should change this so we can quit if other worker found first.
        //printf("No matching table entry found for hash starting with: %d\n", packet->hash[0]);
        result = reverse_hashing_function(packet, worker_request->worker_request_index);
    }

    if(result.succeeded) {

        //send the packet
        //printf("we calculated the return value for the client\n");
        ssize_t sent_bytes = 0;

        // We also make sure to fully send the answer although very unlikely this fails with something like a uint64_t.    
        while (sent_bytes < response_bytes) {
            ssize_t send_result;
            uint8_t *answer_ptr = sent_bytes + (uint8_t *)&result.answer;

            send_result = send(worker_request->socket, answer_ptr, sizeof(result.answer) - sent_bytes, 0);
            if (send_result == 0) {
                // It might not always make sense to just quit, but will do for now.
                perror("send");
                close(worker_request->socket); 
                return 0;
            } else if(send_result > 0) {
                sent_bytes += send_result;
            } else {
                // Case: 0 new bytes sent.
            }
        }
        //printf("we finished sending the response to client\n");

        // after we finish sending our result, we close connection.
        //printf("Now closing socket %d\n", worker_request->socket);
        close(worker_request->socket);

        pthread_mutex_lock(&client_requests_mutex);
        active_request = FINISHED; // tell main that the request has been resolved
        pthread_cond_signal(&request_changed);
        pthread_mutex_unlock(&client_requests_mutex);
    } else {
        //printf("This thread failed to find an answer for socket: %d\n", worker_request->socket);
    }

    free(packet);
    free(worker_request);
    return 0;
}


// want to continuously capture client requests, open their sockets and store their packet 
void* persistent_connection_handler(void *input) {
    (void)input;
    while(true) {//shutdown_requested == 0) {
        // we dont need to worry about addig a delay to the loop because accept waits until a connection is found before returning.
        // basically accept the next request in our queued backlog.
        // the null values are because we want to keep using the previosly defined adress for server_socket 
        int client_request_socket = accept(server_socket, NULL, NULL);
        if (client_request_socket == -1) {
            //perror("accept failed");
            // This error could maybe be caused by there simply being no requests at the moment, 
            // we will just ignore it and continue the loop for now.
        } else {
            //printf("We recieved a request at socket: %d\n", client_request_socket);
            // we now a have a socket we can pass to a function that then will handle it from here.
            // wait for an available thread for the request;
            //printf("Storing the request in the linked list started.\n");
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
                    return 0;
                } else if(recv_result > 0) {
                    recieved_bytes += recv_result;
                } else {
                    break; // client there are no more bytes to recieve, shouldnt reach this point
                }
            }
            //printf("we got the packet from the client\n");

            easy_packet *packet = easy_packet_create(buffer);


            pthread_mutex_lock(&client_requests_mutex);
            client_request_t *new_request = malloc(sizeof(*new_request)); // lets assume malloc doesnt fail for now.
            new_request->client_request_index = client_request_entries;
            client_request_entries++;
            new_request->packet = *packet;
            free(packet);
            new_request->socket = client_request_socket;
            new_request->next = NULL;

            // add the new request to the linked list, SHOULD INSERT BASED ON PRIORITY
            //printf("client_requests_size before adding new request: %ld\n", client_requests_size());
            client_request_t *next = client_requests;
            client_request_t *prev = NULL;
            
            while (next != NULL) {
                if (next->packet.priority < new_request->packet.priority) {
                    break;
                }

                prev = next;
                next = next->next;
            }
            new_request->next = next;
            
            if (prev == NULL) {
                // Insert at the head, including when the list is empty.
                client_requests = new_request;
            } else {
                // Insert after prev and before next.
                prev->next = new_request;
            }

            //printf("client_requests_size after adding new request: %ld\n", client_requests_size());
            pthread_cond_signal(&request_changed);  
            pthread_mutex_unlock(&client_requests_mutex);
            //printf("we successfully stored the packet in the linked list.\n");
        }
    }

    /* this code will be used by the request workers later.

    */

    return 0;

    //pthread_detach(thread);
}

// New and hopefully final main
int main(int argc, char *argv[]) {
    int port = 5003;
    if (argc == 2) {
        port = atoi(argv[1]);
    }  
    if (argc > 2) {
        //printf("Invalid Argument Count, use: ./server <port> or ./server\n");
        return 1;
    }
    // handle custom shutdown logic rerouting.   
    /*struct sigaction sa = {0};
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);

    if (sigaction(SIGINT, &sa, NULL) == -1 || sigaction(SIGTERM, &sa, NULL) == -1) {
        perror("sigaction");
        return 1;
    }
    */

    //printf("Main started, PID is: %d\n",getpid());
    //printf("Thread configuration: %d\n", THREADS);
    fflush(stdout);

    // AF_INET = IPv4
    // SOCK_STREAM = typical option for tcp connections

    // socket is an endpoint, basically the destination we want the client to connect to
    server_socket = socket(AF_INET, SOCK_STREAM, 0);

    // INADDR_ANY = 0, which means all local networks on machine when used.
    // htons(5003) = host to network long, basically POSIX version of "htobe32()""
    
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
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


    pthread_t persistent_connection_handler_threadID;
    pthread_create(&persistent_connection_handler_threadID, NULL, persistent_connection_handler, NULL);    
    
    // when no job is running create and detach threads for the job
    while(true) {//shutdown_requested == 0) {

        pthread_mutex_lock(&client_requests_mutex);

        while (active_request == RUNNING) {
            pthread_cond_wait(&request_changed, &client_requests_mutex);
        }


        client_request_t *chosen_request = NULL;
        if(active_request == FINISHED) {
            // find the last completed request if it exists, then remove it.
            // note that current_request_index is incremented after the request finishes. so ast request is (current_request_index - 1)
            //printf("client_requests_size before removing last request: %ld\n", client_requests_size());
            if (current_request_index != 0) {
                client_request_t *last_request = NULL;
                client_request_t *next = NULL;

                if(client_requests != NULL) {
                    next = client_requests->next;
                    if(client_requests->client_request_index == running_request_index) {
                        free(client_requests);
                        client_requests = next;
                    } else {
                        client_request_t *current = client_requests;
                        next = current->next;
                        while(next != NULL) {
                            if(next->client_request_index == running_request_index) {
                                last_request = next;
                                break;
                            }
                            current = next;
                            next = next->next;                
                        }
                        // we found a previous request, delete it.
                        if (last_request != NULL) {
                            // 'last_request->next' may be NULL but assigning current->next to NULL should be fine
                            current->next = last_request->next;
                            free(last_request);
                        }
                    }
                }
            }
            //printf("client_requests_size after removing last request: %ld\n", client_requests_size());
            active_request = READY;
        }

        // select the next job in the priority queue to work on
        if (client_requests != NULL) {
            chosen_request = client_requests; // just grab the first item in the queue simple.
        }
        pthread_mutex_unlock(&client_requests_mutex);

        if(active_request == READY && chosen_request) {
            running_request_index = chosen_request->client_request_index;
            //current_request_index++;
            //printf("    Sending request at socket %d to workers.\n", chosen_request->socket);

            worker_request_t *worker_requests[THREADS];


            for(uint64_t i = 0; i < THREADS; i++){
                //printf("creating thread %ld\n", i);
                worker_requests[i] = malloc(sizeof(*worker_requests[i]));
                worker_requests[i]->worker_request_index = current_request_index;
                worker_requests[i]->socket = chosen_request->socket;
                

                easy_packet *packet_aaa = malloc(sizeof(*packet_aaa));
                *packet_aaa = chosen_request->packet;
                // uint8_t threads = 3
                uint64_t start = packet_aaa->start; //1
                uint64_t end = packet_aaa->end; //11
                uint64_t range = end-start; //10

                // floor division
                uint64_t thread_range = range / THREADS; //3
                uint64_t remainder = range % THREADS; //1

                // simple min function to figure what offset we should use.
                uint8_t start_offset = (i < remainder) ? i : remainder;  //0, 1, 1
                // find the value of offset needed.
                uint8_t end_offset = (i < remainder) ? 1 : 0; //1, 0, 0

                //0+1+(3*1)+1=5, 1+1+(3*2)+0=8, 1+1+(3*3)+0=11
                packet_aaa->end = start_offset + packet_aaa->start + thread_range * (i + 1) + end_offset;
                //0+1+(3*0)=1, 1+1+(3*1)=5, 1+1+(3*2)=8,
                packet_aaa->start = start_offset + packet_aaa->start + thread_range * i;                         
                


                worker_requests[i]->packet = *packet_aaa; // Need to make sure we split up an easy packet so that each thread gets equal share
                free(packet_aaa);
            }
            active_request = RUNNING;
            for(int i = 0; i < THREADS; i++) {
                pthread_t detached_worker;
                pthread_create(&detached_worker, NULL, request_worker, worker_requests[i]);
                pthread_detach(detached_worker);
            }
        }
    }


    // We just have the main thread do nothing,
    // if the persistent connetion finishes due to a shutdown being issued we can join it and close the program
    pthread_join(persistent_connection_handler_threadID, NULL);

    // close any sockets still open
    close(server_socket);
    // TODO: shutdown_cleanup();

    return 0;
}