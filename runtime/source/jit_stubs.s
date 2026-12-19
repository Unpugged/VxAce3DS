@ Shared routines of the Ruby-to-ARM compiler (jit.c), called by the code it generates.
@
@ While generated code runs:
@   r4 = mrb          r5 = mrb->c->ci (the current call frame)
@   r6 = ci->stack (the Ruby registers: register n is [r6, #n*4])
@   r7 = mrb->c       r8 = &mrb->method_epoch (mrb->const_epoch follows it)
@   r0-r3, r9-r12 and lr are free between instructions.

#include "jit_layout.h"

	.arm
	.text
	.align	2

	.macro	FUNC name
	.global	\name
	.type	\name, %function
\name:
	.endm

	.macro	RELOAD
	ldr	r5, [r7, #CTX_CI]
	ldr	r6, [r5, #CI_STACK]
	.endm

@ int jit_run(mrb_state *mrb, void *code, uint32_t *epochs)
FUNC jit_run
	push	{r4-r11, lr}
	sub	sp, sp, #4
	mov	r4, r0
	mov	r8, r2
	ldr	r7, [r4, #4]
	RELOAD
	bx	r1

@ Ways back to the interpreter, which goes on at ci->pc.
FUNC jit_exit_resume            @ in whatever frame is current
	mov	r0, #EXIT_RESUME
	b	1f
FUNC jit_exit_raise             @ mrb->exc is set
	mov	r0, #EXIT_RAISE
	b	1f
FUNC jit_exit_switch            @ a C function switched fibers; its value is in mrb->jit_ret
	mov	r0, #EXIT_SWITCH
	b	1f
FUNC jit_exit_at                @ r0 = an instruction the interpreter has to run
	str	r0, [r5, #CI_PC]
FUNC jit_exit_bail
	mov	r0, #EXIT_BAIL
1:	add	sp, sp, #4
	pop	{r4-r11, pc}

@ ------------------------------------------------------------------ method calls
@ r0 = receiver, r1 = site, lr = where to go on
FUNC jit_s_send
	tst	r0, #3
	bne	2f
	cmp	r0, #QUNDEF
	bls	2f
	ldr	r2, [r0]                @ class
1:	ldr	r3, [r1]
	cmp	r2, r3
	bne	3f
	ldr	r12, [r1, #SITE_EPOCH]
	ldr	r3, [r8]
	cmp	r12, r3
	ldreq	pc, [r1, #SITE_HANDLER]
	b	3f
2:	tst	r0, #1
	ldrne	r2, [r4, #MRB_INTEGER_CLASS]
	bne	1b
	tst	r0, #2
	ldrne	r2, [r4, #MRB_SYMBOL_CLASS]
	bne	1b
	cmp	r0, #4
	ldrcc	r2, [r4, #MRB_NIL_CLASS]
	ldreq	r2, [r4, #MRB_FALSE_CLASS]
	ldrhi	r2, [r4, #MRB_TRUE_CLASS]
	b	1b
3:	ldr	r12, [r1, #SITE_NEXT]   @ another class, or methods changed: try the call's other sites
	cmp	r12, #0
	beq	5f
	mov	r10, r1                 @ the first site
4:	mov	r1, r12
	ldr	r3, [r1]
	cmp	r2, r3
	ldreq	r12, [r1, #SITE_EPOCH]
	ldreq	r3, [r8]
	cmpeq	r12, r3
	ldreq	pc, [r1, #SITE_HANDLER]
	ldr	r12, [r1, #SITE_NEXT]
	cmp	r12, #0
	bne	4b
	mov	r1, r10
5:	mov	r11, lr
	mov	r2, r0
	mov	r0, r4
	bl	jit_send_miss           @ returns the site to use
	mov	r1, r0
	ldr	r12, [r1, #SITE_ARGOFF]
	ldr	r0, [r6, r12]
	mov	lr, r11
	ldr	pc, [r1, #SITE_HANDLER]

@ Handlers: same inputs. The result goes to the receiver's register.

FUNC jit_h_bail                 @ leave this call to the interpreter
	ldr	r0, [r1, #SITE_OPPC]
	b	jit_exit_at

FUNC jit_h_ruby                 @ a Ruby method: push its frame and jump to its code
	ldr	r12, [r7, #CTX_CIEND]
	add	r3, r5, #CI_SIZE
	cmp	r3, r12
	bcs	jit_h_bail
	ldr	r12, [r7, #CTX_SVARS]
	cmp	r12, #0
	bne	3f
1:	add	r12, r1, #SITE_RETPC
	ldm	r12, {r0, r2, r9, r10, r11, r12}
	str	r0, [r5, #CI_PC]
	stmia	r3!, {r2, r9, r10}      @ argument count and flags, mid, proc
	mov	r0, #0
	str	r0, [r3], #4            @ blk
	ldr	r0, [r1, #SITE_ARGOFF]
	add	r6, r6, r0
	stmia	r3, {r6, r11, r12, lr}  @ stack, pc, target_class, native_ret
	add	r5, r5, #CI_SIZE
	str	r5, [r7, #CTX_CI]
	ldr	r2, [r1, #SITE_NILOFF]
	mov	r0, #0
	str	r0, [r6, r2]            @ no block
	ldr	r2, [r1, #SITE_ROOM]
	ldr	r3, [r7, #CTX_STEND]
	add	r2, r6, r2
	cmp	r2, r3
	bcs	2f
	ldr	r2, [r1, #SITE_IREP]
	ldr	pc, [r2, #IREP_JIT_ENTRY]
2:	mov	r10, r1                 @ the Ruby stack has to grow
	mov	r0, r4
	ldr	r1, [r1, #SITE_ROOM]
	lsr	r1, r1, #2
	bl	mrb_stack_extend
	ldr	r6, [r5, #CI_STACK]
	ldr	r2, [r10, #SITE_IREP]
	ldr	pc, [r2, #IREP_JIT_ENTRY]
3:	ldr	r2, [r7, #CTX_CIBASE]   @ the new frame starts without special variables
	sub	r2, r3, r2
	lsr	r2, r2, #3
	mov	r0, #0
	str	r0, [r12, r2]
	b	1b

@ The element of an array: r0 = array, r1 = site. Goes to \other if the index isn't a whole number inside it.
	.macro	ARY_ELEMENT other
	ldr	r12, [r1, #SITE_ARGOFF]
	add	r12, r6, r12
	ldr	r3, [r12, #4]           @ index
	tst	r3, #1
	beq	\other
	ldr	r2, [r0, #4]
	ands	r9, r2, #FL_ARY_EMBED
	lsrne	r9, r9, #12             @ up to 3 elements are in the object: length + 1
	subne	r9, r9, #1
	addne	r10, r0, #ARY_EMBEDDED
	ldreq	r9, [r0, #ARY_HEAP_LEN]
	ldreq	r10, [r0, #ARY_HEAP_PTR]
	asr	r3, r3, #1
	cmp	r3, r9
	bcs	\other                 @ past the end, or negative
	ldr	r0, [r10, r3, lsl #2]
	str	r0, [r12]
	bx	lr
	.endm

FUNC jit_h_aget                 @ Array#[] with one argument, called as a method
	ARY_ELEMENT jit_h_call

FUNC jit_h_call                 @ a C function, or anything jit_call does in C
	mov	r0, r4
	mov	r2, lr
	bl	jit_call                @ returns where to go on
	mov	r3, r0
	RELOAD
	bx	r3

FUNC jit_h_leaf                 @ a C function that only looks at self (MRB_MT_LEAF)
	mov	r10, r1
	mov	r11, lr
	mov	r1, r0
	mov	r0, r4
	ldr	r12, [r10, #SITE_IREP]
	blx	r12
	ldr	r1, [r10, #SITE_ARGOFF]
	str	r0, [r6, r1]
	bx	r11

FUNC jit_h_not                  @ BasicObject#!
	bics	r0, r0, #4
	ldr	r2, [r1, #SITE_ARGOFF]
	moveq	r0, #12
	movne	r0, #4
	str	r0, [r6, r2]
	bx	lr

FUNC jit_h_attr                 @ attr_reader of an object with a shape
	ldr	r2, [r0, #4]
	tst	r2, #FL_SHAPED
	beq	1f
	ldr	r2, [r0, #8]
	cmp	r2, #0
	beq	1f
	ldr	r3, [r2]
	ldr	r12, [r1, #SITE_SHAPE]
	cmp	r3, r12
	bne	1f
	ldr	r3, [r1, #SITE_IVOFF]
	ldr	r0, [r2, r3]
	cmp	r0, #QUNDEF
	ldr	r2, [r1, #SITE_ARGOFF]
	moveq	r0, #0
	str	r0, [r6, r2]
	bx	lr
1:	mov	r11, lr
	mov	r2, r0
	mov	r0, r4
	bl	jit_attr_slow           @ also notes the shape for next time
	RELOAD
	bx	r11

@ Calls that always go through C: with a block, super
FUNC jit_s_callx
	mov	r0, r4
	mov	r2, lr
	bl	jit_callx
	mov	r3, r0
	RELOAD
	bx	r3

@ x[i] and x[i] = y: r0 = x, r1 = site
FUNC jit_s_getidx
	tst	r0, #3
	bne	jit_s_send              @ a method call
	cmp	r0, #QUNDEF
	bls	jit_s_send
	ldr	r3, =MRB_IDX_CLASS
	ldr	r2, [r0]
	ldr	r3, [r4, r3]
	cmp	r2, r3
	bne	jit_s_setidx
	ARY_ELEMENT jit_s_setidx

FUNC jit_s_setidx               @ what the interpreter does without a call goes through C
	mov	r10, r1
	mov	r11, lr
	mov	r0, r4
	mov	r2, lr
	bl	jit_index               @ returns where to go on, or 0: a method call
	mov	r3, r0
	RELOAD
	cmp	r3, #0
	bxne	r3
	mov	r1, r10
	mov	lr, r11
	ldr	r12, [r1, #SITE_ARGOFF]
	ldr	r0, [r6, r12]
	b	jit_s_send
	.ltorg

@ yield: r1 = site
@ An ordinary block, with room for its frame, starts here. The rest goes through C.
FUNC jit_s_blkcall
	ldr	r12, [r1, #SITE_ARGOFF]
	ldr	r0, [r6, r12]
	tst	r0, #3
	bne	9f
	cmp	r0, #QUNDEF
	bls	9f
	ldr	r2, [r0, #4]
	and	r3, r2, #0xff
	cmp	r3, #TT_PROC
	bne	9f
	tst	r2, #FL_PROC_OTHER
	bne	9f
	tst	r2, #FL_PROC_ENVSET
	beq	9f
	ldr	r2, [r7, #CTX_CIEND]
	add	r3, r5, #CI_SIZE
	cmp	r3, r2
	bcs	9f
	ldr	r10, [r7, #CTX_SVARS]
	cmp	r10, #0
	beq	2f
	ldr	r2, [r7, #CTX_CIBASE]   @ the new frame starts without special variables
	sub	r2, r3, r2
	lsr	r2, r2, #3
	mov	r9, #0
	str	r9, [r10, r2]
2:
	ldr	r9, [r0, #PROC_BODY]
	cmp	r9, #0
	beq	9f
	ldrh	r10, [r9, #IREP_NREGS]
	ldr	r2, [r7, #CTX_STEND]
	add	r12, r6, r12            @ the block's registers
	add	r10, r12, r10, lsl #2   @ and their end
	cmp	r10, r2
	bcs	9f
	ldr	r2, [r1, #SITE_RETPC]
	str	r2, [r5, #CI_PC]
	mov	r5, r3
	mov	r6, r12
	ldr	r12, [r0, #PROC_ENV]
	ldr	r2, [r1, #SITE_N]
	ldr	r3, [r12, #ENV_MID]
	str	r2, [r5]                @ argument count and flags
	str	r3, [r5, #4]
	str	r0, [r5, #8]
	ldr	r3, [r9, #IREP_ISEQ]
	mov	r0, #0
	str	r0, [r5, #CI_BLK]
	str	r6, [r5, #CI_STACK]
	str	r3, [r5, #CI_PC]
	ldr	r3, [r12]               @ the class methods are defined in
	str	lr, [r5, #CI_NATIVE_RET]
	str	r3, [r5, #CI_U]
	str	r5, [r7, #CTX_CI]
	ldr	r3, [r12, #ENV_STACK]
	add	r2, r6, r2, lsl #2
	ldr	r3, [r3]
	add	r2, r2, #4              @ after self and the arguments, all is nil
	str	r3, [r6]                @ self
1:	cmp	r2, r10
	strcc	r0, [r2], #4
	bcc	1b
	ldr	r3, [r9, #IREP_JIT_ENTRY]
	cmp	r3, #0
	beq	jit_exit_resume         @ not compiled (yet)
	bx	r3
9:	mov	r0, r4
	mov	r2, lr
	bl	jit_blkcall
	mov	r3, r0
	RELOAD
	bx	r3

@ r0 = return value; the word at lr = the return instruction, for when the interpreter has to do it
FUNC jit_s_return
	ldr	r1, [r5, #CI_NATIVE_RET]
	cmp	r1, #0
	beq	1f
	ldr	r2, [r5, #CI_BLK]
	cmp	r2, #0
	bne	2f
	ldr	r2, [r5, #CI_U]
	cmp	r2, #0
	beq	1f
	ldrb	r3, [r2, #4]
	cmp	r3, #TT_ENV             @ a block still refers to this frame's variables
	beq	2f
	str	r0, [r6]
	sub	r5, r5, #CI_SIZE
	str	r5, [r7, #CTX_CI]
	ldr	r6, [r5, #CI_STACK]
	bx	r1
1:	ldr	r0, [lr]
	b	jit_exit_at
2:	ldr	r1, [lr]                @ keep ci->pc right in case that runs out of memory
	str	r1, [r5, #CI_PC]
	mov	r1, r0
	mov	r0, r4
	bl	jit_return              @ returns where to go on
	mov	r3, r0
	RELOAD
	bx	r3

@ ------------------------------------------------------------------ variables and constants
@ The environment of a block's outer variables: r2 = how many blocks further out, r3 = which variable.
@ Leaves the environment in r12 and its variables in r10. Goes to \none if there's no such variable.
	.macro	UPVAR none
	ldr	r12, [r5, #CI_PROC]
	b	2f
1:	ldr	r12, [r12, #PROC_UPPER]
	cmp	r12, #0
	beq	\none
2:	subs	r2, r2, #1
	bcs	1b
	ldr	r9, [r12, #4]
	tst	r9, #FL_PROC_ENVSET
	beq	\none
	ldr	r12, [r12, #PROC_ENV]
	ldr	r2, [r12, #4]
	ldr	r10, [r12, #ENV_STACK]
	lsl	r9, r2, #10
	cmp	r3, r9, lsr #22         @ MRB_ENV_LEN: the low 10 bits of the flags
	bcs	\none
	.endm

FUNC jit_s_getupvar             @ returns the value in r0
	UPVAR 9f
	ldr	r0, [r10, r3, lsl #2]
	bx	lr
9:	mov	r0, #0
	bx	lr

FUNC jit_s_setupvar             @ r0 = value
	UPVAR 9f
	str	r0, [r10, r3, lsl #2]
	tst	r2, #GC_BLACK_BIT
	bxeq	lr
	mov	r10, lr                 @ the collector has already been through the environment
	mov	r0, r4
	mov	r1, r12
	bl	mrb_write_barrier
	bx	r10
9:	bx	lr

@ r1 = site {shape, value offset, name, name hash}; returns self's instance variable in r0
FUNC jit_s_getiv
	ldr	r0, [r6]
	tst	r0, #3
	bne	5f
	cmp	r0, #QUNDEF
	bls	5f
	ldr	r2, [r0, #4]
	tst	r2, #FL_SHAPED
	beq	5f
	and	r2, r2, #0xff
	cmp	r2, #TT_OBJECT
	cmpne	r2, #TT_CDATA
	bne	5f
	ldr	r2, [r0, #8]
	cmp	r2, #0
	beq	5f
	ldr	r3, [r2]
	ldr	r12, [r1]
	cmp	r3, r12
	bne	2f
	ldr	r3, [r1, #4]
1:	ldr	r0, [r2, r3]
	cmp	r0, #QUNDEF
	moveq	r0, #0
	bx	lr
2:	ldr	r12, [r3, #20]          @ another shape: look the name up in its index
	cmp	r12, #0
	beq	5f
	ldr	r9, [r1, #12]
	ldr	r0, [r1, #8]
3:	ldrb	r10, [r12, r9]
	cmp	r10, #0
	beq	4f
	add	r11, r12, r10, lsl #2
	ldr	r11, [r11, #252]
	cmp	r11, r0
	addne	r9, r9, #1
	andne	r9, r9, #255
	bne	3b
	str	r3, [r1]
	lsl	r3, r10, #2
	str	r3, [r1, #4]
	b	1b
4:	mov	r0, #0
	bx	lr
5:	mov	r11, lr
	mov	r0, r4
	bl	jit_getiv_slow
	RELOAD
	bx	r11

@ r1 = site {epoch, value, ...}; returns the constant in r0
FUNC jit_s_getconst
	ldr	r2, [r1]
	ldr	r3, [r8, #4]
	cmp	r2, r3
	ldreq	r0, [r1, #4]
	bxeq	lr
	mov	r11, lr
	mov	r0, r4
	bl	jit_getconst_slow
	RELOAD
	bx	r11

@ r1 = the variable's entry in mrb->gv_cache, r2 = name; returns the global in r0
FUNC jit_s_getgv
	ldr	r3, [r1]
	cmp	r3, r2
	bne	1f
	ldr	r3, [r1, #4]
	cmp	r3, #0
	ldrne	r0, [r3]
	bxne	lr
1:	mov	r11, lr
	mov	r0, r4
	mov	r1, r2
	bl	mrb_gv_get
	RELOAD
	bx	r11

@ ------------------------------------------------------------------ everything else
@ An instruction done in C: r1 = {function, next pc, this pc, operands}. The function returns 0 when
@ it's done, 1 to leave the instruction to the interpreter, 2 if it raised.
FUNC jit_s_op
	mov	r11, lr
	mov	r10, r1
	ldr	r2, [r1, #4]
	str	r2, [r5, #CI_PC]
	mov	r0, r4
	ldr	r12, [r1]
	blx	r12
	RELOAD
	cmp	r0, #0
	bxeq	r11
	cmp	r0, #1
	bne	jit_exit_raise
	ldr	r0, [r10, #8]
	b	jit_exit_at

@ The same, but the function returns where to go on.
FUNC jit_s_opjump
	ldr	r2, [r1, #4]
	str	r2, [r5, #CI_PC]
	mov	r0, r4
	ldr	r12, [r1]
	blx	r12
	mov	r3, r0
	RELOAD
	bx	r3

@ Self-test: called with the address of two generated instructions (add r0, r0, #1 / bx lr).
FUNC jit_call_test
	bx	r1

@ Two ways to make the processor forget instructions it has already read.
@ Luma3DS's own system call, InvalidateEntireInstructionCache:
FUNC jit_sync_luma
	svc	0x94
	bx	lr
@ the same, by running a few instructions as the kernel (svcBackdoor):
FUNC jit_sync_kernel
	push	{r4, lr}
	adr	r0, 1f
	svc	0x7B
	pop	{r4, pc}
1:	cpsid	aif
	mov	r0, #0
	mcr	p15, 0, r0, c7, c10, 4  @ finish pending writes
	mcr	p15, 0, r0, c7, c5, 0   @ instruction cache
	mcr	p15, 0, r0, c7, c5, 6   @ branch targets
	mcr	p15, 0, r0, c7, c10, 4
	mcr	p15, 0, r0, c7, c5, 4   @ instructions already fetched
	bx	lr
