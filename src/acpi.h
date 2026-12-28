#ifndef ACPI_H
#define ACPI_H

#include <stdint.h>

struct acpi_header {
	char signature[4];
	uint32_t length;	// whole table, header included
	uint8_t revision, checksum;
	char oem_id[6], oem_table_id[8];
	uint32_t oem_revision, creator_id, creator_revision;
} __attribute__((packed));

// Find a table by its 4 letter name, NULL if the firmware doesnt have it
struct acpi_header *acpi_find(const char *signature);

// List the tables, CPUs and devices the firmware told us about
void acpi_log(void);

#endif
