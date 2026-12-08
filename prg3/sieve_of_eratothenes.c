#define _POSIX_C_SOURCE 200809L // to allow proper clock version in wsl

#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdbool.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <stdatomic.h>

#define MAX_THREAD_COUNT 32
#define PRIME_CEILING 500000

// set actual search space size based off PRIME_CEILING mod 8
#define BYTE_COUNT ((PRIME_CEILING / 8) + (PRIME_CEILING % 8 != 0))

struct SieveArgs {
    atomic_uchar *search_space;
    uint16_t thread_index;
    bool verbose;
};

struct DisplayArgs {
    atomic_uchar *search_space;
    bool verbose;
};

pthread_mutex_t prime_advancer_lock = PTHREAD_MUTEX_INITIALIZER;
uint64_t current_prime = 2;
_Atomic uint64_t seive_indices[MAX_THREAD_COUNT] = {PRIME_CEILING}; // atomic array where every thread logs their current progress

// Helper Functions
void set_index(atomic_uchar *search_space, uint64_t non_prime);
bool get_value(atomic_uchar *search_space, uint64_t index);
uint64_t find_next_prime_index(atomic_uchar *search_space, uint64_t start_index);

// Thread Functions 
void *display_worker(void *args);
void *seive_worker(void *args);

// function to perform one sieve
int sieve_of_eratothenes(uint16_t thread_count, bool verbose);

int main(void) {

    // print title and description
    printf("------------------------ Sieve of Eratothenes ------------------------\n");
    printf("  This program runs multiple threads to process a block of integers \n");
    printf("  using the sieve of eratothenes to filter out the none prime number.\n");
    int thread_count;
    printf("Please enter the number of threads to use: ");
    scanf("%d", &thread_count);

    return sieve_of_eratothenes(thread_count, true);
}


// the main function handles declarations and thread creation
int sieve_of_eratothenes(uint16_t thread_count, bool verbose) {

    // initialize the seive_inidices high so they don't block the starting threads
    for (uint64_t i = 0; i < MAX_THREAD_COUNT; i++) {
        seive_indices[i] = PRIME_CEILING + 1;
    }

    // allocate search space (using one bit to represent every whole number up to and including the PRIME_CEILING)
    // I use an atomic data structure that prevents accessing a single byte from multiple threads at the same time.
    atomic_uchar *search_space = calloc(BYTE_COUNT, sizeof(atomic_uchar));
    if (search_space == NULL) {
        perror("calloc");
        return 1;
    }
    for (size_t i = 0; i < BYTE_COUNT; ++i) {
        atomic_init(&search_space[i], 0);
    }

    search_space[0] |= 0x03; // set bits 0 and 1 because by definition 0 and 1 are not prime.

    struct timespec start, mid, end;
    if (clock_gettime(CLOCK_MONOTONIC, &start) == -1) {
        perror("clock_gettime");
        return 1;
    }

    pthread_t threads[MAX_THREAD_COUNT];
    struct SieveArgs args[MAX_THREAD_COUNT];
    // create sieve threads 
    for (uint16_t i = 0; i < thread_count; i++) {
        args[i].search_space = search_space;
        args[i].thread_index = i;
        args[i].verbose = verbose;

        int result = pthread_create(&threads[i], NULL, seive_worker, &args[i]);
        if (result != 0) {
            printf("\nThread %" PRIu16 " Creation Failed\n", i);
            return 1;
        }
    }

    // wait for all sieve threads to finish
    for (uint16_t i = 0; i < thread_count; i++) {
        pthread_join(threads[i], NULL);
    }

    if (clock_gettime(CLOCK_MONOTONIC, &mid) == -1) {
        perror("clock_gettime");
        return 1;
    }
    double mid_seconds = (double)(mid.tv_sec - start.tv_sec) + (double)(mid.tv_nsec - start.tv_nsec) / 1e9;
    printf("\nProgram Sieve run time: %.9f\n", mid_seconds);

    // run display thread
    pthread_t display_thread;
    struct DisplayArgs arg = {search_space, verbose};
    int result = pthread_create(&display_thread, NULL, display_worker, &arg);
    if (result != 0) {
        printf("\nDisplay Thread Creation Failed\n");
        return 1;
    }
    pthread_join(display_thread, NULL);
    
    free(search_space);

    if (clock_gettime(CLOCK_MONOTONIC, &end) == -1) {
        perror("clock_gettime");
        return 1;
    }

    double seconds = (double)(end.tv_sec - start.tv_sec) + (double)(end.tv_nsec - start.tv_nsec) / 1e9;

    printf("\nProgram total run time: %.9f\n", seconds);
}


// Since this thread prints the summary of the first primes under 1000 and 1000^2 > 500,000
// it is executed only after all the sieve threads finish. This means despite it being
// a separate thread it still is not parallel with the other threads.
void *display_worker(void *args) {
    
    printf("\nDisplay Thread started successfully.\n");

    struct DisplayArgs *sieve_args = args;
    atomic_uchar *search_space = sieve_args->search_space;
    bool verbose = sieve_args->verbose;
    uint8_t newline_counter = 0;

    if (verbose) printf("\nPrinting primes under 1000:\n");
    for (uint64_t display_index = 2; display_index <= 1000; display_index++) {
        // is current display index prime
        if (newline_counter >= 12) {
            printf("\n");
            newline_counter = 0;
        }
        if (!get_value(search_space, display_index) && verbose) {
            printf("%" PRIu64 " ", display_index);
            newline_counter++;
        }
    }

    // then, count primes byte by byte
    uint64_t prime_count = 0;
    for (uint64_t i = 0; i < BYTE_COUNT; i++) {
        prime_count += (8 - __builtin_popcount((unsigned int)search_space[i]));
    }
    if (verbose) printf("\nPrime Count: %" PRIu64 "\n", prime_count);
    return NULL;
}


