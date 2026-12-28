extern isr_handler
global isr_stub_table

section .text

%macro ISR_NOERR 1
isr_stub_%1:
	push qword 0		; dummy error code
	push qword %1		; vector number
	jmp isr_common
%endmacro

%macro ISR_ERR 1
isr_stub_%1:
	push qword %1		; CPU already pushed the error code
	jmp isr_common
%endmacro

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR 8
ISR_NOERR 9
ISR_ERR 10
ISR_ERR 11
ISR_ERR 12
ISR_ERR 13
ISR_ERR 14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR 17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR 21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR 29
ISR_ERR 30
ISR_NOERR 31			; tbh i just used qa yyp C-a q and 31@a to populate this lmao

; 32-255 are hardware interrupts. nasm can count these itself, im not doing 224 of them
%assign i 32
%rep 224
	ISR_NOERR %[i]
%assign i i+1
%endrep

isr_common:
	; save regs, call C handler, restore, iretq :3
	push rax
	push rbx
	push rcx
	push rdx
	push rsi
	push rdi
	push rbp
	push r8
	push r9
	push r10
	push r11
	push r12
	push r13
	push r14
	push r15

	cld			; sysv abi wants DF clear
	mov rdi, rsp 		; pass ptr to saved-reg struct as arg
	call isr_handler

	pop r15
	pop r14
	pop r13
	pop r12
	pop r11
	pop r10
	pop r9
	pop r8
	pop rbp
	pop rdi
	pop rsi
	pop rdx
	pop rcx
	pop rbx
	pop rax

	add rsp, 16		; pop vector + errno pushed by stub
	iretq

section .rodata
align 8
isr_stub_table:
%assign i 0
%rep 256
	dq isr_stub_%+i
%assign i i+1
%endrep

section .note.GNU-stack noalloc noexec nowrite progbits
