; fmloop.s - Execintosh: the sample loops of the FM synthesizer (fmsyn.c), for the 68020 and up.
; void FmLoopXx(struct Loop *l, LONG *mix, LONG n): n samples of one voice are added to mix.
; struct Loop: p1 p2 f1 f2 i1 i2 w1 w2 e1 e2 fb (longs)
;
; a0, a1 = the operators' waveforms (words, 1024 of them), a2, a3 = the exponent table at their levels,
; a4 = mix, a5, a6 = phase steps, d0, d2 = phases (the top 10 bits are the place in the waveform)

		section	code,code
		xdef	_FmLoopFb
		xdef	_FmLoopNo
		xdef	_FmLoopAdd

; an operator: phase \1, modulation already in d3 (a word, any size) -> sample in d6
OP		macro				; \1 phase, \2 waveform, \3 levels, \4 step
		move.l	\1,d6
		add.l	\4,\1
		swap	d6
		lsr.w	#6,d6
		add.w	d3,d6
		and.w	d1,d6
		move.w	(\2,d6.w*2),d6
		move.w	(\3,d6.w*2),d6
		endm

GET		macro
		movem.l	d2-d7/a2-a6,-(sp)
		move.l	4+44(sp),a6
		move.l	8+44(sp),a4
		move.l	12+44(sp),d7
		subq.w	#1,d7
		movem.l	(a6),d0/d2/d4/d5
		movem.l	24(a6),a0-a3
		move.w	#1023,d1
		move.l	16(a6),a5
		endm
PUT		macro
		move.l	4+44(sp),a6
		movem.l	d0/d2,(a6)
		movem.l	(sp)+,d2-d7/a2-a6
		rts
		endm

; the modulator feeds itself back: its input is the sum of its last two samples, shifted by fb
_FmLoopFb:	GET
		move.l	40(a6),d3
		swap	d7			; high word of d7: the shift
		move.w	d3,d7
		swap	d7
		move.l	20(a6),a6
.l:		move.w	d4,d3
		add.w	d5,d3
		move.w	d4,d5
		swap	d7
		asr.w	d7,d3
		swap	d7
		OP	d0,a0,a2,a5
		move.w	d6,d4
		move.w	d6,d3
		OP	d2,a1,a3,a6
		ext.l	d6
		add.l	d6,(a4)+
		dbra	d7,.l
		ext.l	d4
		ext.l	d5
		move.l	4+44(sp),a6
		movem.l	d4/d5,8(a6)
		PUT

_FmLoopNo:	GET
		move.l	20(a6),a6
.l:		move.l	d0,d6
		add.l	a5,d0
		swap	d6
		lsr.w	#6,d6
		move.w	(a0,d6.w*2),d6
		move.w	(a2,d6.w*2),d3
		OP	d2,a1,a3,a6
		ext.l	d6
		add.l	d6,(a4)+
		dbra	d7,.l
		PUT

; both operators are heard
_FmLoopAdd:	GET
		move.l	40(a6),d3
		swap	d7
		move.w	d3,d7
		swap	d7
		move.l	20(a6),a6
.l:		move.w	d4,d3
		add.w	d5,d3
		move.w	d4,d5
		swap	d7
		asr.w	d7,d3
		swap	d7
		OP	d0,a0,a2,a5
		move.w	d6,d4
		ext.l	d6
		move.l	d6,d3
		move.l	d2,d6
		add.l	a6,d2
		swap	d6
		lsr.w	#6,d6
		move.w	(a1,d6.w*2),d6
		move.w	(a3,d6.w*2),d6
		ext.l	d6
		add.l	d3,d6
		add.l	d6,(a4)+
		dbra	d7,.l
		ext.l	d4
		ext.l	d5
		move.l	4+44(sp),a6
		movem.l	d4/d5,8(a6)
		PUT
