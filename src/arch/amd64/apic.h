#ifndef APIC_H
#define APIC_H

#include <stdint.h>

// 0-31 are exceptions, 32-47 is where the old PIC gets parked
#define VEC_TIMER	48
#define VEC_KEYBOARD	49
#define VEC_SPURIOUS	255

#define TIMER_HZ	100

void apic_init(void);	// needs vmm_init() first
void timer_init(void);	// needs apic_init() first

// Point an old school ISA IRQ (1 = keyboard) at a vector and unmask it
void irq_route(uint8_t irq, uint8_t vector);

// Handlers run with interrupts off, keep them short
void irq_register(uint8_t vector, void (*handler)(void));
void irq_dispatch(uint64_t vector); // called from isr_handler()

uint64_t uptime_ms(void);
void sleep_ms(uint64_t ms); // interrupts have to be on

#endif
