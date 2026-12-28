#ifndef PMM_H
#define PMM_H

#include <stddef.h>
#include <stdint.h>

#define PAGE_SIZE 4096

// Limine maps physical memory at this offset (the HHDM), set by pmm_init()
extern uint64_t hhdm_offset;

// only good for RAM. MMIO (APIC etc) isnt in the HHDM, that needs its own mapping
static inline void *phys_to_virt(uint64_t phys) {
	return (void *)(phys + hhdm_offset);
}

static inline uint64_t virt_to_phys(const void *virt) { // HHDM pointers only, NOT kernel symbols
	return (uint64_t)virt - hhdm_offset;
}

void pmm_init(void);

// These all deal in PHYSICAL addresses, use phys_to_virt() to touch the memory.
// Pages come zeroed. 0 = out of memory (page 0 never gets handed out).
uint64_t pmm_alloc(void);
uint64_t pmm_alloc_pages(size_t count); // physically contiguous
void pmm_free(uint64_t phys);
void pmm_free_pages(uint64_t phys, size_t count);

size_t pmm_free_count(void); // in pages

struct limine_memmap_response *pmm_memmap(void); // the raw map from limine

#endif
