// kernel heap. small stuff gets carved out of 4K pages, one size per page.
// big stuff gets its own run of pages. both start with a header, so kfree()
// just rounds the pointer down to the page to find out what it's looking at

#include <stdbool.h>
#include <stdint.h>
#include "kmalloc.h"
#include "pmm.h"
#include "panic.h"
#include "arch/amd64/cpu.h"

#define MAGIC_SMALL	0x50415041	// "PAPA"
#define MAGIC_BIG	0x4C415247	// "LARG"
#define MIN_SHIFT	4		// 16 bytes
#define MAX_SHIFT	10		// 1024 bytes, past that you get whole pages

struct free_slot {
	struct free_slot *next;
};

struct header {
	uint32_t magic;
	uint16_t shift;			// small: slot size is 1 << shift
	uint16_t used;			// small: slots handed out
	union {
		struct free_slot *free;	// small
		size_t pages;		// big
	};
	struct header *prev, *next;	// small: other pages of this size with room
} __attribute__((aligned(16)));

static struct header *partial[MAX_SHIFT + 1]; // pages with at least one free slot

static void list_add(struct header *h) {
	h->prev = NULL;
	h->next = partial[h->shift];
	if (h->next)
		h->next->prev = h;
	partial[h->shift] = h;
}

static void list_remove(struct header *h) {
	if (h->prev)
		h->prev->next = h->next;
	else
		partial[h->shift] = h->next;
	if (h->next)
		h->next->prev = h->prev;
}

static struct header *new_small_page(int shift) {
	uint64_t phys = pmm_alloc();
	if (phys == 0)
		return NULL;

	struct header *h = phys_to_virt(phys);
	h->magic = MAGIC_SMALL;
	h->shift = shift;

	size_t size = (size_t)1 << shift;
	size_t count = (PAGE_SIZE - sizeof(*h)) / size;
	for (size_t i = count; i > 0; i--) { // backwards so they come out in order
		struct free_slot *s = (void *)((char *)(h + 1) + (i - 1) * size);
		s->next = h->free;
		h->free = s;
	}
	list_add(h);
	return h;
}

void *kmalloc(size_t size) {
	if (size == 0 || size > SIZE_MAX - 2 * PAGE_SIZE)
		return NULL;

	if (size > (1 << MAX_SHIFT)) {
		size_t pages = (size + sizeof(struct header) + PAGE_SIZE - 1) / PAGE_SIZE;
		uint64_t phys = pmm_alloc_pages(pages);
		if (phys == 0)
			return NULL;
		struct header *h = phys_to_virt(phys);
		h->magic = MAGIC_BIG;
		h->pages = pages;
		return h + 1;
	}

	int shift = MIN_SHIFT;
	while (((size_t)1 << shift) < size)
		shift++;

	uint64_t flags = irq_save();
	struct free_slot *s = NULL;
	struct header *h = partial[shift];
	if (h == NULL)
		h = new_small_page(shift);
	if (h) {
		s = h->free;
		h->free = s->next;
		h->used++;
		if (h->free == NULL)
			list_remove(h); // full, kfree() puts it back
	}
	irq_restore(flags);
	return s;
}

static struct header *get_header(void *ptr) {
	struct header *h = (void *)((uint64_t)ptr & ~(uint64_t)(PAGE_SIZE - 1));
	size_t offset = (char *)ptr - (char *)(h + 1);

	if ((h->magic == MAGIC_BIG && offset == 0)
	 || (h->magic == MAGIC_SMALL && offset % ((size_t)1 << h->shift) == 0))
		return h;
	panic("kmalloc: that pointer isnt from kmalloc (or the heap got stomped on)");
}

void kfree(void *ptr) {
	if (ptr == NULL)
		return;

	uint64_t flags = irq_save();
	struct header *h = get_header(ptr);

	if (h->magic == MAGIC_BIG) {
		h->magic = 0; // so a double free gets caught
		pmm_free_pages(virt_to_phys(h), h->pages);
		irq_restore(flags);
		return;
	}

	for (struct free_slot *s = h->free; s; s = s->next) {
		if (s == ptr)
			panic("kmalloc: double free");
	}

	bool was_full = h->free == NULL;
	struct free_slot *s = ptr;
	s->next = h->free;
	h->free = s;
	h->used--;
	if (was_full)
		list_add(h);

	// give empty pages back, but keep one around so we dont thrash
	if (h->used == 0 && (h->prev || h->next)) {
		list_remove(h);
		h->magic = 0;
		pmm_free(virt_to_phys(h));
	}
	irq_restore(flags);
}

void *kzalloc(size_t size) {
	void *ptr = kmalloc(size);
	if (ptr)
		__builtin_memset(ptr, 0, size);
	return ptr;
}

void *krealloc(void *ptr, size_t size) {
	if (ptr == NULL)
		return kmalloc(size);
	if (size == 0) {
		kfree(ptr);
		return NULL;
	}

	struct header *h = get_header(ptr);
	size_t room = h->magic == MAGIC_BIG ? h->pages * PAGE_SIZE - sizeof(*h)
	                                    : (size_t)1 << h->shift;
	if (size <= room)
		return ptr;

	void *bigger = kmalloc(size);
	if (bigger == NULL)
		return NULL; // the old one is still good
	__builtin_memcpy(bigger, ptr, room);
	kfree(ptr);
	return bigger;
}
