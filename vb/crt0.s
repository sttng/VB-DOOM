/* Virtual Boy startup, interrupt entries and ROM vectors */
	.section .text.start, "ax"
	.global _start
	.align 1
_start:
	/* WRAM is pseudostatic RAM: 200us after power-up (this loop takes
	   1.6 ms or more), then 8 dummy reads before any other access */
	movea	0x2000, r0, r6
1:	add	-1, r6
	bne	1b
	movhi	0x0500, r0, r6
	ld.h	0[r6], r7
	ld.h	0[r6], r7
	ld.h	0[r6], r7
	ld.h	0[r6], r7
	ld.h	0[r6], r7
	ld.h	0[r6], r7
	ld.h	0[r6], r7
	ld.h	0[r6], r7

	/* interrupts off, NP cleared */
	movea	0x1000, r0, r6
	ldsr	r6, sr5			/* PSW = ID */

	/* instruction cache: its contents are undefined at power-up, so clear
	   all 128 entries before turning it on */
	ldsr	r0, sr24		/* CHCW = 0: off */
	ori	0x8001, r0, r6		/* ICC, 128 entries from entry 0 */
	ldsr	r6, sr24
	mov	2, r6
	ldsr	r6, sr24		/* CHCW = ICE */

	movhi	hi(__stack_top), r0, sp
	movea	lo(__stack_top), sp, sp
	movhi	hi(__gp), r0, gp
	movea	lo(__gp), gp, gp
	mov	r0, tp

	/* copy .data from ROM to WRAM */
	movhi	hi(__data_lma), r0, r7
	movea	lo(__data_lma), r7, r7
	movhi	hi(__data_start), r0, r6
	movea	lo(__data_start), r6, r6
	movhi	hi(__data_end), r0, r8
	movea	lo(__data_end), r8, r8
	br	3f
2:	ld.w	0[r7], r9
	st.w	r9, 0[r6]
	add	4, r7
	add	4, r6
3:	cmp	r8, r6
	bl	2b

	/* clear .bss */
	movhi	hi(__bss_start), r0, r6
	movea	lo(__bss_start), r6, r6
	movhi	hi(__bss_end), r0, r8
	movea	lo(__bss_end), r8, r8
	br	5f
4:	st.w	r0, 0[r6]
	add	4, r6
5:	cmp	r8, r6
	bl	4b

	movhi	hi(_main), r0, r6
	movea	lo(_main), r6, r6
	jal	9f
9:	add	4, lp
	jmp	[r6]
	halt

/* interrupt entry stubs: save the scratch registers the C ABI clobbers,
   call the C handler, restore, reti */
	.macro	ISR name, handler
	.global	\name
	.align	1
\name:
	addi	-72, sp, sp
	st.w	r1, 0[sp]
	st.w	r6, 4[sp]
	st.w	r7, 8[sp]
	st.w	r8, 12[sp]
	st.w	r9, 16[sp]
	st.w	r10, 20[sp]
	st.w	r11, 24[sp]
	st.w	r12, 28[sp]
	st.w	r13, 32[sp]
	st.w	r14, 36[sp]
	st.w	r15, 40[sp]
	st.w	r16, 44[sp]
	st.w	r17, 48[sp]
	st.w	r18, 52[sp]
	st.w	r19, 56[sp]
	st.w	r30, 60[sp]
	st.w	lp, 64[sp]
	mov	sp, r6			/* the handler gets the save area */
	movhi	hi(\handler), r0, r1
	movea	lo(\handler), r1, r1
	jal	8f
8:	add	4, lp
	jmp	[r1]
	ld.w	0[sp], r1
	ld.w	4[sp], r6
	ld.w	8[sp], r7
	ld.w	12[sp], r8
	ld.w	16[sp], r9
	ld.w	20[sp], r10
	ld.w	24[sp], r11
	ld.w	28[sp], r12
	ld.w	32[sp], r13
	ld.w	36[sp], r14
	ld.w	40[sp], r15
	ld.w	44[sp], r16
	ld.w	48[sp], r17
	ld.w	52[sp], r18
	ld.w	56[sp], r19
	ld.w	60[sp], r30
	ld.w	64[sp], lp
	addi	72, sp, sp
	reti
	.endm

	/* timer: _vb_timer_isr in vbsound.c */
	ISR	_isr_vip_entry, _vb_vip_isr
	ISR	_isr_null_entry, _vb_null_isr

/* ROM header + vectors, placed at the end of ROM by the linker script */
	.section .vbheader, "a"
	.ascii	"DOOM VB             "	/* 20 byte title */
	.byte	0,0,0,0,0			/* reserved */
	.ascii	"FD"				/* maker */
	.ascii	"VDMJ"				/* game code */
	.byte	0				/* version */

	.section .vbvectors, "ax"
	.macro	VEC target
	.align	4
	add	-4, sp
	st.w	r1, 0[sp]
	movhi	hi(\target), r0, r1
	movea	lo(\target), r1, r1
	jmp	[r1]
	.endm
	/* 0xFE00 keypad, 0xFE10 timer, 0xFE20 expansion, 0xFE30 link, 0xFE40 VIP */
	VEC	_isr_null_pop
	VEC	_vb_timer_isr		/* vbsound.c: r1 pushed here, popped there */
	VEC	_isr_null_pop
	VEC	_isr_null_pop
	VEC	_isr_vip_pop
	.fill	0x160 - 0x50, 1, 0
	/* 0xFF60 FPU, 0xFF80 div0, 0xFF90 illegal, 0xFFA0/B0 trap, 0xFFC0 addr trap, 0xFFD0 duplexed */
	.rept	9
	.align	4
	movhi	hi(_vb_exc_entry), r0, r1
	movea	lo(_vb_exc_entry), r1, r1
	jmp	[r1]
	.endr
	.align	4
	/* 0xFFF0 reset */
	movhi	hi(_start), r0, r1
	movea	lo(_start), r1, r1
	jmp	[r1]

	.section .text
	.align	1
_isr_null_pop:
	ld.w	0[sp], r1
	add	4, sp
	jr	_isr_null_entry
_isr_vip_pop:
	ld.w	0[sp], r1
	add	4, sp
	jr	_isr_vip_entry

/* CPU exceptions (FPU, divide by zero, illegal opcode, trap, duplexed):
   report them on screen, never return */
	.global	_vb_exc_entry
_vb_exc_entry:
	stsr	sr4, r6			/* ECR */
	stsr	sr0, r7			/* EIPC */
	stsr	sr2, r8			/* FEPC */
	mov	sp, r9
	movhi	hi(__stack_top), r0, sp
	movea	lo(__stack_top), sp, sp
	movhi	hi(_vb_fatal), r0, r1
	movea	lo(_vb_fatal), r1, r1
	jmp	[r1]
