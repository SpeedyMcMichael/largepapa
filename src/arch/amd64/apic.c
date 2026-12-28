// local APIC (timer, per cpu), IO APIC (everything else's IRQs), and killing the 8259

#include <stdbool.h>
#include <stddef.h>
#include "apic.h"
#include "cpu.h"
#include "acpi.h"
#include "io.h"
#include "kmsg.h"
#include "panic.h"
#include "vmm.h"

#define MSR_APIC_BASE	0x1B
#define APIC_BASE_EN	(1 << 11)
#define APIC_BASE_X2	(1 << 10)

#define LAPIC_ID	0x20
#define LAPIC_TPR	0x80
#define LAPIC_EOI	0xB0
#define LAPIC_SVR	0xF0
#define LAPIC_LVT_TIMER	0x320
#define LAPIC_LVT_LINT0	0x350
#define LAPIC_TIMER_INIT 0x380
#define LAPIC_TIMER_CUR	0x390
#define LAPIC_TIMER_DIV	0x3E0
#define LVT_MASKED	(1 << 16)
#define LVT_PERIODIC	(1 << 17)

#define PM_TIMER_HZ	3579545

struct madt {
	struct acpi_header header;
	uint32_t lapic_addr, flags;
	uint8_t entries[];
} __attribute__((packed));

struct madt_ioapic { // type 1
	uint8_t type, length, id, reserved;
	uint32_t addr, gsi_base;
} __attribute__((packed));

struct madt_override { // type 2, "actually that ISA IRQ is wired up over here"
	uint8_t type, length, bus, irq;
	uint32_t gsi;
	uint16_t flags;
} __attribute__((packed));

static struct madt *madt;
static bool x2apic;
static volatile uint32_t *lapic;
static void (*handlers[256])(void);
static volatile uint64_t ticks;

static uint32_t lapic_read(uint32_t reg) {
	return x2apic ? (uint32_t)rdmsr(0x800 + (reg >> 4)) : lapic[reg / 4];
}

static void lapic_write(uint32_t reg, uint32_t val) {
	if (x2apic)
		wrmsr(0x800 + (reg >> 4), val);
	else
		lapic[reg / 4] = val;
}

// index register at 0x00, data at 0x10
static uint32_t ioapic_read(volatile uint32_t *io, uint32_t reg) {
	io[0] = reg;
	return io[4];
}

static void ioapic_write(volatile uint32_t *io, uint32_t reg, uint32_t val) {
	io[0] = reg;
	io[4] = val;
}

// walk the MADT's entries, start with NULL
static uint8_t *madt_next(uint8_t *entry, uint8_t type) {
	uint8_t *end = (uint8_t *)madt + madt->header.length;

	entry = entry ? entry + entry[1] : madt->entries;
	while (entry + 2 <= end && entry[1] >= 2 && entry + entry[1] <= end) {
		if (entry[0] == type)
			return entry;
		entry += entry[1];
	}
	return NULL;
}

// move the 8259s off the exception vectors, then mask every line
static void pic_disable(void) {
	static const struct { uint16_t port; uint8_t val; } seq[] = {
		{0x20, 0x11}, {0xA0, 0x11},	// init, expect 3 more bytes each
		{0x21, 32},   {0xA1, 40},	// vector offsets
		{0x21, 4},    {0xA1, 2},	// how they're chained
		{0x21, 1},    {0xA1, 1},	// 8086 mode
		{0x21, 0xFF}, {0xA1, 0xFF},	// goodnight
	};
	for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
		outb(seq[i].port, seq[i].val);
		io_wait();
	}
}

void irq_register(uint8_t vector, void (*handler)(void)) {
	handlers[vector] = handler;
}

void irq_dispatch(uint64_t vector) {
	if (vector == VEC_SPURIOUS || vector < 48)
		return; // spurious ones dont get an EOI
	if (handlers[vector])
		handlers[vector]();
	else
		kmsg("nobody is handling interrupt %lu", vector);
	lapic_write(LAPIC_EOI, 0);
}

