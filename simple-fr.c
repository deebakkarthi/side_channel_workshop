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

#define NUM_SAMPLES 100.0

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

  float timing[64] = {[0 ... 63] = 0};
  uint64_t res = 0;
  uint64_t send = 0x0000000000000000;
  uint64_t start, end;

  float slow_timing[64] = {[0 ... 63] = 0};
  for (int i = 0; i < NUM_SAMPLES; i++) {
    for (int i = 0; i < 32768; i++) {
      CLFLUSH(&a[i]);
    }

    for (int i = 63; i >= 0; i--) {
      CPUID();
      RDTSC(start);
      res ^= a[i * 64];
      CPUID();
      RDTSC(end);
      slow_timing[i] += (end - start) / NUM_SAMPLES;
    }
  }

  float fast_timing[64] = {[0 ... 63] = 0};
  for (int i = 0; i < 32768; i++) {
    res ^= a[i];
  }
  for (int i = 0; i < NUM_SAMPLES; i++) {

    for (int i = 63; i >= 0; i--) {
      CPUID();
      RDTSC(start);
      res ^= a[i * 64];
      CPUID();
      RDTSC(end);
      fast_timing[i] += (end - start) / NUM_SAMPLES;
    }
  }

  float threshold[64];
  for (int i = 0; i < 64; i++) {
    threshold[i] = (slow_timing[i] + fast_timing[i]) / 2;
  }

  for (int i = 0; i < NUM_SAMPLES; i++) {
    // flush everything
    for (int i = 0; i < 32768; i++) {
      CLFLUSH(&a[i]);
    }
    // Secret
    for (int i = 63; i >= 0; i--) {
      if (send >> i & 0x1) {
        res ^= a[i * 64];
      }
    }

    // Try to access again to find out the sets that were accessed
    for (int i = 63; i >= 0; i--) {
      CPUID();
      RDTSC(start);
      res ^= a[i * 64];
      CPUID();
      RDTSC(end);
      timing[i] += (end - start) / NUM_SAMPLES;
    }
  }
  for (int i = 63; i >= 0; i--) {
    printf("%d, %f,%f, %f,  %f, %f\n", i, timing[i],slow_timing[i], fast_timing[i],fabs(timing[i] - slow_timing[i]),
           fabs(fast_timing[i] - timing[i]));
  }
  bprintf(send);
  for (int i = 63; i >= 0; i--) {
    printf("%d", fabs(timing[i] - slow_timing[i]) >=
                     fabs(fast_timing[i] - timing[i]));
  }
  printf("\n");
  return 0;
}
