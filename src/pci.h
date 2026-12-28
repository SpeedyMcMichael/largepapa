#ifndef PCI_H
#define PCI_H

#include <stdint.h>

struct pci_device {
	struct pci_device *next;
	uint8_t bus, slot, func;
	uint16_t vendor, device;
	uint8_t class, subclass, prog_if;
	uint8_t pcie_cap;	// config offset of the PCIe capability, 0 = plain PCI
};

extern struct pci_device *pci_devices; // everything pci_init() found

void pci_init(void); // finds and logs everything. needs vmm_init() first

// Config space. offset gets rounded down to a multiple of 4.
// Past 0xFF is PCIe only, reads as all ones on plain PCI
uint32_t pci_read(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset);
void pci_write(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset, uint32_t val);

#endif
