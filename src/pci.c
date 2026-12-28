// PCI + PCIe enumeration

#include <stdbool.h>
#include <stddef.h>
#include "pci.h"
#include "acpi.h"
#include "io.h"
#include "kmalloc.h"
#include "kmsg.h"
#include "panic.h"
#include "vmm.h"
#include "arch/amd64/cpu.h"

#define CONFIG_ADDR	0xCF8
#define CONFIG_DATA	0xCFC
#define BUS_SIZE	0x100000ULL	// PCIe config space for one bus

struct mcfg_entry {
	uint64_t base;		// where bus 0 would be, even if first_bus isnt 0
	uint16_t segment;
	uint8_t first_bus, last_bus;
	uint32_t reserved;
} __attribute__((packed));

struct pci_device *pci_devices;

static struct pci_device **list_end = &pci_devices;
static volatile uint32_t *pcie_bus[256];	// mapped config space, NULL = use the ports
static bool bus_seen[256];

static uint32_t port_access(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset,
                            const uint32_t *write) {
	uint32_t val = 0xFFFFFFFF;

	if (offset > 0xFF)
		return val;
	uint64_t flags = irq_save(); // address + data is two steps, dont get split up
	outl(CONFIG_ADDR, 1u << 31 | bus << 16 | (slot & 31) << 11 | (func & 7) << 8 | (offset & 0xFC));
	if (write)
		outl(CONFIG_DATA, *write);
	else
		val = inl(CONFIG_DATA);
	irq_restore(flags);
	return val;
}

static volatile uint32_t *pcie_reg(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset) {
	return pcie_bus[bus] + ((slot & 31) << 15 | (func & 7) << 12 | (offset & 0xFFC)) / 4;
}

uint32_t pci_read(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset) {
	if (pcie_bus[bus])
		return *pcie_reg(bus, slot, func, offset);
	return port_access(bus, slot, func, offset, NULL);
}

void pci_write(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset, uint32_t val) {
	if (pcie_bus[bus])
		*pcie_reg(bus, slot, func, offset) = val;
	else
		port_access(bus, slot, func, offset, &val);
}

// PCIe puts config space in memory, the MCFG table says where
static void map_bus(uint8_t bus) {
	struct acpi_header *mcfg = acpi_find("MCFG");
	if (mcfg == NULL)
		return;

	// 8 reserved bytes between the header and the entries
	struct mcfg_entry *e = (void *)((char *)(mcfg + 1) + 8);
	for (; (char *)(e + 1) <= (char *)mcfg + mcfg->length; e++) {
		if (e->segment != 0 || bus < e->first_bus || bus > e->last_bus)
			continue;
		volatile uint32_t *regs = vmm_map_phys(e->base + bus * BUS_SIZE, BUS_SIZE,
		                                       VMM_WRITE | VMM_UNCACHED);
		// firmware lies sometimes, only believe it if both ways agree
		for (uint8_t slot = 0; slot < 32; slot++) {
			if (regs[(slot << 15) / 4] != port_access(bus, slot, 0, 0, NULL)) {
				kmsg("PCI: MCFG is wrong about bus %02x, using the ports", bus);
				return;
			}
		}
		pcie_bus[bus] = regs;
		return;
	}
}

static const char *vendor_name(uint16_t id) {
	switch (id) {
	case 0x8086: return "Intel";
	case 0x1002:
	case 0x1022: return "AMD";
	case 0x10DE: return "NVIDIA";
	case 0x144D: return "Samsung";
	case 0x10EC: return "Realtek";
	case 0x14E4: return "Broadcom";
	case 0x15B7: return "SanDisk";
	case 0x1234: return "QEMU";
	case 0x1AF4:
	case 0x1B36: return "Red Hat";
	}
	return "unknown vendor";
}

#define ANY 0xFF
static const struct { uint8_t class, subclass, prog_if; const char *name; } classes[] = {
	// first match wins, so specific ones go first
	{0x01, 0x01, ANY, "IDE controller"},	{0x01, 0x04, ANY, "RAID controller"},
	{0x01, 0x06, 0x01, "SATA controller (AHCI)"}, {0x01, 0x06, ANY, "SATA controller"},
	{0x01, 0x08, 0x02, "NVMe drive"},	{0x01, 0x00, ANY, "SCSI controller"},
	{0x01, ANY, ANY, "storage controller"},
	{0x02, 0x00, ANY, "ethernet"},		{0x02, 0x80, ANY, "network (probably wifi)"},
	{0x02, ANY, ANY, "network controller"},
	{0x03, 0x00, ANY, "VGA graphics"},	{0x03, 0x02, ANY, "3D controller"},
	{0x03, ANY, ANY, "display controller"},
	{0x04, 0x03, ANY, "HD audio"},		{0x04, ANY, ANY, "multimedia"},
	{0x05, ANY, ANY, "memory controller"},
	{0x06, 0x00, ANY, "host bridge"},	{0x06, 0x01, ANY, "ISA bridge"},
	{0x06, 0x04, ANY, "PCI bridge"},	{0x06, ANY, ANY, "bridge"},
	{0x07, 0x00, ANY, "serial port"},	{0x07, 0x80, ANY, "communication controller"},
	{0x07, ANY, ANY, "communication controller"},
	{0x08, ANY, ANY, "system peripheral"},	{0x09, ANY, ANY, "input device"},
	{0x0C, 0x03, 0x00, "USB 1 (UHCI)"},	{0x0C, 0x03, 0x10, "USB 1 (OHCI)"},
	{0x0C, 0x03, 0x20, "USB 2 (EHCI)"},	{0x0C, 0x03, 0x30, "USB 3 (xHCI)"},
	{0x0C, 0x03, ANY, "USB controller"},	{0x0C, 0x05, ANY, "SMBus"},
	{0x0C, ANY, ANY, "serial bus"},		{0x0D, ANY, ANY, "wireless controller"},
	{0x10, ANY, ANY, "crypto controller"},	{0x11, ANY, ANY, "signal processing"},
	{0x12, ANY, ANY, "accelerator"},
};

