// largepapa implementation of panic(9) (geometry dash rule 34)

#include "panic.h"
#include "io.h"

static volatile int panicking;

static void out(const char *s) {
	serial_puts(s);
}

static void out_reg(const char *name, uint64_t val) {
	out(name);
	out("=0x");
	for (int shift = 60; shift >= 0; shift -= 4)
		write_serial("0123456789abcdef"[(val >> shift) & 0xF]);
	out("\n");
}

__attribute__((noreturn)) static void halt(void) {
	for (;;)
		__asm__ volatile ("cli; hlt");
}

static void panic_begin(const char *msg) {
	__asm__ volatile ("cli");
	if (panicking)
		halt(); // panicked while panicking, just give up
	panicking = 1;

	out("\n[largepapa] PANIC: ");
	out(msg);
	out("\n");
}

void panic(const char *msg) {
	panic_begin(msg);
	halt();
}

void panic_regs(const char *msg, struct cpu_state *r) {
	uint64_t cr2;

	panic_begin(msg);
	__asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));

	out_reg("vector", r->int_no);
	out_reg("error", r->err_code);
	out_reg("rip", r->rip);
	out_reg("cs", r->cs);
	out_reg("rflags", r->rflags);
	out_reg("rsp", r->rsp);
	out_reg("ss", r->ss);
	out_reg("cr2", cr2); // only means anything for #PF
	out_reg("rax", r->rax);
	out_reg("rbx", r->rbx);
	out_reg("rcx", r->rcx);
	out_reg("rdx", r->rdx);
	out_reg("rsi", r->rsi);
	out_reg("rdi", r->rdi);
	out_reg("rbp", r->rbp);
	out_reg("r8", r->r8);
	out_reg("r9", r->r9);
	out_reg("r10", r->r10);
	out_reg("r11", r->r11);
	out_reg("r12", r->r12);
	out_reg("r13", r->r13);
	out_reg("r14", r->r14);
	out_reg("r15", r->r15);
	halt();
}
