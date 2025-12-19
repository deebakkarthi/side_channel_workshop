#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef _MSC_VER
#include <intrin.h> /* for rdtscp and clflush */
#pragma optimize("gt", on)
#else
#include <x86intrin.h> /* for rdtscp and clflush */
#endif

// Access hardware timestamp counter
#define RDTSC(cycles) __asm__ volatile("rdtsc" : "=a"(cycles));

// Serialize execution
#define CPUID() asm volatile("CPUID" : : : "%rax", "%rbx", "%rcx", "%rdx");

// Flush a cache line
#define CLFLUSH(address) _mm_clflush(address);

#define SAMPLES 100 // TODO: CONFIGURE THIS

/*
 * All portal servers are equipped with Intel(R) Xeon(R) Silver 4208 CPUs.
 * These have 8 cores and 16 thread.
 * Catting  /sys/devices/system/cpu/cpu0/cache/index[0-3] shows
 *
 * | index| Type        | size   | level |
 * | -----|-------------|--------|-------|
 * | 0    | Data        | 32K    | 1     |
 * | 1    | Instruction | 32K    | 1     |
 * | 2    | Unified     | 1024K  | 2     |
 * | 3    | Unified     | 11264K | 3     |
 *
 * We want index0. Furthermore:
 * coherency_line_size 64
 * ways_of_associativity 8
 *
 * Each line is 64B long. We want byte addressability, so we will need 6 bits
 * to address inside the line.
 * We have 512 lines. The sets are 8 way associative. We will have 64 sets.
 * So we will need 64 bits for this too
 * * */
#define L1_CACHE_SIZE 32768 // /sys/devices/system/cpu/cpu0/cache/index0
#define LINE_SIZE 64
#define ASSOCIATIVITY 8

//  L1_NUM_SETS is 32768/(64 * 8) = 64
#define L1_NUM_SETS (L1_CACHE_SIZE / (LINE_SIZE * ASSOCIATIVITY))

/*
 *   +-----------------------------------------------+
 *   | w0  | w1  | w2  | w3  | w4  | w5  | w6  | w7  |
 *   +-----------------------------------------------+ ^
 *  0|     |     |     |     |     |     |     |     | |
 *  1|     |     |     |     |     |     |     |     | |
 *  2|     |     |     |     |     |     |     |     | |
 *  3|     |     |     |     |     |     |     |     | |
 *  4|     |     |     |     |     |     |     |     | |
 *  5|     |     |     |     |     |     |     |     | | 4096B
 *  .|     |     |     |     |     |     |     |     | |
 *  .|     |     |     |     |     |     |     |     | |
 *  .|     |     |     |     |     |     |     |     | |
 *  .|     |     |     |     |     |     |     |     | |
 * 63|     |     |     |     |     |     |     |     | |
 *   +-----------------------------------------------+ v
 *   <----------------------512B--------------------->
 *   <-64B->
 *
 *   Total size 32768B
 * */

#define NUM_OFFSET_BITS 6
#define NUM_INDEX_BITS 6
#define NUM_OFF_IND_BITS (NUM_OFFSET_BITS + NUM_INDEX_BITS)

/*
 * ADDR decomposition
 * +-------------------+-------+--------+
 * |        tag        | index | offset |
 * +-------------------+-------+--------+
 * |63               12|11 -  6|5  -   0|
 * +-------------------+-------+--------+
 * |    52 bits        |6 bits |6 bits  |
 * +-------------------+-------+--------+
 * <--------------64 bits--------------->
 * */

uint64_t eviction_counts[L1_NUM_SETS] = {0};
// 131072
__attribute__((aligned(64))) uint64_t trojan_array[32 * 4096];
__attribute__((aligned(64))) uint64_t spy_array[4096];

/* This function provides an eviction set address, given the
 * base address of a trojan/spy array, the required cache
 * set ID, and way ID.
 *
 * TODO: Describe the algorithm to a TA
 *
 */

uint get_index(uint64_t *addr) {
  return (uint64_t)addr >> NUM_INDEX_BITS & 0x3f;
}

uint64_t *get_eviction_set_address(uint64_t *base, int set, int way) {
  // Right shift by 12 to get the upper 52 tag bits
  uint64_t tag_bits = (((uint64_t)base) >> NUM_OFF_IND_BITS);
  // Right shift by NUM_OFFSET_BITS to remove the offset bits,
  // AND with 0x 0011 1111 to get the last 6 bits.
  int idx_bits = (((uint64_t)base) >> NUM_OFFSET_BITS) & 0x3f;

  // index of the base is less than the asked set
  // WAY is obtained by adding multiples of 4096 which is 64*64.
  // That is the next address with the same index (disregarding the offset
  // address which obviously have the same index)
  //
  //
  // Here tag_bits is cast to a unint64_t hence it is 64 bits. The upper bits
  // are zero. We can think of these left shift operations as just appending new
  // bits.
  //
  if (idx_bits <= set) {
    // If the requested set comes after the index of the base just append the
    // set to the tag with the appropriate offset
    return (
        uint64_t *)((((tag_bits << NUM_INDEX_BITS) + set) << NUM_OFFSET_BITS) +
                    (L1_NUM_SETS * LINE_SIZE * way));
  } else {
    // If the request set comes before the index of the base then we cannot just
    // append. Because we will be out of bounds. So add 64 and access the next
    // batch of sets
    return (uint64_t *)((((tag_bits << NUM_INDEX_BITS) + (L1_NUM_SETS + set))
                         << NUM_OFFSET_BITS) +
                        (L1_NUM_SETS * LINE_SIZE * way));
  }
}

int main() {
  for (int i = 0; i < sizeof(trojan_array) / sizeof(trojan_array[0]); i++) {
    trojan_array[i] = i;
  }
  for (int i = 0; i < sizeof(spy_array) / sizeof(spy_array[0]); i++) {
    spy_array[i] = i;
  }
  printf("Trojan base %p\n", trojan_array);
  printf("Spy base %p\n", spy_array);
  printf("Index of base trojan %d\n", get_index(trojan_array));
  printf("Index of base spy %d\n", get_index(spy_array));
  uint64_t *eviction_addr;

  for (int i = 0; i < ASSOCIATIVITY; i++) {
    eviction_addr = get_eviction_set_address(trojan_array, 10, i);
    printf("%p %ld\n", eviction_addr, *eviction_addr);
  }
  printf("--------\n");
  for (int i = 0; i < ASSOCIATIVITY; i++) {
    eviction_addr = get_eviction_set_address(spy_array, 10, i);
    printf("%p %ld\n", eviction_addr, *eviction_addr);
  }
}