void *seive_worker(void *args) {

    struct SieveArgs *sieve_args = args;
    atomic_uchar *search_space = sieve_args->search_space;
    uint16_t thread_index = sieve_args->thread_index;
    bool verbose = sieve_args->verbose;

    
    if (verbose) printf("\nSieve Worker Thread %" PRIu16 " started successfully.\n", thread_index+1);

    while (true) {
        uint64_t cur_thread_prime = 0;
        // find true current prime
        pthread_mutex_lock(&prime_advancer_lock);
        while(true) {
            if (current_prime > PRIME_CEILING) {
                seive_indices[thread_index] = PRIME_CEILING + 1;
                pthread_mutex_unlock(&prime_advancer_lock);
                return NULL;
            }

            // check if current prime has been checked for all active threads
            for (int8_t i = 0; i < MAX_THREAD_COUNT; i++) {
                if (seive_indices[i] <= current_prime) {
                    // restart for loop check and then let other threads run a little longer
                    i = -1; 
                    sched_yield();
                }
            }

            // if prime found exit while loop
            if (!get_value(search_space, current_prime)) {
                seive_indices[thread_index] = current_prime * current_prime;
                cur_thread_prime = current_prime;

                // advance to next possible prime after it
                current_prime = find_next_prime_index(search_space, current_prime);
                break;
            };

            // otherwise find next prime and retry
            current_prime = find_next_prime_index(search_space, current_prime);
        }
        pthread_mutex_unlock(&prime_advancer_lock);
    
        // next, seive all the multiples of the current prime that haven't already been checked.

        // every multiple of the current prime to any previous number would have already been removed
        // so start at prime^2.

        // sieve thread display requirement
        if (cur_thread_prime < 1000) {
            if (verbose) printf("Thread %" PRIu16 " processing prime number %" PRIu64 ".\n", thread_index+1, cur_thread_prime);
        }

        // only check odds if not currently 2 (so start at the first odd)
        if (cur_thread_prime != 2) seive_indices[thread_index] += (cur_thread_prime % 2 == 0);
        else cur_thread_prime = 1; // the prime is set to 1 when searching for multiples of 2 due to the automatic indexing by 2x the prime.

        // once no sieving is possible at an index, all indices after this also won't contribute to sieving this range.
        if (seive_indices[thread_index] > (BYTE_COUNT * 8)) {
            pthread_mutex_lock(&prime_advancer_lock);
            seive_indices[thread_index] = current_prime = PRIME_CEILING + 1; // all threads finish after their current sieve.
            pthread_mutex_unlock(&prime_advancer_lock);
            return NULL;
        };

        // perform seive
        while (seive_indices[thread_index] < BYTE_COUNT * 8) {
            set_index(search_space, seive_indices[thread_index]);
            seive_indices[thread_index] += cur_thread_prime * 2;
        }
    }
}



// helper methods for bit manipulation in search space. (set_index, get_value, find_next_prime_index)

void set_index(atomic_uchar *search_space, uint64_t non_prime) {
    search_space[non_prime / 8] |= (unsigned char)(1 << (non_prime % 8));
}

bool get_value(atomic_uchar *search_space, uint64_t index) {
    uint8_t byte = search_space[index / 8];
    byte &= (unsigned char)(1 << (index % 8));
    if (byte == 0) return false;
    else return true;
}

// start index is not searched (it is assumed to be the index of the last prime)
// does not validate that every thread has passed this next prime
uint64_t find_next_prime_index(atomic_uchar *search_space, uint64_t start_index) {

    uint8_t start_byte = search_space[start_index / 8]; // actual byte from search space
    uint8_t start_mask = (uint8_t)(1 << ((start_index % 8) + 1)); // prime's bit location within it's byte shifted left by 1
    uint64_t current_index = start_index + 1;

    // index through first byte and check for potential next primes
    for (uint8_t mask = start_mask; mask != 0; mask <<= 1) {
        if ((start_byte & mask) == 0) {
            // prime found
            return current_index;
        }
        current_index++;
    }

    current_index = (start_index - (start_index % 8)) + 8; // set index to next byte

    // loop through bytes after the starting index's byte
    for (uint64_t i = (start_index / 8)+1; i < BYTE_COUNT; i++) {
        uint8_t cur_byte = search_space[i];
        if (cur_byte != 255) {
            // found next potential prime's byte
            // loop through each bit in this byte to locate the potential prime
            for (uint8_t mask = 1; mask != 0; mask <<= 1) {
                if ((cur_byte & mask) == 0) {
                    // prime found
                    return current_index;
                }
                current_index++;
            }
        }
        current_index += 8;
    }
    return PRIME_CEILING+1; // if no primes left
}