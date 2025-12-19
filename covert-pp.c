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
__attribute__((aligned(64))) uint64_t trojan_array[32 * 4096];
__attribute__((aligned(64))) uint64_t spy_array[4096];

/* This function provides an eviction set address, given the
 * base address of a trojan/spy array, the required cache
 * set ID, and way ID.
 *
 * TODO: Describe the algorithm to a TA
 *
 */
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

/* This function sets up a trojan/spy eviction set using the
 * function above.  The eviction set is essentially a linked
 * list that spans all ways of the conflicting cache set.
 *
 * i.e., way-0 -> way-1 -> ..... way-assoc -> NULL
 *
 */
void setup(uint64_t *base, int assoc) {
  uint64_t i, j;
  uint64_t *eviction_set_addr;
  uint64_t *tmp;

  // Prime the cache set by set (i.e., prime all lines in a set)
  for (i = 0; i < L1_NUM_SETS; i++) {
    eviction_set_addr = get_eviction_set_address(base, i, 0);
    for (int j = 1; j < assoc; j++) {
      // set *way  = way + 1
      // set way = way + 1
      tmp = get_eviction_set_address(base, i, j);
      *eviction_set_addr = (uint64_t)tmp;
      eviction_set_addr = tmp;
    }
    *eviction_set_addr = (uint64_t)NULL;
  }
}

/* TODO:
 *
 * This function implements the Trojan that sends a message
 * to the spy over the cache covert channel.  Note that the
 * message forgoes case sensitivity to maximize the covert
 * channel bandwidth.
 *
 * Your job is to use the right eviction set to mount an
 * appropriate PRIME+PROBE attack.  Remember that in both
 * attacks, we only need to time the spy and not the Trojan.
 *
 * Note that you may need to serialize execution wherever
 * appropriate.
 */

// Trojan is the sender. We don't time here.
// We have to access something in the trojan array that causes a cache
// replacement in `set`
void trojan(char byte) {
  int set;
  uint64_t *eviction_set_addr;

  // Capitalize the character
  if (byte >= 'a' && byte <= 'z') {
    byte -= 32;
  }
  // If the byte is a \n or \r use the last set
  if (byte == 10 || byte == 13) { // encode a new line
    set = 63;
  } else if (byte >= 32 && byte < 96) {
    // This assigns a set for all characters SPACE to _
    // But _ \r \n are all assigned to set 63? How to differentiate?
    set = (byte - 32);
    /*
    0 SPACE
    1 !
    2 "
    3 #
    4 $
    5 %
    6 &
    7 '
    8 (
    9 )
    10 *
    11 +
    12 ,
    13 -
    14 .
    15 /
    16 0
    17 1
    18 2
    19 3
    20 4
    21 5
    22 6
    23 7
    24 8
    25 9
    26 :
    27 ;
    28 <
    29 =
    30 >
    31 ?
    32 @
    33 A
    34 B
    35 C
    36 D
    37 E
    38 F
    39 G
    40 H
    41 I
    42 J
    43 K
    44 L
    45 M
    46 N
    47 O
    48 P
    49 Q
    50 R
    51 S
    52 T
    53 U
    54 V
    55 W
    56 X
    57 Y
    58 Z
    59 [
    60 \
    61 ]
    62 ^
    63 _ \r \n
* */
  } else {
    printf("pp trojan: unrecognized character %c\n", byte);
    exit(1);
  }

  eviction_set_addr = get_eviction_set_address(trojan_array, set, 0);
  while (eviction_set_addr != NULL) {
    eviction_set_addr = (uint64_t *)(*eviction_set_addr);
  }
  return;
}

/* TODO:
 *
 * This function implements the spy that receives a message
 * from the Trojan over the cache covert channel.  Evictions
 * are timed using appropriate hardware timestamp counters
 * and recorded in the eviction_counts array.  In particular,
 * only record evictions to the set that incurred the maximum
 * penalty in terms of its access time.
 *
 * Your job is to use the right eviction set to mount an
 * appropriate PRIME+PROBE attack.  Remember that in both
 * attacks, we only need to time the spy and not the Trojan.
 *
 * Note that you may need to serialize execution wherever
 * appropriate.
 */
void spy() {
  int i, max_set = 0, max_time = 0;
  uint64_t *eviction_set_addr;

  uint64_t start = 0, end = 0;

  int curr_time;
  // Probe the cache line by line and take measurements
  for (i = 0; i < L1_NUM_SETS; i++) {
    curr_time = 0;
    eviction_set_addr = get_eviction_set_address(spy_array, i, 0);
    while (eviction_set_addr != NULL) {
      CPUID();
      RDTSC(start);
      eviction_set_addr = (uint64_t *)(*eviction_set_addr);
      CPUID();
      RDTSC(end);
      curr_time += (end - start);
    }
    if (curr_time > max_time) {
      max_time = curr_time;
      max_set = i;
    }
  }
  eviction_counts[max_set]++;
}

int main() {
  FILE *in, *out;
  in = fopen("transmitted-secret.txt", "r");
  out = fopen("received-secret.txt", "w");

  int j, k;
  int max_count = 0, max_set = 0;

  // TODO: CONFIGURE THIS -- currently, 32*assoc to force eviction out of L2

  setup(trojan_array, 32 * ASSOCIATIVITY);

  setup(spy_array, ASSOCIATIVITY);

  for (;;) {
    char msg = fgetc(in);
    if (msg == EOF) {
      break;
    }
    // Repeat the same character SAMPLE times
    for (k = 0; k < SAMPLES; k++) {
      trojan(msg);
      spy();
    }
    for (j = 0; j < L1_NUM_SETS; j++) {
      if (eviction_counts[j] > max_count) {
        max_count = eviction_counts[j];
        max_set = j;
      }
      eviction_counts[j] = 0;
    }
    if (max_set >= 33 && max_set <= 59) {
      max_set += 32;
    } else if (max_set == 63) {
      max_set = -22;
    }
    printf("Received %c\n", 32 + max_set);
    fprintf(out, "%c", 32 + max_set);
    max_count = max_set = 0;
  }
  fclose(in);
  fclose(out);
}
