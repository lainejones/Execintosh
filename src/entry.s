; entry.s - Execintosh: trap entry for Mac code running natively.
;
; Mac code calls the Toolbox and OS through A-line words ($Axxx). exec sends the Line-A exception
; (and every other processor trap of our task) to ThisTask->tc_TrapCode = _TrapCode, in supervisor
; mode, with the trap number on top of the exception frame. _TrapCode leaves supervisor mode at
; once: it pushes the trap word's address onto the user stack and returns into _ALineEntry, which
; runs the C dispatcher in user mode (so the implementations may call AmigaOS).
;
; Stubs (what GetTrapAddress hands out) are "trap #15 / dc.w trapword": same path, with bit 0 of the
; pushed address set; the dispatcher then pops the stub caller's return address.
;
; Other exceptions (bus error, illegal instruction ...) from user mode: the frame is dropped and the
; task continues in user mode at _CrashEntry, which reports and exits. From supervisor mode they go
; on to the previous trap handler.
;
; Build: vasmm68k_mot -Fhunk -m68020 -o entry.o entry.s

		machine	68020
		fpu	1

		xdef	_TrapCode
		xdef	_ALineEntry
		xdef	_RunMac
		xdef	_MacExitAsm
		xdef	_CrashEntry
		xref	_TrapDispatch
		xref	_CrashC
		xref	_OldTrapCode
		xdef	_CrashTrap
		xdef	_CrashPC
		xdef	_CrashSR
		xdef	_CrashRegs
		xdef	_CrashUSP
		xref	_PrivEmu
		xref	_PrivUSP

		section	code,code

_TrapCode:
		cmp.l	#10,(sp)		; Line-A
		beq.s	.aline
		cmp.l	#47,(sp)		; TRAP #15: a stub
		beq.s	.stub
		bra	.crash
.aline:		addq.l	#4,sp
		btst	#5,(sp)			; came from supervisor mode?
		bne	.chain0
		move.l	a0,-(sp)
		move.l	usp,a0
		move.l	6(sp),-(a0)		; address of the trap word
		move.l	a0,usp
		move.l	#_ALineEntry,6(sp)
		move.l	(sp)+,a0
		rte
.stub:		addq.l	#4,sp
		btst	#5,(sp)
		bne	.chain47
		move.l	a0,-(sp)
		move.l	usp,a0
		move.l	6(sp),-(a0)		; points at the dc.w after the trap #15
		bset	#0,3(a0)		; mark: called through a stub
		move.l	a0,usp
		move.l	#_ALineEntry,6(sp)
		move.l	(sp)+,a0
		rte
.chain0:	move.l	#10,-(sp)
		bra.s	.chain
.chain47:	move.l	#47,-(sp)
.chain:		move.l	_OldTrapCode,-(sp)
		rts

