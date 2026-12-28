// PS/2 keyboard, US layout. USB keyboards only work here if the firmware
// pretends they're PS/2

#include <stdbool.h>
#include <stdint.h>
#include "kbd.h"
#include "io.h"
#include "kmsg.h"
#include "arch/amd64/apic.h"
#include "arch/amd64/cpu.h"

#define KBD_DATA	0x60
#define KBD_STATUS	0x64	// read
#define KBD_CMD		0x64	// write
#define STATUS_OUT_FULL	0x01	// something to read
#define STATUS_IN_FULL	0x02	// still chewing on our last write
#define STATUS_MOUSE	0x20	// that something is from the mouse

// scancode set 1, index = scancode. 0 = not a character
static const char keys[128] =
	"\0\x1b" "1234567890-=\b"
	"\tqwertyuiop[]\n"
	"\0asdfghjkl;'`"
	"\0\\zxcvbnm,./\0"
	"*\0 ";
static const char keys_shift[128] =
	"\0\x1b" "!@#$%^&*()_+\b"
	"\tQWERTYUIOP{}\n"
	"\0ASDFGHJKL:\"~"
	"\0|ZXCVBNM<>?\0"
	"*\0 ";

static volatile char buf[256]; // uint8_t indexes wrap on their own
static volatile uint8_t head, tail;

static bool shift_l, shift_r, ctrl_l, ctrl_r, caps, extended;

static void push(char c) {
	if ((uint8_t)(head + 1) == tail)
		return; // full, type slower
	buf[head] = c;
	head++;
}

static void handle_scancode(uint8_t code) {
	if (code == 0xE0) {
		extended = true;
		return;
	}
	bool ext = extended;
	bool down = !(code & 0x80);
	extended = false;
	code &= 0x7F;

	switch (code) {
	case 0x2A: // E0 2A is a fake shift that some keys send, ignore it
		if (!ext)
			shift_l = down;
		return;
	case 0x36:
		if (!ext)
			shift_r = down;
		return;
	case 0x1D:
		if (ext)
			ctrl_r = down;
		else
			ctrl_l = down;
		return;
	case 0x3A:
		if (down)
			caps = !caps;
		return;
	}
	// of the extended keys only keypad enter and / are characters
	if (!down || (ext && code != 0x1C && code != 0x35))
		return;

	bool shift = (shift_l || shift_r) && !ext;
	char c = keys[code];
	if (c >= 'a' && c <= 'z') {
		if (ctrl_l || ctrl_r)
			c &= 0x1F; // ^C is 3 and so on
		else if (shift != caps)
			c = keys_shift[code];
	} else if (shift) {
		c = keys_shift[code];
	}
	if (c)
		push(c);
}

static void kbd_irq(void) {
	uint8_t status;

	// bounded in case theres no controller and every read is 0xFF
	for (int i = 0; i < 16 && ((status = inb(KBD_STATUS)) & STATUS_OUT_FULL); i++) {
		uint8_t code = inb(KBD_DATA);
		if (!(status & STATUS_MOUSE))
			handle_scancode(code);
	}
}

static bool wait_status(uint8_t bit, bool set) {
	for (int i = 0; i < 100000; i++) {
		if (!!(inb(KBD_STATUS) & bit) == set)
			return true;
	}
	return false;
}

static void send(uint16_t port, uint8_t val) {
	wait_status(STATUS_IN_FULL, false);
	outb(port, val);
}

static void flush(void) {
	for (int i = 0; i < 64 && (inb(KBD_STATUS) & STATUS_OUT_FULL); i++)
		inb(KBD_DATA);
}

void kbd_init(void) {
	if (inb(KBD_STATUS) == 0xFF) {
		kmsg("no PS/2 controller, so no keyboard");
		return;
	}

	uint64_t flags = irq_save();
	send(KBD_CMD, 0xAD); // keyboard off while we mess with it
	send(KBD_CMD, 0xA7); // mouse too, nobody is listening to it
	flush();

	send(KBD_CMD, 0x20); // read config
	bool ok = wait_status(STATUS_OUT_FULL, true);
	uint8_t config = inb(KBD_DATA);
	if (ok) {
		config |= 0x41;		// keyboard IRQ on, translate to scancode set 1
		config &= ~0x12;	// mouse IRQ off, keyboard clock on
		send(KBD_CMD, 0x60);
		send(KBD_DATA, config);
	}

	send(KBD_CMD, 0xAE); // keyboard back on
	send(KBD_DATA, 0xF4); // start sending keys
	wait_status(STATUS_OUT_FULL, true); // it says ACK
	flush();

	irq_register(VEC_KEYBOARD, kbd_irq);
	irq_route(1, VEC_KEYBOARD);
	irq_restore(flags);

	if (ok)
		kmsg("PS/2 keyboard ready");
	else
		kmsg("PS/2 controller isnt answering, keyboard might not work");
}

int kbd_poll(void) {
	if (head == tail)
		return -1;
	char c = buf[tail];
	tail++;
	return (unsigned char)c;
}

char kbd_getc(void) {
	for (;;) {
		// check with interrupts off, or a key could land right before the hlt
		// and we'd sleep through it. sti only kicks in after the hlt starts
		__asm__ volatile ("cli");
		int c = kbd_poll();
		if (c >= 0) {
			__asm__ volatile ("sti");
			return (char)c;
		}
		__asm__ volatile ("sti; hlt");
	}
}
