| SPDX-License-Identifier: MPL-2.0
| From AHI's register calls to C, and back. d2-d7/a2-a6 are preserved.
	.text
	.globl	_start
_start:	moveq	#-1,d0		| not a program
	rts

	.macro	ENTER name
	.globl	_lvo_\name
_lvo_\name:
	movem.l	d2-d7/a2-a6,-(sp)
	.endm
	.macro	LEAVE name, bytes
	jsr	_driver_\name
	lea	\bytes(sp),sp
	movem.l	(sp)+,d2-d7/a2-a6
	rts
	.endm

	ENTER	init		| d0 library, a0 segment list, a6 exec
	move.l	a6,-(sp)
	move.l	a0,-(sp)
	move.l	d0,-(sp)
	LEAVE	init, 12

	ENTER	open		| a6 library
	move.l	a6,-(sp)
	LEAVE	open, 4

	ENTER	close
	move.l	a6,-(sp)
	LEAVE	close, 4

	ENTER	expunge
	move.l	a6,-(sp)
	LEAVE	expunge, 4

	ENTER	alloc		| a1 tags, a2 audio control
	move.l	a2,-(sp)
	move.l	a1,-(sp)
	LEAVE	alloc, 8

	ENTER	free		| a2 audio control
	move.l	a2,-(sp)
	LEAVE	free, 4

	ENTER	start		| d0 flags, a2 audio control
	move.l	a2,-(sp)
	move.l	d0,-(sp)
	LEAVE	start, 8

	ENTER	stop
	move.l	a2,-(sp)
	move.l	d0,-(sp)
	LEAVE	stop, 8

	ENTER	attr		| d0 attribute, d1 argument, d2 default, a1 tags, a2 audio control
	move.l	a2,-(sp)
	move.l	a1,-(sp)
	move.l	d2,-(sp)
	move.l	d1,-(sp)
	move.l	d0,-(sp)
	LEAVE	attr, 20

	ENTER	control		| d0 attribute, d1 argument, a2 audio control
	move.l	a2,-(sp)
	move.l	d1,-(sp)
	move.l	d0,-(sp)
	LEAVE	control, 12

| AHIsub_Disable and AHIsub_Enable preserve every register.
	.globl	_lvo_disable
_lvo_disable:
	movem.l	d0-d1/a0-a1/a6,-(sp)
	move.l	_SysBase,a6
	jsr	-132(a6)	| Forbid
	movem.l	(sp)+,d0-d1/a0-a1/a6
	rts
	.globl	_lvo_enable
_lvo_enable:
	movem.l	d0-d1/a0-a1/a6,-(sp)
	move.l	_SysBase,a6
	jsr	-138(a6)	| Permit
	movem.l	(sp)+,d0-d1/a0-a1/a6
	rts

	.globl	_lvo_null
_lvo_null:
	moveq	#0,d0
	rts
	.globl	_lvo_unknown	| AHIS_UNKNOWN: ahi.device does it
_lvo_unknown:
	moveq	#-1,d0
	rts

| Takes ColdReboot()'s place in exec: stops the DMA, then goes on to the vector that was there (another driver's, or
| exec's), with the registers and the stack of the caller.
	.globl	_reboot_entry
_reboot_entry:
	subq.l	#4,sp
	movem.l	d0-d1/a0-a1,-(sp)
	jsr	_reboot_prepare
	move.l	_old_reboot,16(sp)
	movem.l	(sp)+,d0-d1/a0-a1
	rts

| ULONG call_timer(APTR function, struct AHIAudioCtrlDrv *): ahiac_PreTimer and ahiac_PostTimer want the audio
| control in a2 and preserve every register but d0.
	.globl	_call_timer
_call_timer:
	move.l	a2,-(sp)
	move.l	8(sp),a0
	move.l	12(sp),a2
	jsr	(a0)
	move.l	(sp)+,a2
	rts
