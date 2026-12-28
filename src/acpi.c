// finds ACPI tables and lists devices. no AML interpreter, i value my sanity

#include <stdbool.h>
#include <stddef.h>
#include <limine.h>
#include "acpi.h"
#include "pmm.h"
#include "vmm.h"
#include "kmsg.h"

__attribute__((used, section(".limine_requests")))
static volatile struct limine_rsdp_request rsdp_request = {
	.id = LIMINE_RSDP_REQUEST_ID,
	.revision = 0
};

struct rsdp {
	char signature[8];
	uint8_t checksum;
	char oem_id[6];
	uint8_t revision;
	uint32_t rsdt;
	// ACPI 2.0+ only
	uint32_t length;
	uint64_t xsdt;
	uint8_t ext_checksum, reserved[3];
} __attribute__((packed));

static bool checksum_ok(const struct acpi_header *t) {
	uint8_t sum = 0;
	for (uint32_t i = 0; i < t->length; i++)
		sum += ((const uint8_t *)t)[i];
	return sum == 0;
}

static struct acpi_header *map_table(uint64_t phys) {
	// need the header mapped to learn how long the rest is
	struct acpi_header *t = vmm_map_phys(phys, sizeof(*t), 0);
	if (t->length < sizeof(*t))
		return NULL;
	vmm_map_phys(phys, t->length, 0);
	return checksum_ok(t) ? t : NULL;
}

// The table at some index in the firmware's list. False = past the end.
// *out is NULL if that slot is empty or its checksum is wrong.
static bool get_table(size_t index, struct acpi_header **out) {
	static struct acpi_header *root;
	static size_t width; // XSDT has 8 byte pointers, the old RSDT has 4

	if (root == NULL) {
		if (rsdp_request.response == NULL)
			return false;
		// limine has gone back and forth on whether this is physical or in the HHDM
		uint64_t addr = (uint64_t)rsdp_request.response->address;
		if (addr >= hhdm_offset)
			addr -= hhdm_offset;
		struct rsdp *rsdp = vmm_map_phys(addr, sizeof(*rsdp), 0);

		bool xsdt = rsdp->revision >= 2 && rsdp->xsdt;
		width = xsdt ? 8 : 4;
		root = map_table(xsdt ? rsdp->xsdt : rsdp->rsdt);
		if (root == NULL)
			return false;
	}
	if (index >= (root->length - sizeof(*root)) / width)
		return false;

	uint64_t phys = 0; // little endian, so copying 4 bytes works too
	__builtin_memcpy(&phys, (char *)(root + 1) + index * width, width);
	*out = phys ? map_table(phys) : NULL;
	return true;
}

static bool is_table(const struct acpi_header *t, const char *signature) {
	return t && __builtin_memcmp(t->signature, signature, 4) == 0;
}

struct acpi_header *acpi_find(const char *signature) {
	struct acpi_header *t;

	for (size_t i = 0; get_table(i, &t); i++) {
		if (is_table(t, signature))
			return t;
	}
	return NULL;
}

/* ---- device listing ---- */

#define MAX_IDS 96

static struct device_id {
	char id[9]; // "PNP0303", "ACPI0007"
	unsigned count;
} ids[MAX_IDS];
static size_t id_count;
static unsigned ids_dropped;

static const struct { char id[9]; const char *what; } known[] = {
	{"PNP0A08", "PCI Express root"},	{"PNP0A03", "PCI root"},
	{"PNP0303", "PS/2 keyboard"},		{"PNP030B", "PS/2 keyboard"},
	{"PNP0F13", "PS/2 mouse"},		{"PNP0F03", "PS/2 mouse"},
	{"PNP0501", "serial port"},		{"PNP0400", "parallel port"},
	{"PNP0700", "floppy controller"},	{"PNP0B00", "real time clock"},
	{"PNP0100", "PIT"},			{"PNP0103", "HPET"},
	{"PNP0000", "8259 PIC"},		{"PNP0200", "DMA controller"},
	{"PNP0800", "PC speaker"},		{"PNP0C04", "FPU"},
	{"PNP0C01", "system board"},		{"PNP0C02", "motherboard resources"},
	{"PNP0C09", "embedded controller"},	{"PNP0C0A", "battery"},
	{"PNP0C0B", "fan"},			{"PNP0C0C", "power button"},
	{"PNP0C0D", "laptop lid"},		{"PNP0C0E", "sleep button"},
	{"PNP0C0F", "PCI interrupt link"},	{"PNP0C14", "WMI"},
	{"PNP0A05", "generic container"},	{"PNP0A06", "generic container"},
	{"PNP0C08", "ACPI core"},		{"ACPI0006", "GPE block"},
	{"ACPI0003", "AC adapter"},		{"ACPI0007", "processor"},
	{"ACPI0010", "processor container"},	{"QEMU0002", "QEMU fw_cfg"},
};