; anything else: (sp) = trap number, 4(sp) = SR, 6(sp) = PC, 10(sp) = format/vector
; a privilege violation from user mode first goes to _PrivEmu (C, here in supervisor mode): Mac code
; runs in supervisor mode on a real Mac and sets SR to block interrupts (move sr,-(sp) / ori #$700,sr)
.crash:		cmp.l	#8,(sp)
		bne.s	.crash2
		btst	#5,4(sp)
		bne.s	.crash2
		movem.l	d0-d7/a0-a6,-(sp)
		move.l	usp,a0
		move.l	a0,_PrivUSP
		pea	60(sp)			; the trap number, then the frame
		pea	4(sp)			; the registers d0-d7/a0-a6
		jsr	_PrivEmu
		addq.l	#8,sp
		move.l	_PrivUSP,a0
		move.l	a0,usp
		tst.l	d0
		movem.l	(sp)+,d0-d7/a0-a6	; (keeps the flags)
		beq.s	.crash2
		addq.l	#4,sp
		rte
.crash2:	movem.l	d0-d7/a0-a7,_CrashRegs
		move.l	(sp),_CrashTrap
		move.w	4(sp),_CrashSR
		move.l	6(sp),_CrashPC
		btst	#5,4(sp)
		bne	.chain
		move.l	a0,-(sp)
		move.l	usp,a0
		move.l	a0,_CrashUSP
		move.l	(sp)+,a0
		movem.l	d0/a0,-(sp)
		moveq	#0,d0
		move.b	8+10(sp),d0		; format nibble
		lsr.b	#4,d0
		lea	FrameSize(pc),a0
		move.b	(a0,d0.w),d0
		beq	.unk
		lea	8+4(sp,d0.w),a0		; end of the frame
		move.l	a0,_FrameEnd
		movem.l	(sp)+,d0/a0
		move.l	_FrameEnd,sp
		clr.w	-(sp)			; format 0, vector 0
		move.l	#_CrashEntry,-(sp)
		clr.w	-(sp)			; user mode, IPL 0
		rte
.unk:		movem.l	(sp)+,d0/a0
		bra	.chain

; frame sizes in bytes by format (0 = unknown)
FrameSize:	dc.b	8,8,12,12,16,0,0,60,58,20,32,92,0,0,0,0
		even

; user mode, (sp) = address of the trap word (| 1 for a stub), 4(sp) = caller's stack
_ALineEntry:
		subq.l	#4,sp			; Regs.extra
		movem.l	d0-d7/a0-a6,-(sp)	; Regs.d[], Regs.a[]
		addq.w	#1,_InTrap		; Execintosh code from here: no asynchronous poll
		move.l	sp,-(sp)
		jsr	_TrapDispatch		; d0 = stack pointer after the final rts
		addq.l	#4,sp
		subq.w	#1,_InTrap
		; fast way out: the final stack d0 is at or above the caller's stack (68(sp)), so the
		; return address at d0-4 (and extra at d0) lie above the register block: restore the
		; registers where they are, then switch to d0-4 with move.l (sp),sp (no flags changed)
		lea	68(sp),a0
		cmp.l	a0,d0
		blo.s	.slow
		move.l	d0,a1
		move.l	64(sp),-4(a1)		; pc
		move.l	60(sp),d1		; extra
		beq.s	.fnoext
		move.l	d1,(a1)
.fnoext:	subq.l	#4,a1
		move.l	a1,60(sp)		; the extra slot now holds the final stack - 4
		movem.l	(sp)+,d0-d7/a0-a6
		tst.w	_SetCCR
		bne.s	.fccr
		tst.w	d0			; OS traps return with the CCR set from d0.w
		move.l	(sp),sp
		rts
.fccr:		clr.w	_SetCCR
		move.w	_CCRValue,ccr
		move.l	(sp),sp
		rts
.slow:		; move [regs 60][pc 4] up to end at d0-4 (never downwards past where it is)
		move.l	60(sp),d1		; extra
		move.l	d0,a1
		lea	-64(a1),a0		; destination
		move.l	64(sp),60(a0)		; pc
		lea	60(sp),a2		; copy regs top-down
		lea	60(a0),a3
		moveq	#14,d2
.cp:		move.l	-(a2),-(a3)
		dbra	d2,.cp
		tst.l	d1
		beq.s	.noext
		move.l	d1,(a1)
.noext:		move.l	a0,sp
		movem.l	(sp)+,d0-d7/a0-a6
		tst.w	_SetCCR			; a handler gave the condition codes itself (SANE compares)?
		bne.s	.ccr
		tst.w	d0			; OS traps return with the CCR set from d0.w
		rts
.ccr:		clr.w	_SetCCR
		move.w	_CCRValue,ccr
		rts

		section	bss,bss
		xdef	_SetCCR
		xdef	_CCRValue
_SetCCR:	ds.w	1
_CCRValue:	ds.w	1
		section	code,code

; for Supervisor(): the vector base register read into d0, and set from _NewVBR (68010 and up)
		xdef	_GetVBRSup
		xdef	_SetVBRSup
		xdef	_NewVBR
_GetVBRSup:	movec	vbr,d0
		rte
_SetVBRSup:	move.l	_NewVBR,d0
		movec	d0,vbr
		rte
_NewVBR:	ds.l	1

; LONG RunMac(entry, a5, sp): run Mac code until MacExitAsm()
_RunMac:	movem.l	d2-d7/a2-a6,-(sp)
		move.l	sp,_SavedSP
		move.l	4+44(sp),a0
		move.l	8+44(sp),a5
		move.l	12+44(sp),sp
		; a6: a valid, zeroed "caller's frame" in the 64 bytes main.c keeps above the first sp, as
		; the launch code leaves on a Mac. Microsoft Excel 4.0's p-code interpreter marks its
		; native caller's frame at 4(a6); with whatever our C code left in a6 ($823) that was
		; low memory at MTemp, the mouse overwrote it, and Excel's main routine returned into
		; low memory instead of its native code
		lea	24(sp),a6
		moveq	#0,d0
		moveq	#0,d1
		jsr	(a0)
		moveq	#0,d0
		bra.s	ExitCommon
_MacExitAsm:	; void MacExitAsm(LONG code) - may be called from anywhere in our task, user mode
		move.l	4(sp),d0
ExitCommon:	move.l	_SavedSP,sp
		movem.l	(sp)+,d2-d7/a2-a6
		rts

_CrashEntry:	lea	CrashStackTop,sp
		jsr	_CrashC			; does not return

; void SwapCtx(ULONG *savesp, ULONG newsp) - Thread Manager context switch (thread.c): keep the
; callee-saved registers on this stack, store the stack pointer, take the other one's and return
; on it. A new thread's stack starts with 11 register longs and the address of its starter.
		xdef	_SwapCtx
_SwapCtx:	move.l	4(sp),a0
		move.l	8(sp),a1
		movem.l	d2-d7/a2-a6,-(sp)
		move.l	sp,(a0)
		move.l	a1,sp
		movem.l	(sp)+,d2-d7/a2-a6
		rts

; void FpuOut(buf), FpuIn(buf): a thread's floating-point registers (108 bytes)
		xdef	_FpuOut
		xdef	_FpuIn
_FpuOut:	move.l	4(sp),a0
		fmovem.x fp0-fp7,(a0)
		fmovem.l fpcr/fpsr/fpiar,96(a0)
		rts
_FpuIn:		move.l	4(sp),a0
		fmovem.x (a0),fp0-fp7
		fmovem.l 96(a0),fpcr/fpsr/fpiar
		rts

		section	bss,bss
_SavedSP:	ds.l	1
_FrameEnd:	ds.l	1
_CrashTrap:	ds.l	1
_CrashPC:	ds.l	1
_CrashUSP:	ds.l	1
_CrashSR:	ds.w	1
		ds.w	1
_CrashRegs:	ds.l	16
_C68Depth:	ds.l	1		; Call68kStack: nesting depth and the stack pointers to return to
_C68Save:	ds.l	64
		ds.b	16384
CrashStackTop:	ds.l	4

		section	code,code
		xdef	_Call68k
		xdef	_Call68kStack
		xdef	_VBlankCode
		xdef	_TimePoll
		xdef	_VBFreq
		xref	_MacA5

; ULONG Call68k(addr, a0, a1, d0): call Mac code as a subroutine (A5 = Mac A5), result d0
		xref	_DepthOn
		xdef	_C68Depth
		xdef	_C68Save
		xref	_DepthStale
		xref	_DepthOut
_Call68k:	tst.l	_DepthOn		; what a trap drew so far goes to the program's low-colour screen
		beq.s	.nd
		jsr	_DepthOut
.nd:		movem.l	d2-d7/a2-a6,-(sp)
		move.l	4+44(sp),a2
		move.l	8+44(sp),a0
		move.l	12+44(sp),a1
		move.l	16+44(sp),d0
		move.l	_MacA5,a5
		jsr	(a2)
		movem.l	(sp)+,d2-d7/a2-a6
		move.l	_DepthOn,_DepthStale
		rts

; ULONG Call68kStack(addr, args, nbytes): push nbytes of arguments (Pascal order as laid out in
; memory: lowest address = last pushed) and call a Pascal routine, which pops them
_Call68kStack:	tst.l	_DepthOn
		beq.s	.nd
		jsr	_DepthOut
.nd:		movem.l	d2-d7/a2-a6,-(sp)
		move.l	4+44(sp),a2
		move.l	8+44(sp),a3
		move.l	12+44(sp),d2
		move.l	sp,d3
		sub.l	d2,sp
		move.l	sp,a1
		lsr.l	#1,d2
		bra.s	.c2
.c1:		move.w	(a3)+,(a1)+
.c2:		dbra	d2,.c1
		move.l	_C68Depth,d0		; the stack to come back to, kept in memory: the routine (or what it
		lsl.l	#2,d0			; calls) need not keep d3. MacDraw Pro's 'oapp' handler came back with
		lea	_C68Save,a0		; d3 = 0, and the rts after it jumped to address 0
		move.l	d3,(a0,d0.l)
		addq.l	#1,_C68Depth
		move.l	_MacA5,a5
		jsr	(a2)
		move.l	(sp),d0			; a Pascal function's result (if the caller left room for one)
		subq.l	#1,_C68Depth
		move.l	_C68Depth,d1
		lsl.l	#2,d1
		lea	_C68Save,a0
		move.l	(a0,d1.l),sp
		movem.l	(sp)+,d2-d7/a2-a6
		move.l	_DepthOn,_DepthStale
		rts

; void Call68kRegs(addr, regs): call 68k code with d0-d7/a0-a4/a6 from regs[0..12], regs[14]
; (a5 = MacA5) and store them back there when it returns (register-based OS routines and patches,
; e.g. a program's _ResourceStub patch)
		xdef	_Call68kRegs
_Call68kRegs:	movem.l	d2-d7/a2-a6,-(sp)
		move.l	8+44(sp),-(sp)		; regs
		move.l	4+48(sp),d0		; addr
		pea	.crback(pc)
		move.l	d0,-(sp)
		move.l	8(sp),a6
		movem.l	(a6),d0-d7/a0-a4
		move.l	56(a6),a6
		move.l	_MacA5,a5
		rts				; into addr; its rts comes back to .crback
.crback:	move.l	a6,-(sp)
		move.l	4(sp),a6
		movem.l	d0-d7/a0-a4,(a6)
		move.l	(sp)+,56(a6)
		addq.l	#4,sp
		movem.l	(sp)+,d2-d7/a2-a6
		rts

; ULONG CallRS(addr, regs, args, nbytes): call 68k code with d0-d7/a0-a4/a6 from regs[0..12], regs[14] and nbytes of arguments on the
; stack (as Call68kStack); the registers afterwards go to regs, the answer is what the stack then points at (ppcmac.c)
		xdef	_CallRS
_CallRS:	tst.l	_DepthOn
		beq.s	.nd
		jsr	_DepthOut
.nd:		movem.l	d2-d7/a2-a6,-(sp)
		move.l	12+44(sp),a3
		move.l	16+44(sp),d2
		move.l	sp,d3
		move.l	4+44(sp),_RSAddr
		move.l	8+44(sp),a6
		sub.l	d2,sp
		move.l	sp,a1
		lsr.l	#1,d2
		bra.s	.c2
.c1:		move.w	(a3)+,(a1)+
.c2:		dbra	d2,.c1
		move.l	_C68Depth,d0
		lsl.l	#2,d0
		lea	_C68Save,a0
		move.l	d3,(a0,d0.l)
		addq.l	#1,_C68Depth
		pea	.back(pc)
		move.l	_RSAddr,-(sp)
		movem.l	(a6),d0-d7/a0-a4
		move.l	56(a6),a6
		move.l	_MacA5,a5
		rts				; into addr
.back:		movem.l	d0-d7/a0-a6,_RSRegs	; (nothing of ours runs in between: InTrap)
		move.l	(sp),_RSAddr
		subq.l	#1,_C68Depth
		move.l	_C68Depth,d1
		lsl.l	#2,d1
		lea	_C68Save,a0
		move.l	(a0,d1.l),sp
		move.l	8+44(sp),a1
		lea	_RSRegs,a0
		moveq	#14,d0
.c3:		move.l	(a0)+,(a1)+
		dbra	d0,.c3
		move.l	_RSAddr,d0
		movem.l	(sp)+,d2-d7/a2-a6
		move.l	_DepthOn,_DepthStale
		rts
		section	bss,bss
_RSAddr:	ds.l	1
_RSRegs:	ds.l	15
		section	code,code

; VERTB interrupt server: ask the dispatcher to run due Time Manager tasks
; also counts the Mac Ticks ($16A) at 60 per second from the 50/60 Hz VBlank.
; If the poll is still pending from the frame before (the Mac code made no trap call since, e.g. a
; busy-wait on a counter its Time Manager task advances), signal the task: its exec exception
; (_ExceptEntry) then polls between two Mac instructions, as a Mac interrupt would.
_VBlankCode:	tst.b	_TimePoll
		beq.s	.fresh
		addq.w	#1,_Missed
		cmp.w	#2,_Missed
		blt.s	.set
		move.l	_ExceptMask,d0
		beq.s	.set
		move.l	_MainTask,a1
		move.l	4.w,a6
		; only while the Mac code's a7 is in the running stack (_PollLo.._PollHi): the exception runs on
		; that a7, and code that borrows a7 as a data pointer (a movie decoder loop) must not have
		; registers pushed into its data - a real Mac's interrupts never touch a7
		cmp.l	276(a6),a1		; ThisTask: are we the task the VBlank interrupted?
		bne.s	.saved
		move.l	usp,a0
		bra.s	.chk
.saved:		move.l	54(a1),a0		; tc_SPReg
.chk:		cmp.l	_PollLo,a0
		blo.s	.skip
		cmp.l	_PollHi,a0
		bhs.s	.skip
		jsr	-324(a6)		; Signal
		bra.s	.set
.skip:		cmp.l	276(a6),a1		; running with a7 elsewhere, or our task asleep?
		bne.s	.skipw
		cmp.l	58(a1),a0		; tc_SPLower..tc_SPUpper: Execintosh's own process stack is a stack too
		blo.s	.odd
		cmp.l	62(a1),a0
		bhi.s	.odd
		addq.l	#1,_PollAmiga
		jsr	-324(a6)		; Signal
		bra.s	.set
.odd:		addq.l	#1,_PollSkips
		move.l	a0,_PollSkipSP
		bra.s	.set
.skipw:		addq.l	#1,_PollSkipsW
		bra.s	.set
.fresh:		clr.w	_Missed
.set:		st	_TimePoll
		move.w	_TickAcc,d0
		add.w	#60,d0
.tl:		cmp.w	_VBFreq,d0
		blt.s	.td
		sub.w	_VBFreq,d0
		addq.l	#1,$16A.w
		bra.s	.tl
.td:		move.w	d0,_TickAcc
		moveq	#0,d0
		rts

; exec task exception (d0 = signals, a1 = tc_ExceptData), user mode, our task's stack: poll unless
; Execintosh code is running (inside a trap) or the Mac code is not running at all
		xdef	_ExceptEntry
		xdef	_InTrap
		xdef	_MacOn
		xdef	_ExceptMask
		xdef	_PollSkips
		xdef	_PollSkipSP
		xdef	_PollSkipsW
		xdef	_PollAmiga
		xdef	_MainTask
		xref	_ExceptPoll
		xref	_PollLo
		xref	_PollHi
; the speech driver (speech.c) has filled the Mac's sound buffer: called from its code, every register kept
		xdef	_SpeechHook
		xref	_SpeechFrame
_SpeechHook:	movem.l	d0-d7/a0-a6,-(sp)
		jsr	_SpeechFrame
		movem.l	(sp)+,d0-d7/a0-a6
		rts

_ExceptEntry:	movem.l	d0-d7/a0-a6,-(sp)
		tst.w	_InTrap
		bne.s	.ex
		tst.b	_MacOn
		beq.s	.ex
		jsr	_ExceptPoll
.ex:		movem.l	(sp)+,d0-d7/a0-a6	; d0 = the signals, enabled again
		rts

		section	bss,bss
_TimePoll:	ds.b	2
_TickAcc:	ds.w	1
_VBFreq:	ds.w	1
_Missed:	ds.w	1
_InTrap:	ds.w	1
_MacOn:		ds.w	1
_ExceptMask:	ds.l	1
_PollSkips:	ds.l	1
_PollSkipSP:	ds.l	1
_PollSkipsW:	ds.l	1
_PollAmiga:	ds.l	1
_MainTask:	ds.l	1
