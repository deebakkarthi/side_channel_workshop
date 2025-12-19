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

#define NUM_SAMPLES 1000.0

//__attribute__ ((aligned (64))) uint64_t a[512];

__attribute__((aligned(64))) unsigned char a[32768] = {[0 ... 32677] = 69};

int main() {
  uint64_t start, end;
  uint64_t res = 0;

  for (int i = 0; i < 32768; i++) {
    CLFLUSH(&(a[i]));
  }

  for (int i = 0; i < 32768; i += 128) {

    CPUID();
    RDTSC(start);
    res = a[i];
    CPUID();
    RDTSC(end);
    printf("%d, %ld\n", i, end - start);
  }

  // uint64_t timing[64];
  // uint64_t res = 0;
  // uint64_t start, end;

  // for (int i = 0; i < 64; i++) {
  //   timing[i] = 0;
  // }

  // for (int i = 0; i < NUM_SAMPLES; i++) {
  //   for (int i = 0; i < 32768; i++) {
  //     CLFLUSH(&a[i]);
  //   }

  //  for (int i = 0; i < 64; i++) {
  //    CPUID();
  //    RDTSC(start);
  //    res = a[i * 64];
  //    CPUID();
  //    RDTSC(end);
  //    timing[i] += (end - start);
  //  }
  //}

  // for (int i = 0; i < 64; i++) {
  //   printf("%d,%f\n", i, (float)(timing[i] / NUM_SAMPLES));
  // }

  return 0;
}