static void add_id(const char *id) {
	for (size_t i = 0; i < id_count; i++) {
		if (__builtin_memcmp(ids[i].id, id, sizeof(ids[i].id)) == 0) {
			ids[i].count++;
			return;
		}
	}
	if (id_count == MAX_IDS) {
		ids_dropped++;
		return;
	}
	__builtin_memcpy(ids[id_count].id, id, sizeof(ids[id_count].id));
	ids[id_count++].count = 1;
}

// Real enumeration means running the firmware's bytecode (AML). This just greps it
// for Name(_HID, ...), which nearly every device has. It cant tell if a device is
// actually plugged in, and misses the ones that work out their _HID in a method.
static void scan_aml(const struct acpi_header *t) {
	const uint8_t *p = (const uint8_t *)(t + 1);
	const uint8_t *end = (const uint8_t *)t + t->length;

	for (; end - p >= 10; p++) {
		if (__builtin_memcmp(p, "\x08_HID", 5) != 0)
			continue;

		const uint8_t *v = p + 6;
		char id[9] = {0};
		if (p[5] == 0x0C) { // a number: 3 letters squished into 5 bits each, 4 hex digits
			unsigned letters = v[0] << 8 | v[1];
			for (int i = 0; i < 3; i++)
				id[i] = '@' + ((letters >> (10 - 5 * i)) & 31);
			for (int i = 0; i < 4; i++)
				id[3 + i] = "0123456789ABCDEF"[(v[2 + i / 2] >> (i % 2 ? 0 : 4)) & 15];
		} else if (p[5] == 0x0D) { // a normal string, like a normal person
			for (int i = 0; i < 8 && v + i < end && v[i] >= ' ' && v[i] <= '~'; i++)
				id[i] = v[i];
		}
		if (id[0])
			add_id(id);
	}
}

static void count_cpus(const struct acpi_header *madt) {
	const uint8_t *e = (const uint8_t *)madt + 44;
	const uint8_t *end = (const uint8_t *)madt + madt->length;
	unsigned cpus = 0, ioapics = 0;

	for (; e + 2 <= end && e[1] >= 2 && e + e[1] <= end; e += e[1]) {
		if ((e[0] == 0 && (e[4] & 1)) || (e[0] == 9 && (e[8] & 1))) // enabled ones only
			cpus++;
		else if (e[0] == 1)
			ioapics++;
	}
	kmsg("ACPI: %u CPU threads, %u IO APIC(s)", cpus, ioapics);
}

void acpi_log(void) {
	struct acpi_header *t;
	char list[200];
	size_t len = 0, tables = 0;

	for (size_t i = 0; get_table(i, &t); i++) {
		if (t == NULL)
			continue;
		tables++;
		if (len + 6 < sizeof(list)) {
			__builtin_memcpy(list + len, t->signature, 4);
			list[len + 4] = ' ';
			len += 5;
		}
		if (is_table(t, "APIC"))
			count_cpus(t);
		if (is_table(t, "SSDT"))
			scan_aml(t);
		if (is_table(t, "FACP")) { // the DSDT isnt in the list, this points to it
			uint32_t dsdt32;
			uint64_t dsdt = 0;
			if (t->length >= 148)
				__builtin_memcpy(&dsdt, (char *)t + 140, 8);
			__builtin_memcpy(&dsdt32, (char *)t + 40, 4);
			struct acpi_header *d = NULL;
			if (dsdt || dsdt32)
				d = map_table(dsdt ? dsdt : dsdt32);
			if (d)
				scan_aml(d);
			else
				kmsg("ACPI: DSDT is missing or broken");
		}
	}
	if (tables == 0) {
		kmsg("ACPI: no tables found");
		return;
	}
	list[len ? len - 1 : 0] = '\0';
	kmsg("ACPI: %zu tables: %s", tables, list);

	for (size_t i = 0; i < id_count; i++) {
		const char *what = "no idea";
		for (size_t j = 0; j < sizeof(known) / sizeof(known[0]); j++) {
			if (__builtin_memcmp(known[j].id, ids[i].id, sizeof(known[j].id)) == 0)
				what = known[j].what;
		}
		kmsg("ACPI: %s x%u (%s)", ids[i].id, ids[i].count, what);
	}
	if (ids_dropped)
		kmsg("ACPI: ran out of room, skipped %u more", ids_dropped);
}
