#ifndef KMALLOC_H
#define KMALLOC_H

#include <stddef.h>

// Kernel heap. 16-byte aligned, NULL = out of memory (or size 0).
// For whole pages just use pmm_alloc(), this wastes a bit on a header.
void *kmalloc(size_t size); // NOT zeroed
void *kzalloc(size_t size); // zeroed
void *krealloc(void *ptr, size_t size);
void kfree(void *ptr); // NULL is fine

#endif
