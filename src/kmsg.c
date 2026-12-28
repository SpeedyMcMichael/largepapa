// kernel log. fine to call from interrupt handlers

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "kmsg.h"
#include "io.h"
#include "term.h"
#include "arch/amd64/cpu.h"

#define RING_SIZE 16384 // has to be a power of 2

static char ring[RING_SIZE];
static size_t ring_pos; // total chars ever logged, wraps with % RING_SIZE

struct line {
	char buf[256]; // longer messages get cut off
	size_t len;
};

static void put(struct line *l, char c) {
	if (l->len < sizeof(l->buf) - 2) // always leave room for \n\0
		l->buf[l->len++] = c;
}

static void put_str(struct line *l, const char *s) {
	if (s == NULL)
		s = "(null)";
	while (*s)
		put(l, *s++);
}

static void put_num(struct line *l, uint64_t val, unsigned base, int width) {
	char tmp[20];
	int n = 0;

	do {
		tmp[n++] = "0123456789abcdef"[val % base];
		val /= base;
	} while (val);
	while (n < width)
		tmp[n++] = '0';
	while (n)
		put(l, tmp[--n]);
}

static void screen_char(char c) {
	if (c == '\n')
		flanterm_write(term, "\r", 1);
	flanterm_write(term, &c, 1);
}

void kmsg(const char *fmt, ...) {
	struct line l = { .len = 0 };
	va_list ap;

	put_str(&l, "[largepapa] ");
	va_start(ap, fmt);
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			put(&l, *fmt);
			continue;
		}
		fmt++;

		int width = 0;
		if (fmt[0] == '0' && fmt[1] >= '1' && fmt[1] <= '9') {
			width = fmt[1] - '0';
			fmt += 2;
		}

		bool wide = false;
		while (*fmt == 'l' || *fmt == 'z') {
			wide = true;
			fmt++;
		}
		if (*fmt == '\0')
			break;

		switch (*fmt) {
		case 's':
			put_str(&l, va_arg(ap, const char *));
			break;
		case 'c':
			put(&l, (char)va_arg(ap, int));
			break;
		case 'd': {
			int64_t v = wide ? va_arg(ap, int64_t) : va_arg(ap, int);
			if (v < 0)
				put(&l, '-');
			put_num(&l, v < 0 ? -(uint64_t)v : (uint64_t)v, 10, 0);
			break;
		}
		case 'u':
		case 'x': {
			uint64_t v = wide ? va_arg(ap, uint64_t) : va_arg(ap, unsigned);
			put_num(&l, v, *fmt == 'x' ? 16 : 10, width);
			break;
		}
		case 'p':
			put_str(&l, "0x");
			put_num(&l, (uint64_t)va_arg(ap, void *), 16, 0);
			break;
		default: // includes %%
			put(&l, *fmt);
		}
	}
	va_end(ap);

	// one message = one line, so callers dont pass a \n
	l.buf[l.len++] = '\n';
	l.buf[l.len] = '\0';

	uint64_t flags = irq_save();
	for (size_t i = 0; i < l.len; i++)
		ring[ring_pos++ % RING_SIZE] = l.buf[i];
	serial_puts(l.buf);
	if (term) {
		for (size_t i = 0; i < l.len; i++)
			screen_char(l.buf[i]);
	}
	irq_restore(flags);
}

void kmsg_replay(void) {
	if (term == NULL)
		return;
	for (size_t i = ring_pos > RING_SIZE ? ring_pos - RING_SIZE : 0; i < ring_pos; i++)
		screen_char(ring[i % RING_SIZE]);
}
