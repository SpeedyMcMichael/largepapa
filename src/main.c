#include <stdint.h>
#include <stddef.h>
#include <limine.h>
#include "io.h"
#include "term.h"
#include "flanterm/flanterm_backends/fb.h"
#include "panic.h"
#include "pmm.h"
#include "vmm.h"
#include "kmsg.h"
#include "kbd.h"
#include "acpi.h"
#include "pci.h"
#include "arch/amd64/gdt.h"
#include "arch/amd64/idt.h"
#include "arch/amd64/apic.h"
#include "arch/amd64/cpu.h"
#include "arch/amd64/cpuid.h"

// Set the base revision to 6, this is recommended as this is the latest
// base revision described by the Limine boot protocol specification.
// See specification for further info.

__attribute__((used, section(".limine_requests")))
static volatile uint64_t limine_base_revision[] = LIMINE_BASE_REVISION(6);

// The Limine requests can be placed anywhere, but it is important that
// the compiler does not optimise them away, so, usually, they should
// be made volatile or equivalent, _and_ they should be accessed at least
// once or marked as used with the "used" attribute as done here.

__attribute__((used, section(".limine_requests")))
static volatile struct limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST_ID,
    .revision = 0
};

// Finally, define the start and end markers for the Limine requests.
// These can also be moved anywhere, to any .c file, as seen fit.

__attribute__((used, section(".limine_requests_start")))
static volatile uint64_t limine_requests_start_marker[] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests_end")))
static volatile uint64_t limine_requests_end_marker[] = LIMINE_REQUESTS_END_MARKER;

// Whether COM1 exists and passed its self-test, see io.h.
bool serial_ok;

// The framebuffer console, see term.h.
struct flanterm_context *term;

// Type at the kernel. It just echoes, this is where a shell goes one day.
static void echo_forever(void) {
    for (;;) {
        char c = kbd_getc();
        uint64_t flags = irq_save(); // kmsg from an interrupt uses the terminal too
        if (c == '\n') {
            flanterm_write(term, "\r\n", 2);
        } else if (c == '\b') {
            flanterm_write(term, "\b \b", 3);
        } else if (c >= ' ' || c == '\t') {
            flanterm_write(term, &c, 1);
        }
        irq_restore(flags);
    }
}

// The following will be our kernel's entry point.
// If renaming kmain() to something else, make sure to change the
// linker script accordingly.
void kmain(void) {
    // No UART is fine (most laptops), we just don't get serial logs.
    init_serial();
    if (serial_ok) {
        kmsg("UART COM1 init'd successfully :3");
    }

    // Do these early so anything that blows up past here gets a register dump.
    gdt_init();
    idt_init();
    kmsg("GDT + IDT loaded");

    // Ensure the bootloader actually understands our base revision (see spec).
    if (!LIMINE_BASE_REVISION_SUPPORTED(limine_base_revision)) {
        panic("limine doesn't support our base revision");
    }

    // Ensure we got a framebuffer.
    if (framebuffer_request.response == NULL
     || framebuffer_request.response->framebuffer_count < 1) {
        panic("no framebuffer");
    }

    // Fetch the first framebuffer.
    struct limine_framebuffer *framebuffer = framebuffer_request.response->framebuffers[0];

    term = flanterm_fb_init(
        NULL, NULL,                 // no allocator yet, use flanterm's static pool
        framebuffer->address, framebuffer->width, framebuffer->height, framebuffer->pitch,
        framebuffer->red_mask_size, framebuffer->red_mask_shift,
        framebuffer->green_mask_size, framebuffer->green_mask_shift,
        framebuffer->blue_mask_size, framebuffer->blue_mask_shift,
        NULL,                       // canvas (needs a real allocator)
        NULL, NULL, NULL, NULL, NULL, NULL, // default colours
        NULL, 0, 0, 1,              // built-in 8x16 font
        0, 0, 0,                    // auto scale, no margin
        FLANTERM_FB_ROTATE_0, true);
    if (term == NULL) {
        panic("flanterm wouldn't start");
    }

    // Catch the screen up on what got logged before it existed.
    kmsg_replay();

    // After the console, so if these panic you can actually read it.
    pmm_init();
    vmm_init();

    cpuid_log();
    acpi_log();
    pci_init();

    apic_init();
    timer_init();
    kbd_init();
    asm volatile ("sti");
    kmsg("interrupts on");

    static const char msg[] = "\x1b[1;36mthar she blows\x1b[0m\r\n";
    flanterm_write(term, msg, sizeof(msg) - 1);

    echo_forever();
}
