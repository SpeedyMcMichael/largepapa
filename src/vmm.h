#ifndef VMM_H
#define VMM_H

#include <stdbool.h>
#include <stdint.h>

// Mappings are read-only, kernel-only and no-execute unless you ask otherwise
#define VMM_WRITE	(1 << 0)
#define VMM_EXEC	(1 << 1)
#define VMM_USER	(1 << 2)	// lower half only
#define VMM_WC		(1 << 3)	// write-combining, for framebuffers
#define VMM_UNCACHED	(1 << 4)	// for MMIO

// An address space is just the physical address of its PML4.
// The upper half (kernel) is shared between all of them.
extern uint64_t kernel_space;

void vmm_init(void); // needs pmm_init() first

uint64_t vmm_new_space(void); // empty lower half, 0 = out of memory
void vmm_switch(uint64_t space);

// One 4K page at a time. false = out of memory. Mapping over something panics.
bool vmm_map(uint64_t space, uint64_t virt, uint64_t phys, unsigned flags);
// Returns the physical page so you can free it, 0 if nothing was mapped
uint64_t vmm_unmap(uint64_t space, uint64_t virt);
// Virtual -> physical by walking the tables, false if it isnt mapped
bool vmm_translate(uint64_t space, uint64_t virt, uint64_t *phys);

// For MMIO and firmware tables: make sure physical memory is mapped at its HHDM
// address and return that. Anything already mapped there keeps its old flags.
void *vmm_map_phys(uint64_t phys, uint64_t length, unsigned flags);

#endif
