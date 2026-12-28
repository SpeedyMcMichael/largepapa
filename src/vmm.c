// page tables (4-level). replaces the ones limine booted us with

#include <stddef.h>
#include <limine.h>
#include "vmm.h"
#include "pmm.h"
#include "kmsg.h"
#include "panic.h"

#define PTE_PRESENT	(1ULL << 0)
#define PTE_WRITE	(1ULL << 1)
#define PTE_USER	(1ULL << 2)
#define PTE_PWT		(1ULL << 3)
#define PTE_PCD		(1ULL << 4)
#define PTE_LARGE	(1ULL << 7)	// 2M page, only in a level 2 entry
#define PTE_PAT_4K	(1ULL << 7)	// same bit, different meaning. thanks intel
#define PTE_PAT_2M	(1ULL << 12)
#define PTE_NX		(1ULL << 63)
#define PTE_ADDR	0x000FFFFFFFFFF000ULL

#define LARGE_SIZE	0x200000ULL
#define LOWER_HALF_END	0x0000800000000000ULL
#define UPPER_HALF	0xFFFF800000000000ULL

#define MSR_PAT		0x277
#define MSR_EFER	0xC0000080
#define EFER_NXE	(1ULL << 11)
#define CR0_WP		(1ULL << 16)
#define CR4_LA57	(1ULL << 12)

// slots 0-7: WB WT UC- UC WP WC UC- UC. same as limine's, but now its ours
#define PAT_VALUE	0x0007010500070406ULL

__attribute__((used, section(".limine_requests")))
static volatile struct limine_executable_address_request kaddr_request = {
	.id = LIMINE_EXECUTABLE_ADDRESS_REQUEST_ID,
	.revision = 0
};

// from linker.lds, only their addresses mean anything
extern char __requests_start[], __text_start[], __rodata_start[], __data_start[], __kernel_end[];

uint64_t kernel_space;

static uint64_t rdmsr(uint32_t msr) {
	uint32_t lo, hi;
	__asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return ((uint64_t)hi << 32) | lo;
}

static void wrmsr(uint32_t msr, uint64_t val) {
	__asm__ volatile ("wrmsr" : : "a"((uint32_t)val), "d"((uint32_t)(val >> 32)), "c"(msr));
}

static uint64_t read_cr3(void) {
	uint64_t cr3;
	__asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
	return cr3 & PTE_ADDR;
}

static uint64_t pte_bits(unsigned flags, bool large) {
	uint64_t bits = PTE_PRESENT;

	if (flags & VMM_WRITE)
		bits |= PTE_WRITE;
	if (flags & VMM_USER)
		bits |= PTE_USER;
	if (!(flags & VMM_EXEC))
		bits |= PTE_NX;
	if (flags & VMM_WC) // PAT slot 5
		bits |= PTE_PWT | (large ? PTE_PAT_2M : PTE_PAT_4K);
	else if (flags & VMM_UNCACHED) // PAT slot 3
		bits |= PTE_PWT | PTE_PCD;
	if (large)
		bits |= PTE_LARGE;
	return bits;
}

// Find the entry for virt at *level (1 = 4K page, 2 = 2M page). Stops early and
// updates *level if a 2M page is in the way. NULL = missing table (or no memory
// for one, if create is set).
static uint64_t *walk(uint64_t space, uint64_t virt, int *level, bool create) {
	uint64_t *table = phys_to_virt(space);

	for (int l = 4; ; l--) {
		uint64_t *entry = &table[(virt >> (12 + 9 * (l - 1))) & 511];
		if (l == *level)
			return entry;

		if (!(*entry & PTE_PRESENT)) {
			uint64_t next;
			if (!create || !(next = pmm_alloc()))
				return NULL;
			// permissive up here, the last level is what decides
			*entry = next | PTE_PRESENT | PTE_WRITE
			       | (virt < LOWER_HALF_END ? PTE_USER : 0);
		} else if (l == 2 && (*entry & PTE_LARGE)) {
			*level = l;
			return entry;
		}
		table = phys_to_virt(*entry & PTE_ADDR);
	}
}

static void check_virt(uint64_t virt) {
	if (virt % PAGE_SIZE)
		panic("vmm: address isnt page aligned");
	if (virt >= LOWER_HALF_END && virt < UPPER_HALF)
		panic("vmm: non-canonical address");
}

bool vmm_map(uint64_t space, uint64_t virt, uint64_t phys, unsigned flags) {
	int level = 1;

	check_virt(virt);
	if (phys & ~PTE_ADDR)
		panic("vmm: bogus physical address");
	if ((flags & VMM_USER) && virt >= UPPER_HALF)
		panic("vmm: tried to give userland a piece of the kernel");

	uint64_t *entry = walk(space, virt, &level, true);
	if (entry == NULL)
		return false;
	if (*entry & PTE_PRESENT)
		panic("vmm: something is already mapped there");
	*entry = phys | pte_bits(flags, false);
	return true;
}

uint64_t vmm_unmap(uint64_t space, uint64_t virt) {
	int level = 1;

	check_virt(virt);
	uint64_t *entry = walk(space, virt, &level, false);
	if (entry == NULL || !(*entry & PTE_PRESENT))
		return 0;
	if (level != 1)
		panic("vmm: tried to unmap a chunk of a 2M page");

	uint64_t phys = *entry & PTE_ADDR;
	*entry = 0;
	__asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory"); // this core only
	return phys;
}

