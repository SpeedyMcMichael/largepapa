// largepapa implementation of panic(9) (geometry dash rule 34)

#include <stddef.h>
#include "panic.h"
#include "io.h"
#include "term.h"

static volatile int panicking;

static bool to_screen; // where out() goes: serial first, then the screen

static void out_char(char c) {
	if (!to_screen) {
		if (c == '\n')
			write_serial('\r');
		write_serial(c);
		return;
	}
	if (c == '\n')
		flanterm_write(term, "\r", 1);
	flanterm_write(term, &c, 1);
}

static void out(const char *s) {
	while (*s)
		out_char(*s++);
}

static void out_hex(uint64_t val) {
	out("0x");
	for (int shift = 60; shift >= 0; shift -= 4)
		out_char("0123456789abcdef"[(val >> shift) & 0xF]);
}

static void out_dec(uint64_t val) {
	if (val >= 10)
		out_dec(val / 10);
	out_char('0' + val % 10);
}

// names are padded by hand so the columns line up
static void out_pair(const char *n1, uint64_t v1, const char *n2, uint64_t v2) {
	out(n1);
	out_hex(v1);
	out(n2);
	out_hex(v2);
	out("\n");
}

__attribute__((noreturn)) static void halt(void) {
	for (;;)
		__asm__ volatile ("cli; hlt");
}

// two per line so the whole log fits on a 640x480 screen (30 rows)
static void dump_regs(struct cpu_state *r, uint64_t cr2) {
	out_pair("error  ", r->err_code, "  cr2 ", cr2); // cr2 only means anything for #PF
	out_pair("rflags ", r->rflags, "  rsp ", r->rsp);
	out_pair("cs     ", r->cs, "  ss  ", r->ss);
	out_pair("rax    ", r->rax, "  rbx ", r->rbx);
	out_pair("rcx    ", r->rcx, "  rdx ", r->rdx);
	out_pair("rsi    ", r->rsi, "  rdi ", r->rdi);
	out_pair("rbp    ", r->rbp, "  r8  ", r->r8);
	out_pair("r9     ", r->r9, "  r10 ", r->r10);
	out_pair("r11    ", r->r11, "  r12 ", r->r12);
	out_pair("r13    ", r->r13, "  r14 ", r->r14);
	out("r15    ");
	out_hex(r->r15);
	out("\n");
}

// r is NULL when the kernel called panic() itself instead of the CPU faulting
static void report(const char *msg, uint64_t rip, struct cpu_state *r, uint64_t cr2) {
	out("\nincident log:\n");
	out("-------------------\n");
	out("PANIC at ");
	out_hex(rip);
	out("\nvector - ");
	if (r)
		out_dec(r->int_no);
	else
		out("none");
	out("\n");
	out(msg);
	out("\nother information:\n");
	if (r)
		dump_regs(r, cr2);
	else
		out("none, the kernel called panic() on itself\n");
	out("Consult your nearest\n"
	    "largepapa forum or\n"
	    "issues tab for more\n"
	    "information\n");
}

__attribute__((noreturn)) static void do_panic(const char *msg, uint64_t rip, struct cpu_state *r) {
	uint64_t cr2;

	__asm__ volatile ("cli");
	__asm__ volatile ("mov %%cr2, %0" : "=r"(cr2)); // before anything else can fault
	if (panicking)
		halt(); // panicked while panicking, just give up
	panicking = 1;

	// serial gets the whole report first, so if flanterm is what broke
	// (or it breaks now) we only lose the copy on the screen
	report(msg, rip, r, cr2);
	if (term) {
		to_screen = true;
		out("\x1b[0;1;31m"); // red, obviously
		report(msg, rip, r, cr2);
	}
	halt();
}

void panic(const char *msg) {
	// -1 lands inside the call itself, so addr2line gives the right line
	do_panic(msg, (uint64_t)__builtin_return_address(0) - 1, NULL);
}

void panic_regs(const char *msg, struct cpu_state *r) {
	do_panic(msg, r->rip, r);
}
