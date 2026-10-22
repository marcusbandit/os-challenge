#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/stat.h>
#include <inttypes.h>
#include <fcntl.h>

#define LONESHA256_IMPLEMENTATION
#include "lonesha256.h"
#include "packet.h"
#include "sample_packet_provider.h"

/*
* Idea to speed this program up by ((total_requests * 100%) - 100%) * Effective_Hardware_Threads: 
*   First create a thread for each effective hardware thread on the cpu,
*   then when a request comies in and we try to find the reverse hash, split that requests range into equal parts for each thread to work on.
*   Finally store every single computed hash in a shared memory hash_table.
*   Now for each new request, we can first check the hash_table to see if we have already computed that hash before, and if so, return the answer immediately.
*
* Concerns:
*   For 30 m entries the map will use 1.2 GB of memory, this is ok, but if its more it might be a problem.
*
*   Case: Dynamic request ranges
*       If a request comes in with a range of 30 m and we initialize the hash maps size to that, 
*       then a second request comes with a range of 40 m, 
*       im not sure the hash_table can be easily expanded to the new range without breaking the entries already stored in it.
*   
*/

/*
* Changed some stuff now we save the Hash_Table in a file
* Generating the empty file alone is excrutiatingly slow,
* could consider splitting the file up so there is 1 file pr. thread or something?
* basically file 1 = i:0 -> i:10mil-1, file 2 = i:10mil -> i:20mil-1
*/

/*BUGS
* currently it doenst properly read the data of already calculated entries, and isnt threadsafe
*/

#define THREADS 1

typedef struct {
    easy_packet *packet;
} Packet_Store;

Packet_Store *packet_segments;   // Global array thingy for the threads to use.
size_t num_packet_segments;      // Number of arrays

typedef struct Hash_Table_Entry {
    uint8_t hash[32];
    uint64_t value;
} Hash_Table_Entry;

uint32_t Hash_Table_Size = 30000002 * 1.25; // allocate 25% more entries so the Open Adressing implementation can work.
//Hash_Table_Entry *Hash_Table = NULL;

uint8_t unoccupied_hash_reference[32] = {0};

char *filepath = "hash_table_cache.bin";

int hash_table_cache_fd;


uint32_t locked_indexes[THREADS];
pthread_mutex_t locked_indexes_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t locked_indexes_cond = PTHREAD_COND_INITIALIZER;

void write_Hash_Table(Hash_Table_Entry *entry, uint32_t i) {
    // this could check a lock and wait until the lock is free before running to work with threading
    pthread_mutex_lock(&locked_indexes_mutex);
    bool running_edit_on_index = true;
    while (running_edit_on_index) {
        running_edit_on_index = false;
        for (int j = 0; j < THREADS; j++)
        {
            if (locked_indexes[j] == i) {
                // wait for it to finish
                running_edit_on_index = true;
                pthread_cond_wait(&locked_indexes_cond, &locked_indexes_mutex);
                // what if something else changed and the index wasnt freed?
                break; 
            }
        }
    }

    // find/wait for a free slot;
    int locked_index_slot;
    bool free_slot_found = false;
    while (!free_slot_found) {
        free_slot_found = false;
        for (int j = 0; j < THREADS; j++)
        {
            if (locked_indexes[j] == 0) {
                free_slot_found = true;
                locked_index_slot = j;
                break;
            }
        }
        if (!free_slot_found) {
            pthread_cond_wait(&locked_indexes_cond, &locked_indexes_mutex);
        }
    }
    locked_indexes[locked_index_slot] = i;
    pthread_mutex_unlock(&locked_indexes_mutex);
    
    
    
    off_t offset = (off_t)i * sizeof(Hash_Table_Entry);

    pwrite(hash_table_cache_fd, entry, sizeof(*entry), offset);

    pthread_mutex_lock(&locked_indexes_mutex);
    locked_indexes[locked_index_slot] = 0;
    pthread_cond_broadcast(&locked_indexes_cond);
    pthread_mutex_unlock(&locked_indexes_mutex);
}

