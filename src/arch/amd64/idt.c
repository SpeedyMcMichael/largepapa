// i was a c-section baby because i almost killed myself in the womb :3

#include "gdt.h"
#include "idt.h"

static struct idt_entry idt[256]; // holy shit thats a lot of idt
static struct idt_descriptor idtr;

extern void idt_reload(struct idt_descriptor *idtr);

extern void *isr_stub_table[32]; // built in isr.asm so nobody has to type 32 externs

// uh oh, generic pointer alert !!!
void set_idt_gate(uint8_t vector, void *isr, uint8_t flags, uint8_t ist) {
	uint64_t addr = (uint64_t)isr; // explicit casting moment

	idt[vector].isr_low	= (uint16_t)(addr & 0xFFFF);
	idt[vector].kernel_cs	= 0x08; // kernel cs from gdt
	idt[vector].ist		= ist & 0x07; // ist indices (use 0 for rsp0)
	idt[vector].attributes	= flags; // 0x8e = present, r0, 64-bit int gate
	idt[vector].isr_mid	= (uint16_t)((addr >> 16) & 0xFFFF);
	idt[vector].isr_high	= (uint32_t)((addr >> 32) & 0xFFFFFFFF);
	idt[vector].reserved	= 0;
}

void idt_init(void) {
	idtr.limit	= sizeof(idt) - 1;
	idtr.base	= (uint64_t)&idt;

	for (uint8_t vector = 0; vector < 32; vector++) {
		set_idt_gate(vector, isr_stub_table[vector], 0x8E, vector == 8 ? DF_IST : 0);
	}

	idt_reload(&idtr);
	// no sti yet: only the 32 exception vectors have gates, so any hardware IRQ would fault.
	// turn it on once theres a PIC/APIC driver
}