static const char *class_name(const struct pci_device *d) {
	for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
		if (classes[i].class == d->class
		 && (classes[i].subclass == ANY || classes[i].subclass == d->subclass)
		 && (classes[i].prog_if == ANY || classes[i].prog_if == d->prog_if))
			return classes[i].name;
	}
	return "no idea";
}

static uint8_t find_cap(const struct pci_device *d, uint8_t id) {
	if (!(pci_read(d->bus, d->slot, d->func, 0x04) & (1 << 20)))
		return 0; // no capability list

	uint8_t at = pci_read(d->bus, d->slot, d->func, 0x34) & 0xFC;
	for (int i = 0; i < 48 && at >= 0x40; i++) { // bounded in case its a loop
		uint32_t cap = pci_read(d->bus, d->slot, d->func, at);
		if ((cap & 0xFF) == id)
			return at;
		at = (cap >> 8) & 0xFC;
	}
	return 0;
}

static void log_device(const struct pci_device *d) {
	unsigned gen = 0, lanes = 0;

	if (d->pcie_cap) {
		uint32_t link = pci_read(d->bus, d->slot, d->func, d->pcie_cap + 0x10) >> 16;
		gen = link & 0xF;
		lanes = (link >> 4) & 0x3F;
	}
	if (gen && lanes) // what its running at now, not the most it can do
		kmsg("PCI: %02x:%02x.%u %04x:%04x %s %s, PCIe gen%u x%u", d->bus, d->slot, d->func,
		     d->vendor, d->device, vendor_name(d->vendor), class_name(d), gen, lanes);
	else // built into the chipset, or an empty slot
		kmsg("PCI: %02x:%02x.%u %04x:%04x %s %s%s", d->bus, d->slot, d->func,
		     d->vendor, d->device, vendor_name(d->vendor), class_name(d),
		     d->pcie_cap ? ", PCIe" : "");
}

static void scan_bus(uint8_t bus);

static void add_device(uint8_t bus, uint8_t slot, uint8_t func, uint32_t id) {
	struct pci_device *d = kzalloc(sizeof(*d));
	if (d == NULL)
		panic("pci: out of memory");

	uint32_t class = pci_read(bus, slot, func, 0x08);
	d->bus = bus;
	d->slot = slot;
	d->func = func;
	d->vendor = id & 0xFFFF;
	d->device = id >> 16;
	d->class = class >> 24;
	d->subclass = class >> 16;
	d->prog_if = class >> 8;
	d->pcie_cap = find_cap(d, 0x10);
	*list_end = d;
	list_end = &d->next;
	log_device(d);

	// header type 1 = bridge, go see whats behind it. the firmware already numbered
	// the buses, 0 means it didnt bother with this one
	if (((pci_read(bus, slot, func, 0x0C) >> 16) & 0x7F) == 1) {
		uint8_t behind = pci_read(bus, slot, func, 0x18) >> 8;
		if (behind)
			scan_bus(behind);
	}
}

static void scan_bus(uint8_t bus) {
	if (bus_seen[bus])
		return;
	bus_seen[bus] = true;
	map_bus(bus);

	for (uint8_t slot = 0; slot < 32; slot++) {
		for (uint8_t func = 0; func < 8; func++) {
			uint32_t id = pci_read(bus, slot, func, 0);
			if ((id & 0xFFFF) != 0xFFFF)
				add_device(bus, slot, func, id);
			else if (func == 0)
				break; // function 0 has to exist
			// dont poke at 1-7 unless it says it has them, some devices answer to all 8
			if (func == 0 && !(pci_read(bus, slot, 0, 0x0C) & (1 << 23)))
				break;
		}
	}
}

void pci_init(void) {
	scan_bus(0);

	size_t count = 0;
	for (struct pci_device *d = pci_devices; d; d = d->next)
		count++;
	kmsg("PCI: %zu devices, config space via %s", count, pcie_bus[0] ? "PCIe" : "ports");
}