void read_Hash_Table(Hash_Table_Entry *entry, uint32_t i) {    
    off_t offset = (off_t)i * sizeof(Hash_Table_Entry);

    pread(hash_table_cache_fd, entry, sizeof(*entry), offset);
}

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
        
        // hash brute_hash and use that as the index in the global Hash_Table.

        // Hashed_Brute_Hash = 256 bit = 32 byte, we need to store it with a max size of a number like 30000, just plain normal number.
        // I want to do this by Hashed_brute % 30 mil, then storing that value.
        uint32_t Brute_Hash_number = 0; // 4 bil cap, but will only use numbers up to 'Hash_Table_Size'
        // weird module on big number thingy calculator.
        for (int j = 0; j < 32; j++) {
            Brute_Hash_number = (Brute_Hash_number * 256 + brute_hash[j]) % Hash_Table_Size;
        }
        
        Hash_Table_Entry *Hash_Entry_Ptr; //&Hash_Table[Brute_Hash_number];
        Hash_Entry_Ptr = calloc(1, sizeof(*Hash_Entry_Ptr));
        

        uint32_t slot = Brute_Hash_number;

        read_Hash_Table(Hash_Entry_Ptr, slot);
        while (memcmp(Hash_Entry_Ptr->hash, brute_hash, 32) != 0 && memcmp(Hash_Entry_Ptr->hash, unoccupied_hash_reference, 32) != 0) {
            slot = (slot + 1) % Hash_Table_Size;
        }

        read_Hash_Table(Hash_Entry_Ptr, slot);

        Hash_Entry_Ptr->value = htobe64(i);
        memcpy(Hash_Entry_Ptr->hash, brute_hash, 32);
        free(Hash_Entry_Ptr);
        if (memcmp(brute_hash, easy_packet->hash, sizeof(brute_hash)) == 0) {
            answer = i;
            printf("success, message is: '%s'\nHash_Table entry for successful guess is now at idx: '%d'\n", brute_message, Brute_Hash_number);
            printf("Hash is: ");
            for (int j = 0; j <32; j++) {
                printf("%d ", brute_hash[j]);
            }
            printf("\n");
        }
        
        if (i % 10000 == 0) {
            printf("Still working on i = %" PRIu64 "\n", i);
            fflush(stdout);
        }
        
    }
    printf("This thread finished all its Hash_Map_Entries\n");
    uint64_t answer_be;
    if (answer == -1) {
        //printf("No matching message found in the given range.\n");
        answer_be = htobe64(0); // submit a guess of 0 since we failed.
        printf("This thread returns failed answer\n");
    } else {
        answer_be = htobe64(answer);
        printf("This thread returns successful answer\n");
    }

    return answer_be;
}

void* thread(void *_index) {
    uint8_t index = *(uint8_t *)_index;
    easy_packet *packet_segment = packet_segments[index].packet;

    //pthread_exit(NULL); // This line should also work: return NULL;

    uint64_t *result = malloc(sizeof(uint64_t));
    *result = reverse_hashing_function(packet_segment);
    printf("Recieved value from 'reverse_hashing_function': '%ld'\n", *result);

    if (*result == htobe64(0)) {
        //this return did not find the result
        pthread_exit(NULL);
    } else {
        // Send the 8-byte response
        pthread_exit(result);
    }
}

