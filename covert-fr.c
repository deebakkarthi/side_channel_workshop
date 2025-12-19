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

#define SAMPLES 10 // TODO: CONFIGURE THIS

// Hint: You can find these by looking up entries in
// /sys/devices/system/cpu/cpu0/cache
#define L1_CACHE_SIZE 32768
#define LINE_SIZE 64
#define ASSOCIATIVITY 8

#define L1_NUM_SETS (L1_CACHE_SIZE / (LINE_SIZE * ASSOCIATIVITY))

#define NUM_OFFSET_BITS 6
#define NUM_INDEX_BITS 6
#define NUM_OFF_IND_BITS (NUM_OFFSET_BITS + NUM_INDEX_BITS)

uint64_t eviction_counts[L1_NUM_SETS] = {0};
__attribute__((aligned(64))) unsigned char shared_array[L1_CACHE_SIZE];

char *get_eviction_set_address(char *base, int set, int way) {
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
    return (char *)((((tag_bits << NUM_INDEX_BITS) + set) << NUM_OFFSET_BITS) +
                    (L1_NUM_SETS * LINE_SIZE * way));
  } else {
    // If the request set comes before the index of the base then we cannot just
    // append. Because we will be out of bounds. So add 64 and access the next
    // batch of sets
    return (char *)((((tag_bits << NUM_INDEX_BITS) + (L1_NUM_SETS + set))
                     << NUM_OFFSET_BITS) +
                    (L1_NUM_SETS * LINE_SIZE * way));
  }
}

/* TODO:
 *
 * This function implements the Trojan that sends a message
 * to the spy over the cache covert channel.  Note that the
 * message forgoes case sensitivity to maximize the covert
 * channel bandwidth.
 *
 * Your job is to flush the right line to mount an
 * appropriate FLUSH+RELOAD attack.  Remember
 * that in both these attacks, we only need to time the spy
 * and not the trojan.
 *
 * Note that you may need to serialize execution wherever
 * appropriate.
 */
void trojan(char byte) {
  int set;

  if (byte >= 'a' && byte <= 'z') {
    byte -= 32;
  }
  if (byte == 10 || byte == 13) { // encode a new line
    set = 63;
  } else if (byte >= 32 && byte < 96) {
    set = (byte - 32);
  } else {
    printf("fr trojan: unrecognized character %c\n", byte);
    exit(1);
  }

  /* TODO:
   * Your attack code goes in here.
   *
   */

  // Flush all addresses belonging to this set
  for (int i = 0; i < ASSOCIATIVITY; i++) {
    CLFLUSH(get_eviction_set_address(shared_array, set, i));
  }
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
 * Your job is to the reload each line and gather measurements
 * to identify the line flushed by the Trojan.  Remember
 * that in both attacks, we only need to time the spy
 * and not the Trojan.
 *
 * Note that you may need to serialize execution wherever
 * appropriate.
 */
void spy() {
  int i, max_set = 0, max_time = 0;

  uint64_t start = 0, end = 0;

  char *eviction_set;
  char tmp;
  int curr_time;

  // Reload the cache line by line and take measurements
  for (i = 0; i < L1_NUM_SETS; i++) {
    curr_time = 0;
    for (int j = 0; j < ASSOCIATIVITY; j++) {
      eviction_set = get_eviction_set_address(shared_array, i, j);
      CPUID();
      RDTSC(start);
      tmp ^= *eviction_set;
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

  for (;;) {
    char msg = fgetc(in);
    if (msg == EOF) {
      break;
    }
    printf("Sending %c ", msg);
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
    printf("Receiving %c\n", 32 + max_set);
    fprintf(out, "%c", 32 + max_set);
    max_count = max_set = 0;
  }
  fclose(in);
  fclose(out);
}
