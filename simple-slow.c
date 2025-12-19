#include <math.h>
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

#define NUM_SAMPLES 10000.0

//__attribute__ ((aligned (64))) uint64_t a[512];

__attribute__((aligned(64))) unsigned char a[32768] = {[0 ... 32767] = 69};

long double avg(long double a[], int size) {
  float ret = 0;
  for (int i = 0; i < size; i++) {
    ret += a[i];
  }
  return ret / (long double)size;
}

int main() {

  uint64_t res = 0;
  uint64_t start, end;

  long double slow_timing[64] = {[0 ... 63] = 0};
  for (int i = 0; i < NUM_SAMPLES; i++) {
    // flush everything from the cache
    for (int i = 0; i < sizeof(a); i++) {
      CLFLUSH(&a[i]);
    }

    for (int i = 0; i < 64; i++) {
      CPUID();
      RDTSC(start);
      res ^= a[i * 64];
      CPUID();
      RDTSC(end);
      slow_timing[i] += (end - start) / NUM_SAMPLES;
    }
  }
  for (int i = 0; i < 64; i++) {
    printf("%d, %Lf\n", i, slow_timing[i]);
  }
  printf("%Lf\n", avg(slow_timing, 64));
  return 0;
}