int main(void) {
    // for now we manually define how many threads and just set it to 8
    //occupied_hash_reference = calloc(32, sizeof(uint8_t));
    pthread_t tid[THREADS];
    
    // initialize a file with dummy data.
    _Static_assert(sizeof(Hash_Table_Entry) == 40, "Unexpected struct padding");
    
    bool existing_file;
    if (access(filepath, F_OK) == 0) {
        // File exists
        existing_file = true;
    } else {
        // File doesn't exist (or isn't accessible)
        existing_file = false;
    }

    struct stat st;

    if (stat(filepath, &st) == 0) {
        printf("File size: %jd bytes\n", (intmax_t)st.st_size);
        printf("Expected size: %d bytes\n", 40 * Hash_Table_Size);
    }

    if (!existing_file || (intmax_t)st.st_size != (intmax_t)(40 * Hash_Table_Size)) {
        FILE *file;
        file = fopen(filepath, "w+b");
        if (!file) {
            perror("fopen");
        }

        printf("writing new template file:\n");
        int fd = open(filepath, O_RDWR);
        off_t size = (off_t)Hash_Table_Size * sizeof(Hash_Table_Entry);

        if (ftruncate(fd, size) == -1) {
            perror("ftruncate");
            close(fd);
            return 1;
        }
        printf("done writing new template file:\n");
    }

    if (stat(filepath, &st) == 0) {
        printf("File size: %jd bytes\n", (intmax_t)st.st_size);
        printf("Expected size: %d bytes\n", 40 * Hash_Table_Size);
    }


    hash_table_cache_fd = open(filepath, O_RDWR);

    if (hash_table_cache_fd == -1) {
        perror("open");
        return 1;
    }
    /* test code
    code to update specific entry in file
    Hash_Table_Entry *test_entry;
    test_entry = calloc(1, sizeof(*test_entry));
    test_entry->value=69420;
    write_Hash_Table(test_entry, 100);
    free(test_entry);
    

    code for reading a specific entry
    //Hash_Table_Entry *test_entry;
    test_entry = calloc(1, sizeof(*test_entry));
    read_Hash_Table(test_entry, 100);
    printf("Found value: %ld at: %d\n", test_entry->value, 100);
    read_Hash_Table(test_entry, 99);
    printf("Found value: %ld at: %d\n", test_entry->value, 99);
    free(test_entry);
    */


    /*Hash_Table = calloc(Hash_Table_Size, sizeof(*Hash_Table));
    if (Hash_Table == NULL) {
        perror("calloc Hash_Table");
        return 1;
    }*/

    num_packet_segments = THREADS;
    packet_segments = malloc(num_packet_segments * sizeof(Packet_Store));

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
            
            printf("threads alotted: %d\n", THREADS);
            printf("Received %zd bytes from client\n", n);
            uint64_t answer;
            
            // check if there is an entry in hash map before doing entire brute operation.
            easy_packet *packet_aaa = easy_packet_create(request_packet);

            uint32_t Hash_Number = 0; // 4 bil cap, but will only use numbers up to 'Hash_Table_Size'
            // weird module on big number thingy calculator.
            for (int j = 0; j < 32; j++) {
                Hash_Number = (Hash_Number * 256 + packet_aaa->hash[j]) % Hash_Table_Size;
            }
            printf("Hash_Table entry idx for this hash: '%d'\n", Hash_Number);
            printf("Hash is: ");
            for (int j = 0; j <32; j++) {
                printf("%d ", packet_aaa->hash[j]);
            }
            printf("\n");

            // find the correct bucket if needed
            Hash_Table_Entry *Hash_Entry_Ptr; //&Hash_Table[Hash_Number];
            Hash_Entry_Ptr = calloc(1, sizeof(*Hash_Entry_Ptr));
            read_Hash_Table(Hash_Entry_Ptr, Hash_Number);

            bool found_match = false;

            // iterate through all entries in the table until a free one is found.
            for (uint32_t j = 0; j < Hash_Table_Size; j++) {
                uint64_t Hash_Number64 = (uint64_t)Hash_Number + j;
                uint32_t slot = (uint32_t)(Hash_Number64 % Hash_Table_Size);
                read_Hash_Table(Hash_Entry_Ptr, slot);

                if (memcmp(packet_aaa->hash, Hash_Entry_Ptr->hash, 32) == 0) {
                    // Existing matching hash found.
                    found_match = true;
                    break;
                }

                if (memcmp(unoccupied_hash_reference, Hash_Entry_Ptr->hash, 32) == 0) {
                    // Reached an empty slot; no matching hash exists.
                    break;
                }
            }
            
            if (found_match == true) {
                printf("Found Hash_Table entry at idx: '%d'\n", Hash_Number);
                answer = Hash_Entry_Ptr->value;
                printf("Hash is: ");
                for (int j = 0; j <32; j++) {
                    printf("%d ", Hash_Entry_Ptr->hash[j]);
                }
                printf("\n");
            } else {
                printf("No Hash_Table entry found at idx: '%d'\n", Hash_Number);
                for(uint8_t i = 0; i < THREADS; i++) {
                    easy_packet *packet_aaa = easy_packet_create(request_packet);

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

                    // store the segmented packet:
                    packet_segments[i].packet=packet_aaa;

                    // now we can start a thread since the packet is globally accessable:
                    uint8_t *index = malloc(sizeof(uint8_t));
                    *index = i;
                    pthread_create(&tid[i], NULL, thread, index);
                }
                // Wait for all threads to finish
                for(int i = 0; i < THREADS; i++) {
                    void *returned;
                    pthread_join(tid[i], &returned); 
                    if (returned != NULL) {
                        answer = *(uint64_t *)returned;
                        // consider stopping all the other paths but doesnt really matter for later.
                    }
                }
                printf("All threads returned");
            }
            free(Hash_Entry_Ptr);

            if (send(client_fd, &answer, sizeof(answer), 0) < 0) {
                perror("send");
            }
            close(client_fd);
        }   
    }
    close(client_fd);
    close(server_fd);

    close(hash_table_cache_fd);
    return 0;
}