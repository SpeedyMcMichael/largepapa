#ifndef TERM_H
#define TERM_H

#include "flanterm/flanterm.h"

/* The framebuffer console, set up in kmain(). NULL until flanterm is running. */
extern struct flanterm_context *term;

#endif
