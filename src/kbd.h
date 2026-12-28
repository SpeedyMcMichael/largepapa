#ifndef KBD_H
#define KBD_H

void kbd_init(void); // needs apic_init() first

int kbd_poll(void);	// next character, -1 if nobody typed anything
char kbd_getc(void);	// waits for one, interrupts have to be on

#endif
