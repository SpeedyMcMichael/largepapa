#ifndef CPU_H
#define CPU_H

#include <stdint.h>

static inline uint64_t rdmsr(uint32_t msr) {
	uint32_t lo, hi;
	__asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr(uint32_t msr, uint64_t val) {
	__asm__ volatile ("wrmsr" : : "a"((uint32_t)val), "d"((uint32_t)(val >> 32)), "c"(msr));
}

// Interrupts off, returns the old rflags so irq_restore() can put it back.
// Nests fine. Enough of a lock while theres only one core.
static inline uint64_t irq_save(void) {
	uint64_t flags;
	__asm__ volatile ("pushfq; pop %0; cli" : "=r"(flags) : : "memory");
	return flags;
}

static inline void irq_restore(uint64_t flags) {
	if (flags & (1 << 9)) // IF
		__asm__ volatile ("sti" : : : "memory");
}

#endif