bool vmm_translate(uint64_t space, uint64_t virt, uint64_t *phys) {
	int level = 1;

	if (virt >= LOWER_HALF_END && virt < UPPER_HALF)
		return false;
	uint64_t *entry = walk(space, virt, &level, false);
	if (entry == NULL || !(*entry & PTE_PRESENT))
		return false;

	uint64_t size = level == 2 ? LARGE_SIZE : PAGE_SIZE;
	*phys = (*entry & PTE_ADDR & ~(size - 1)) | (virt & (size - 1));
	return true;
}

uint64_t vmm_new_space(void) {
	uint64_t space = pmm_alloc();
	if (space == 0)
		return 0;

	uint64_t *from = phys_to_virt(kernel_space);
	uint64_t *to = phys_to_virt(space);
	for (int i = 256; i < 512; i++)
		to[i] = from[i];
	return space;
}

void vmm_switch(uint64_t space) {
	__asm__ volatile ("mov %0, %%cr3" : : "r"(space) : "memory");
}

// Map physical memory at the HHDM, with 2M pages wherever they fit
static void map_direct(uint64_t base, uint64_t length, unsigned flags) {
	uint64_t phys = base & ~(uint64_t)(PAGE_SIZE - 1);
	uint64_t end = (base + length + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);

	while (phys < end) {
		uint64_t virt = phys + hhdm_offset;

		if (phys % LARGE_SIZE == 0 && virt % LARGE_SIZE == 0 && end - phys >= LARGE_SIZE) {
			int level = 2;
			uint64_t *entry = walk(kernel_space, virt, &level, true);
			if (entry == NULL)
				panic("vmm: no memory for page tables");
			if (!(*entry & PTE_PRESENT)) {
				*entry = phys | pte_bits(flags, true);
				phys += LARGE_SIZE;
				continue;
			}
		}

		int level = 1;
		uint64_t *entry = walk(kernel_space, virt, &level, true);
		if (entry == NULL)
			panic("vmm: no memory for page tables");
		// firmware entries can share a page after rounding, first one wins
		if (!(*entry & PTE_PRESENT))
			*entry = phys | pte_bits(flags, false);
		phys += PAGE_SIZE;
	}
}

static void map_kernel(const char *start, const char *end, unsigned flags) {
	uint64_t slide = kaddr_request.response->physical_base - kaddr_request.response->virtual_base;

	for (uint64_t virt = (uint64_t)start; virt < (uint64_t)end; virt += PAGE_SIZE) {
		if (!vmm_map(kernel_space, virt, virt + slide, flags))
			panic("vmm: no memory for page tables");
	}
}

void vmm_init(void) {
	uint64_t cr0, cr4;
	size_t free_before = pmm_free_count();

	if (kaddr_request.response == NULL)
		panic("limine wont say where it put the kernel");
	__asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
	if (cr4 & CR4_LA57)
		panic("vmm: booted with 5-level paging, we only do 4");

	kernel_space = pmm_alloc();
	if (kernel_space == 0)
		panic("vmm: no memory for page tables");

	// Fill in the whole upper half of the PML4 now. New spaces copy these entries,
	// so later kernel mappings show up in every space on their own.
	uint64_t *pml4 = phys_to_virt(kernel_space);
	for (int i = 256; i < 512; i++) {
		uint64_t table = pmm_alloc();
		if (table == 0)
			panic("vmm: no memory for page tables");
		pml4[i] = table | PTE_PRESENT | PTE_WRITE;
	}

	for (uint64_t i = 0; i < pmm_memmap()->entry_count; i++) {
		struct limine_memmap_entry *e = pmm_memmap()->entries[i];
		if (e->type == LIMINE_MEMMAP_RESERVED || e->type == LIMINE_MEMMAP_BAD_MEMORY)
			continue;
		map_direct(e->base, e->length,
		           VMM_WRITE | (e->type == LIMINE_MEMMAP_FRAMEBUFFER ? VMM_WC : 0));
	}

	// nothing in the kernel's own mapping is both writable and executable
	map_kernel(__requests_start, __text_start, VMM_WRITE);
	map_kernel(__text_start, __rodata_start, VMM_EXEC);
	map_kernel(__rodata_start, __data_start, 0);
	map_kernel(__data_start, __kernel_end, VMM_WRITE);

	wrmsr(MSR_EFER, rdmsr(MSR_EFER) | EFER_NXE);	// or the NX bit is a reserved bit fault
	wrmsr(MSR_PAT, PAT_VALUE);
	__asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
	__asm__ volatile ("mov %0, %%cr0" : : "r"(cr0 | CR0_WP)); // read-only applies to ring 0 too

	vmm_switch(kernel_space);
	if (read_cr3() != kernel_space)
		panic("vmm: cr3 didnt stick");

	kmsg("page tables initialized: PML4 at %p, %zu KiB of tables",
	     (void *)kernel_space, (free_before - pmm_free_count()) * PAGE_SIZE / 1024);
}
