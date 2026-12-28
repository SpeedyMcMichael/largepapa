// just enough ACPI to find tables. no AML interpreter, i value my sanity

#include <stdbool.h>
#include <stddef.h>
#include <limine.h>
#include "acpi.h"
#include "pmm.h"
#include "vmm.h"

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

struct acpi_header *acpi_find(const char *signature) {
	if (rsdp_request.response == NULL)
		return NULL;

	// limine has gone back and forth on whether this is physical or in the HHDM
	uint64_t addr = (uint64_t)rsdp_request.response->address;
	if (addr >= hhdm_offset)
		addr -= hhdm_offset;
	struct rsdp *rsdp = vmm_map_phys(addr, sizeof(*rsdp), 0);

	bool xsdt = rsdp->revision >= 2 && rsdp->xsdt;
	struct acpi_header *root = map_table(xsdt ? rsdp->xsdt : rsdp->rsdt);
	if (root == NULL)
		return NULL;

	size_t width = xsdt ? 8 : 4;
	size_t count = (root->length - sizeof(*root)) / width;
	for (size_t i = 0; i < count; i++) {
		uint64_t phys = 0; // little endian, so copying 4 bytes works too
		__builtin_memcpy(&phys, (char *)(root + 1) + i * width, width);
		if (phys == 0)
			continue;
		struct acpi_header *t = map_table(phys);
		if (t && __builtin_memcmp(t->signature, signature, 4) == 0)
			return t;
	}
	return NULL;
}