void irq_route(uint8_t irq, uint8_t vector) {
	uint32_t gsi = irq; // same number unless an override says otherwise
	uint32_t low = vector;

	for (uint8_t *e = NULL; (e = madt_next(e, 2)); ) {
		struct madt_override *o = (void *)e;
		if (o->irq != irq)
			continue;
		gsi = o->gsi;
		if ((o->flags & 3) == 3)
			low |= 1 << 13; // active low
		if (((o->flags >> 2) & 3) == 3)
			low |= 1 << 15; // level triggered
	}

	for (uint8_t *e = NULL; (e = madt_next(e, 1)); ) {
		struct madt_ioapic *a = (void *)e;
		volatile uint32_t *io = vmm_map_phys(a->addr, 0x20, VMM_WRITE | VMM_UNCACHED);
		uint32_t count = ((ioapic_read(io, 1) >> 16) & 0xFF) + 1;
		if (gsi < a->gsi_base || gsi >= a->gsi_base + count)
			continue;

		uint32_t cpu = lapic_read(LAPIC_ID);
		uint32_t reg = 0x10 + 2 * (gsi - a->gsi_base);
		ioapic_write(io, reg + 1, x2apic ? cpu << 24 : cpu & 0xFF000000);
		ioapic_write(io, reg, low); // this half has the mask bit, so it goes last
		return;
	}
	kmsg("no IO APIC handles IRQ %u, it's not going to work", irq);
}

void apic_init(void) {
	madt = (struct madt *)acpi_find("APIC");
	if (madt == NULL)
		panic("no MADT, cant find the APICs");

	pic_disable();

	uint64_t base = rdmsr(MSR_APIC_BASE);
	x2apic = base & APIC_BASE_X2; // some firmware turns it on for us
	if (!(base & APIC_BASE_EN))
		wrmsr(MSR_APIC_BASE, base | APIC_BASE_EN);
	if (!x2apic)
		lapic = vmm_map_phys(base & 0x000FFFFFFFFFF000ULL, 0x1000, VMM_WRITE | VMM_UNCACHED);

	lapic_write(LAPIC_TPR, 0);			// accept everything
	lapic_write(LAPIC_LVT_LINT0, LVT_MASKED);	// this is where the 8259 plugs in
	lapic_write(LAPIC_LVT_TIMER, LVT_MASKED);
	lapic_write(LAPIC_SVR, 0x100 | VEC_SPURIOUS);	// 0x100 = on

	kmsg("%s up, old PIC disabled", x2apic ? "x2APIC" : "APIC");
}

/* ---- timer ---- */

static void timer_tick(void) {
	ticks++;
}

// The APIC timer runs at whatever speed it feels like, so time it against the
// ACPI PM timer. (Not the PIT, newer intel boards like to gate its clock.)
static uint16_t pm_timer_port(void) {
	uint8_t *fadt = (uint8_t *)acpi_find("FACP");
	uint32_t port;

	if (fadt == NULL)
		return 0;
	__builtin_memcpy(&port, fadt + 76, sizeof(port)); // PM_TMR_BLK
	return port <= 0xFFFF ? port : 0;
}

void timer_init(void) {
	uint16_t port = pm_timer_port();
	if (port == 0)
		panic("no ACPI PM timer to calibrate with");

	const uint32_t wait = PM_TIMER_HZ / 50; // 20ms
	uint32_t elapsed = 0;

	lapic_write(LAPIC_TIMER_DIV, 3); // divide by 16
	uint64_t flags = irq_save();
	uint32_t start = inl(port);
	lapic_write(LAPIC_TIMER_INIT, 0xFFFFFFFF);
	// 24 bits is the most every PM timer has, the mask handles it wrapping
	for (uint32_t i = 0; i < 10000000 && elapsed < wait; i++)
		elapsed = (inl(port) - start) & 0xFFFFFF;
	uint32_t counted = 0xFFFFFFFF - lapic_read(LAPIC_TIMER_CUR);
	lapic_write(LAPIC_TIMER_INIT, 0);
	irq_restore(flags);

	if (elapsed < wait)
		panic("the ACPI PM timer isnt ticking");
	uint64_t hz = (uint64_t)counted * PM_TIMER_HZ / elapsed;
	if (hz < TIMER_HZ)
		panic("the APIC timer isnt ticking");

	irq_register(VEC_TIMER, timer_tick);
	lapic_write(LAPIC_LVT_TIMER, LVT_PERIODIC | VEC_TIMER);
	lapic_write(LAPIC_TIMER_INIT, hz / TIMER_HZ);

	kmsg("timer running at %d Hz (APIC clock is %lu kHz)", TIMER_HZ, hz * 16 / 1000);
}

uint64_t uptime_ms(void) {
	return ticks * (1000 / TIMER_HZ);
}

void sleep_ms(uint64_t ms) {
	uint64_t end = uptime_ms() + ms;
	while (uptime_ms() < end)
		__asm__ volatile ("hlt");
}
