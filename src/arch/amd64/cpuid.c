// ask the CPU who it is

#include <stddef.h>
#include <stdint.h>
#include "cpuid.h"
#include "kmsg.h"

enum { EAX, EBX, ECX, EDX };

static void cpuid(uint32_t leaf, uint32_t sub, uint32_t r[4]) {
	__asm__ volatile ("cpuid" : "=a"(r[EAX]), "=b"(r[EBX]), "=c"(r[ECX]), "=d"(r[EDX])
	                          : "a"(leaf), "c"(sub));
}

static const struct {
	uint32_t leaf;
	uint8_t reg, bit;
	const char *name;
} features[] = {
	{1, EDX, 25, "sse"},	{1, EDX, 26, "sse2"},	{1, ECX, 0, "sse3"},
	{1, ECX, 9, "ssse3"},	{1, ECX, 19, "sse4.1"},	{1, ECX, 20, "sse4.2"},
	{1, ECX, 28, "avx"},	{7, EBX, 5, "avx2"},	{7, EBX, 16, "avx512f"},
	{1, ECX, 25, "aes"},	{1, ECX, 30, "rdrand"},	{1, ECX, 26, "xsave"},
	{1, ECX, 21, "x2apic"},	{1, ECX, 5, "vmx"},	{0x80000001, ECX, 2, "svm"},
	{7, EBX, 7, "smep"},	{7, EBX, 20, "smap"},	{0x80000001, EDX, 20, "nx"},
	{0x80000001, EDX, 11, "syscall"},		{0x80000001, EDX, 26, "1g-pages"},
	{0x80000007, EDX, 8, "invariant-tsc"},		{1, ECX, 31, "hypervisor"},
};

void cpuid_log(void) {
	uint32_t r[4], max, max_ext;
	char vendor[13] = {0}, brand[49] = {0}, list[200];

	cpuid(0, 0, r);
	max = r[EAX];
	__builtin_memcpy(vendor, &r[EBX], 4); // yes the order is ebx edx ecx. no idea
	__builtin_memcpy(vendor + 4, &r[EDX], 4);
	__builtin_memcpy(vendor + 8, &r[ECX], 4);
	cpuid(0x80000000, 0, r);
	max_ext = r[EAX];

	const char *name = "no brand string";
	if (max_ext >= 0x80000004) {
		for (uint32_t i = 0; i < 3; i++) {
			cpuid(0x80000002 + i, 0, r);
			__builtin_memcpy(brand + i * 16, r, 16);
		}
		for (name = brand; *name == ' '; name++) // intel likes to pad it
			;
	}
	kmsg("CPU: %s (%s)", name, vendor);

	cpuid(1, 0, r);
	uint32_t family = (r[EAX] >> 8) & 0xF, model = (r[EAX] >> 4) & 0xF;
	if (family == 6 || family == 15)
		model |= ((r[EAX] >> 16) & 0xF) << 4;
	if (family == 15)
		family += (r[EAX] >> 20) & 0xFF;
	kmsg("CPU: family %u model %u stepping %u", family, model, r[EAX] & 0xF);

	size_t len = 0;
	for (size_t i = 0; i < sizeof(features) / sizeof(features[0]); i++) {
		uint32_t leaf = features[i].leaf;
		if (leaf > (leaf >= 0x80000000 ? max_ext : max))
			continue; // intel returns garbage for leaves it doesnt have
		cpuid(leaf, 0, r);
		if (!(r[features[i].reg] & (1u << features[i].bit)))
			continue;
		for (const char *s = features[i].name; *s && len < sizeof(list) - 2; s++)
			list[len++] = *s;
		list[len++] = ' ';
	}
	list[len ? len - 1 : 0] = '\0';
	kmsg("CPU: %s", list);
}
