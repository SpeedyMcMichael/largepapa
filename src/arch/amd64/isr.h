#ifndef ISR_H
#define ISR_H

// FINALLY AFTER 3 FUCKING MONTHS I WORK ON THIS PIECE OF SHIT

struct cpu_state;

// called from isr_common in isr.asm w/ a ptr to the saved regs
void isr_handler(struct cpu_state *r);

#endif
