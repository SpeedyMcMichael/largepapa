// physical page allocator: one bit per 4K page, 1 = taken, 0 = free
// turns interrupts off while it works, that wont be enough once theres a second core

#include <stdbool.h>
#include <limine.h>
#include "pmm.h"
#include "panic.h"
#include "kmsg.h"
#include "arch/amd64/cpu.h"

__attribute__((used, section(".limine_requests")))
static volatile struct limine_memmap_request memmap_request = {
	.id = LIMINE_MEMMAP_REQUEST_ID,
	.revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_hhdm_request hhdm_request = {
	.id = LIMINE_HHDM_REQUEST_ID,
	.revision = 0
};

uint64_t hhdm_offset;

static uint64_t *bitmap;
static size_t page_count;	// pages the bitmap covers
static size_t free_count;
static size_t next_hint;	// no free pages below this one

static bool page_taken(size_t page) {
	return bitmap[page / 64] & (1ULL << (page % 64));
}

static void mark_taken(size_t page) {
	bitmap[page / 64] |= 1ULL << (page % 64);
	free_count--;
}

static void mark_free(size_t page) {
	bitmap[page / 64] &= ~(1ULL << (page % 64));
	free_count++;
}

struct limine_memmap_response *pmm_memmap(void) {
	return memmap_request.response;
}

void pmm_init(void) {
	if (memmap_request.response == NULL)
		panic("limine gave us no memory map");
	if (hhdm_request.response == NULL)
		panic("limine gave us no HHDM");

	hhdm_offset = hhdm_request.response->offset;
	struct limine_memmap_entry **entries = memmap_request.response->entries;
	uint64_t entry_count = memmap_request.response->entry_count;

	// the bitmap only has to reach the end of the last usable chunk
	uint64_t top = 0;
	for (uint64_t i = 0; i < entry_count; i++) {
		if (entries[i]->type != LIMINE_MEMMAP_USABLE)
			continue;
		if (entries[i]->base + entries[i]->length > top)
			top = entries[i]->base + entries[i]->length;
	}
	page_count = top / PAGE_SIZE;

	size_t words = (page_count + 63) / 64;
	size_t bitmap_pages = (words * 8 + PAGE_SIZE - 1) / PAGE_SIZE;

	// no allocator to allocate the allocator with, so squat in the first chunk that fits
	uint64_t bitmap_phys = 0;
	for (uint64_t i = 0; i < entry_count; i++) {
		if (entries[i]->type == LIMINE_MEMMAP_USABLE
		 && entries[i]->base != 0
		 && entries[i]->length >= bitmap_pages * PAGE_SIZE) {
			bitmap_phys = entries[i]->base;
			break;
		}
	}
	if (bitmap_phys == 0)
		panic("no room for the page bitmap");
	bitmap = phys_to_virt(bitmap_phys);

	// everything starts taken, then only usable RAM gets freed, so holes and
	// firmware memory can never be handed out
	for (size_t i = 0; i < words; i++)
		bitmap[i] = ~0ULL;
	for (uint64_t i = 0; i < entry_count; i++) {
		if (entries[i]->type != LIMINE_MEMMAP_USABLE)
			continue;
		size_t first = entries[i]->base / PAGE_SIZE;
		for (size_t j = 0; j < entries[i]->length / PAGE_SIZE; j++)
			mark_free(first + j);
	}

	for (size_t i = 0; i < bitmap_pages; i++)
		mark_taken(bitmap_phys / PAGE_SIZE + i);
	if (!page_taken(0))
		mark_taken(0); // 0 means "out of memory"

	kmsg("page allocator up: %zu MiB free", free_count / (1024 * 1024 / PAGE_SIZE));
}

static uint64_t find_and_take(size_t count) {
	if (count == 0 || count > free_count)
		return 0;

	while (next_hint < page_count && page_taken(next_hint))
		next_hint++;

	size_t run = 0;
	for (size_t page = next_hint; page < page_count; page++) {
		if (page_taken(page)) {
			run = 0;
			continue;
		}
		if (++run < count)
			continue;

		size_t first = page + 1 - count;
		for (size_t i = 0; i < count; i++)
			mark_taken(first + i);

		return (uint64_t)first * PAGE_SIZE;
	}
	return 0; // enough pages, but not enough in a row
}

uint64_t pmm_alloc_pages(size_t count) {
	uint64_t flags = irq_save();
	uint64_t phys = find_and_take(count);
	irq_restore(flags);

	if (phys) {
		uint64_t *p = phys_to_virt(phys);
		for (size_t i = 0; i < count * PAGE_SIZE / sizeof(*p); i++)
			p[i] = 0;
	}
	return phys;
}

uint64_t pmm_alloc(void) {
	return pmm_alloc_pages(1);
}

void pmm_free_pages(uint64_t phys, size_t count) {
	size_t first = phys / PAGE_SIZE;

	if (phys == 0 || phys % PAGE_SIZE)
		panic("pmm: tried to free a bogus address");
	if (first >= page_count || count > page_count - first)
		panic("pmm: tried to free memory that doesnt exist");

	uint64_t flags = irq_save();
	for (size_t i = 0; i < count; i++) {
		if (!page_taken(first + i))
			panic("pmm: double free");
		mark_free(first + i);
	}
	if (count && first < next_hint)
		next_hint = first;
	irq_restore(flags);
}

void pmm_free(uint64_t phys) {
	pmm_free_pages(phys, 1);
}

size_t pmm_free_count(void) {
	return free_count;
}
