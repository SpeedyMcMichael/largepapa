#ifndef KMSG_H
#define KMSG_H

// Kernel log. Goes to serial, the screen (once it's up) and an in-memory ring
// buffer, so there's something for a dmesg to read one day.
// Does %s %c %d %u %x %p %%, plus l/z sizes (%lu, %zu, %lx).
// Padding is only %02x style: zeros, one digit wide, unsigned numbers.
__attribute__((format(printf, 1, 2))) void kmsg(const char *fmt, ...);

// Reprint the buffer on the screen, for whatever got logged before it existed
void kmsg_replay(void);

#endif
