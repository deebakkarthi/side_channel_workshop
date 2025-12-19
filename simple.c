#include <stdint.h>
#include <stdio.h>

#ifdef _MSC_VER
#include <intrin.h> /* for rdtscp and clflush */
#pragma optimize("gt", on)
#else
#include <x86intrin.h> /* for rdtscp and clflush */
#endif

#define RDTSC(cycles) __asm__ volatile("rdtsc" : "=a"(cycles));
#define CPUID() asm volatile("CPUID" : : : "%rax", "%rbx", "%rcx", "%rdx");
#define CLFLUSH(address) _mm_clflush(address);

#define NUM_SAMPLES 1000

//__attribute__ ((aligned (64))) uint64_t a[512];

__attribute__((aligned(64))) unsigned char a[32768] = {[0 ... 32767] = 69};

float avg(float a[], int size) {
  float ret = 0;
  for (int i = 0; i < size; i++) {
    ret += a[i];
  }
  return ret / size;
}

void bprintf(uint64_t a) {
  for (int i = 63; i >= 0; i--)
    printf("%ld", a >> i & 0x1);
  printf("\n");
}

int main() {

  float timing[64] = {0};
  uint64_t res = 0;
  uint64_t send = 0xf1923456789abcde;
  uint64_t start, end;

  for (int i = 0; i < 64; i++) {
    timing[i] = 0;
  }

  for (int i = 0; i < NUM_SAMPLES; i++) {

    // Make sure that these are not in the cache
    for (int i = 0; i < sizeof(a); i++) {
      CLFLUSH(&a[i]);
    }

    for (int i = 63; i >= 0; i--) {
      CPUID();
      RDTSC(start);
      if (send >> i & 0x1) {
        res ^= a[i * 64];
      }
      CPUID();
      RDTSC(end);
      timing[i] += (float)(end - start) / NUM_SAMPLES;
    }
  }

  bprintf(send);
  float avg_ = avg(timing, 64);
  for (int i = 63; i >= 0; i--) {
    if (timing[i] > avg_) {
      printf("1");
    } else {
      printf("0");
    }
  }
  printf("\n");

  return 0;
}
