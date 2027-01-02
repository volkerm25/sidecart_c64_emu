; User firmware module: C64 picture viewer
; (C) 2026, based on the md-microfirmware-template user firmware stub
; License: GPL v3
;
; main.s hands control to this module once the RP signals CMD_START via the
; cartridge sentinel (USERFW = $FA0800, reached through `rom_function: jmp
; USERFW`). It runs from the cartridge in supervisor mode after GEMDOS init,
; and is linked at offset $0800 rather than at $FA0800, so everything in it
; must be PC-relative (`lea label(pc), a0`).
;
; The RP emulates the C64 and keeps its display area in the cartridge window
; as an ST low-resolution screen, with a frame number, the palette and, per
; line, the number of the frame that last changed it (rp/src/c64/c64video.h).
; The ST never writes back: it draws into one of two screens while the other
; is shown, copying only the lines whose stamp is newer than the frame that
; screen holds ((int16)(stamp - held) > 0), then shows it from the next VBL
; on and sets the palette. A line the RP changes while it is being copied
; carries a stamp newer than the frame number read before the pass, so it is
; copied again on that screen's next pass.
;
; A full screen of changes takes about 23 ms to copy (25 frames/s on the
; ST); a few changed lines leave it at 50.
;
; The picture has 240 lines, C64 raster lines 40-279: the display area
; (51-250) with 11 lines of border above it and 29 below, where games that
; open the border draw sprites. At 50 Hz the viewer opens the ST's bottom
; border for the 40 below the Shifter's 200: MFP Timer B, whose input
; counts the lines the Shifter displays, interrupts at the end of line 198;
; the handler waits for the end of line 199 and switches to 60 Hz for a
; moment, so the Shifter misses the 50 Hz end of the picture and goes on.
; Its screens carry ST_PAD_LINES blank lines more for what the Shifter shows
; before the vertical blank. At 60 Hz the border stays and the viewer copies
; lines VIDEO_FIRST_60 to VIDEO_FIRST_60+199, the display area.
;
; At 50 Hz the viewer tells the RP when it starts on a picture, with one
; read in ROM3 after the VBL, outside any command. The RP times the C64's
; frames by it, so that it does not write a line while the viewer is near
; it. Running freely, the two rates drift apart, and the place where the
; picture changes from one frame to the next wandered over the screen.
;
; Keyboard and joystick: the viewer takes over the ACIA interrupt ($118)
; with a handler that keeps one bit per scancode. For its first second the
; handler passes the interrupt on to TOS: the key that started the viewer
; ('f', Return) is often still down, and TOS repeats a key, with a click,
; until it sees it released. The ACIA gives each byte only once, so the
; handler cannot read the release and hand it on too. Key click and key
; repeat are off (conterm) while the viewer runs, for a key held longer. The IKBD stays in TOS's
; mode: mouse packets for the mouse port, which the handler skips, and
; joystick events for the joystick port. The handler is copied into the RAM
; block, so that its state, behind it, is reachable PC-relative. Whenever the
; state changed, the main loop sends all of it, 16 bytes, as C64INPUT_CMD;
; the RP maps it onto the C64 (rp/src/c64/c64input.h has the layout).
;
; F10 opens the RP's disk menu over the picture. Its Q returns the ST to the
; desktop: the RP counts Q presses in the cartridge window, and the viewer
; leaves when the count differs from the one it saw at its start.
;
; SELECT restarts the RP, which takes the cartridge away for a moment and
; then holds the setup menu. So the viewer copies itself into its RAM block
; at the start and runs there, and notes the boot number the RP puts into
; the window at each boot. When it changes, the viewer undoes what it did to
; TOS, waits until the cartridge is back, and resets the ST, which boots
; into the setup menu.
;
; Sound: the RP turns the SID into four sets of YM2149 registers per C64
; frame, one per quarter, and keeps them in the cartridge window
; (rp/src/c64/c64sid.h). A routine in the VBL queue copies the four sets,
; writes the first into the YM2149 and starts MFP Timer A, whose interrupt
; writes the other three about 5 ms apart and then stops the timer. Timer A
; comes before Timer B in the MFP's order, so its handler ends its
; interrupt at once and writes each register with interrupts off only for
; that register: Timer B, which opens the bottom border, must not wait.

	include inc/sidecart_layout.s
	include inc/sidecart_macros.s
	include inc/tos.s

; Bottom border (see the top).
OVS_HOLD_NOPS		equ 22		; 60 Hz this long (4 cycles each)
OVS_WAIT_LOOPS		equ 320		; about 12 lines, then give up
ST_PAD_LINES		equ 8		; blank lines below the 240
VIDEO_FIRST_60		equ 11		; the first line shown at 60 Hz
SHIFTER_LINES		equ 200		; lines the Shifter displays by itself

; CHANDLER_ST_FRAME_MARK in rp/src/include/chandler.h, as an address: the
; senders' base is $8000 into ROM3 and their offsets are signed.
ST_FRAME_MARK		equ $5aa4
ST_FRAME_MARK_ADDR	equ ROMCMD_START_ADDR+$8000+ST_FRAME_MARK

; Cartridge window layout, must match rp/src/c64/c64video.h.
VIDEO_LINES		equ 240
VIDEO_LINE_BYTES	equ 160
VIDEO_SCREEN_SIZE	equ VIDEO_LINES*VIDEO_LINE_BYTES
VIDEO_SCREEN_ADDR	equ APP_FREE_ADDR
VIDEO_FRAME_ADDR	equ VIDEO_SCREEN_ADDR+VIDEO_SCREEN_SIZE
VIDEO_PALETTE_ADDR	equ VIDEO_FRAME_ADDR+2
VIDEO_STAMPS_ADDR	equ VIDEO_PALETTE_ADDR+32
; Four sets of YM2149 registers 0..11, one byte each; must match
; rp/src/c64/c64sid.h.
YM_SET_BYTES		equ 12
YM_SETS			equ 4
SOUND_YM_ADDR		equ VIDEO_STAMPS_ADDR+VIDEO_LINES*2
; Word: the disk menu's Q presses; must match rp/src/c64/c64menu.h.
MENU_QUIT_ADDR		equ SOUND_YM_ADDR+YM_SET_BYTES*YM_SETS
; Word: the RP's boot number, never 0; must match rp/src/c64/c64menu.h.
BOOT_ID_ADDR		equ MENU_QUIT_ADDR+2
CA_MAGIC_VALUE		equ $abcdef42		; the cartridge header's first long
BACK_VBLS		equ 10			; cartridge seen back this long: reset

; RAM block (Malloc): the viewer's state first (indexed accesses reach only
; 127 bytes), then the copy of the ACIA handler with its variables, then the
; two screens, 256-byte aligned inside their span, then the copy of this
; module that runs. TOS's screen has no room for the bottom border.
ST_PALETTE_SAVE		equ 0				; 16 words, the desktop's palette
ST_SCREENS		equ ST_PALETTE_SAVE+32		; 2 longs: screen 0, screen 1
ST_HELD			equ ST_SCREENS+8		; 2 words: frame number each screen holds
ST_FULL			equ ST_HELD+4			; 2 words: not 0 = copy every line
ST_BACK			equ ST_FULL+4			; word: 0 or 2, the screen being drawn
ST_PENDING		equ ST_BACK+2			; word: frame number read before the pass
ST_OLD_ACIA		equ ST_PENDING+2		; long: TOS's ACIA vector
ST_VBL_SLOT		equ ST_OLD_ACIA+4		; long: our VBL queue slot, or 0
ST_QUIT			equ ST_VBL_SLOT+4		; word: MENU_QUIT_ADDR at the start
ST_START		equ ST_QUIT+2			; long: FRCLOCK at the start
ST_CONTERM		equ ST_START+4			; byte: TOS's conterm
ST_BOOT_ID		equ ST_CONTERM+2		; word: BOOT_ID_ADDR at the start
ST_OLD_TIMER_A		equ ST_BOOT_ID+2		; long: TOS's Timer A vector
ST_TOS_SCREEN		equ ST_OLD_TIMER_A+4		; long: TOS's screen
ST_OLD_TIMERB		equ ST_TOS_SCREEN+4		; long: TOS's Timer B vector
ST_OLD_IERA		equ ST_OLD_TIMERB+4		; byte: MFP IERA at the start
ST_OLD_IMRA		equ ST_OLD_IERA+1		; byte: MFP IMRA at the start
ST_OVS			equ ST_OLD_IMRA+1		; word: not 0 = Timer B is ours
ST_SOURCE		equ ST_OVS+2			; word: first line's offset in the window
ST_LINES		equ ST_SOURCE+2			; word: lines to copy, minus 1
ST_IRQ			equ ST_LINES+2			; the handler's copy
ST_IRQ_VARS		equ ST_IRQ+(irq_vars-irq_start)
ST_SCREEN_SPAN		equ ST_IRQ+(irq_end-irq_start)
ST_SCREEN_BYTES		equ VIDEO_SCREEN_SIZE+ST_PAD_LINES*VIDEO_LINE_BYTES
ST_CODE			equ ST_SCREEN_SPAN+2*ST_SCREEN_BYTES+512
RAM_BUFFER_SIZE		equ ST_CODE+(userfw_end-userfw)

; The handler's variables (offsets from irq_vars).
V_KEYS			equ 0				; 16 bytes, one bit per scancode
V_CHANGED		equ 16				; byte: not 0 = state to send
V_SKIP			equ 17				; byte: packet bytes still to come
V_TARGET		equ 18				; byte: key byte for the joystick byte
V_PASS			equ 19				; byte: not 0 = TOS handles the interrupt
V_OLD			equ 20				; long: TOS's ACIA vector
V_MOUSE			equ 24				; bytes: X and Y counts, buttons, 0
V_MOVED			equ 28				; byte: not 0 = V_MOUSE to send
V_SIZE			equ 30

PASS_VBLS		equ 50				; TOS keeps the keyboard this long

C64INPUT_CMD		equ $6401			; must match rp/src/c64/c64input.h
C64INPUT_MOUSE_CMD	equ $6402			; must match rp/src/c64/c64input.h
ACIA_VECTOR		equ $118
IKBD_CTRL		equ $fffffc00
IKBD_DATA		equ $fffffc02
MIDI_CTRL		equ $fffffc04
MIDI_DATA		equ $fffffc06
MFP_ISRB		equ $fffffa11
MFP_IERA		equ $fffffa07
MFP_IPRA		equ $fffffa0b
MFP_ISRA		equ $fffffa0f
MFP_IMRA		equ $fffffa13
MFP_TACR		equ $fffffa19
MFP_TADR		equ $fffffa1f
TIMER_A_VECTOR		equ $134
TIMER_A_BIT		equ 5			; in IERA, IPRA, ISRA, IMRA
; Timer A: 2.4576 MHz / 200 / 61 = 201.4 Hz, a tick every 4.97 ms.
TIMER_A_CTRL		equ 7			; delay mode, prescaler 200
TIMER_A_DATA		equ 61
CONTERM			equ $484			; bit 0 key click, bit 1 key repeat
NVBLS			equ $454			; number of VBL queue slots
VBLQUEUE		equ $456			; pointer to the VBL queue
YM_SELECT		equ $ffff8800

XB_Physbase		equ 2
XB_Getrez		equ 4
XB_Setpalette		equ 6
CON			equ 2
FRCLOCK			equ $466		; VBL counter
VIDEO_BASE_HI		equ $ffff8201
VIDEO_BASE_MID		equ $ffff8203
PALETTE_REGS		equ $ffff8240
SYNC_MODE		equ $ffff820a		; bit 1: 50 Hz
VIDEO_COUNT_LOW		equ $ffff8209		; video counter, low byte
TIMERB_VECTOR		equ $120
TIMERC_VECTOR		equ $114
MFP_TBCR		equ $fffffa1b
MFP_TBDR		equ $fffffa21

	section text

userfw:
	; Low resolution only: the picture is a 320x200x16 screen.
	move.w	#XB_Getrez, -(sp)
	trap	#14
	addq.l	#2, sp
	tst.w	d0
	beq.s	.rez_ok
	print	msg_wrong_rez(pc)
	bsr	wait_key
	rts
.rez_ok:
	move.w	#XB_Physbase, -(sp)
	trap	#14
	addq.l	#2, sp
	move.l	d0, d6			; TOS's screen

	move.l	#RAM_BUFFER_SIZE, -(sp)
	move.w	#Malloc, -(sp)
	trap	#1
	addq.l	#6, sp
	tst.l	d0
	bne.s	.mem_ok
	print	msg_no_mem(pc)
	bsr	wait_key
	rts
.mem_ok:
	move.l	d0, a4			; a4 = RAM block (kept, except in the copy loop)

	; Run from RAM from here on (see the top).
	lea	userfw(pc), a0
	move.l	a4, a1
	add.l	#ST_CODE, a1
	move.w	#(userfw_end-userfw)/2-1, d0
.copy_code:
	move.w	(a0)+, (a1)+
	dbra	d0, .copy_code
	move.l	a4, a0
	add.l	#ST_CODE+(.in_ram-userfw), a0
	jmp	(a0)
.in_ram:
	move.w	BOOT_ID_ADDR, ST_BOOT_ID(a4)
	move.l	d6, ST_TOS_SCREEN(a4)
	move.l	a4, d0
	add.l	#ST_SCREEN_SPAN+255, d0
	clr.b	d0
	move.l	d0, ST_SCREENS(a4)
	add.l	#ST_SCREEN_BYTES+255, d0
	clr.b	d0
	move.l	d0, ST_SCREENS+4(a4)
	; The blank lines below the picture, in both screens.
	moveq	#4, d1
.pad:
	move.l	ST_SCREENS(a4,d1.w), a0
	add.l	#VIDEO_SCREEN_SIZE, a0
	move.w	#ST_PAD_LINES*VIDEO_LINE_BYTES/4-1, d0
.pad_long:
	clr.l	(a0)+
	dbra	d0, .pad_long
	subq.w	#4, d1
	bpl.s	.pad
	; All lines at 50 Hz, the display area at 60 Hz (see the top).
	clr.w	ST_OVS(a4)		; Timer B is TOS's until ovs_start
	clr.w	ST_SOURCE(a4)
	move.w	#VIDEO_LINES-1, ST_LINES(a4)
	btst	#1, SYNC_MODE.w
	bne.s	.lines_set
	move.w	#VIDEO_FIRST_60*VIDEO_LINE_BYTES, ST_SOURCE(a4)
	move.w	#SHIFTER_LINES-1, ST_LINES(a4)
.lines_set:
	move.w	#1, ST_FULL(a4)
	move.w	#1, ST_FULL+2(a4)
	move.w	#2, ST_BACK(a4)		; draw into screen 1 first
	move.w	MENU_QUIT_ADDR, ST_QUIT(a4)

	; Save the desktop's palette (Setcolor with -1 reads an entry).
	lea	ST_PALETTE_SAVE(a4), a3
	moveq	#0, d7
.save_pal:
	move.w	#-1, -(sp)
	move.w	d7, -(sp)
	move.w	#Setcolor, -(sp)
	trap	#14
	addq.l	#6, sp
	move.w	d0, (a3)+
	addq.w	#1, d7
	cmp.w	#16, d7
	bne.s	.save_pal

	; The ACIA handler: copy it with its (zeroed) variables, then take the
	; vector. TOS keeps the keyboard for PASS_VBLS (see the top), without
	; key click and repeat.
	lea	irq_start(pc), a0
	lea	ST_IRQ(a4), a1
	move.w	#(irq_end-irq_start)/2-1, d0
.copy_irq:
	move.w	(a0)+, (a1)+
	dbra	d0, .copy_irq
	move.w	sr, -(sp)
	move.w	#$2700, sr
	move.b	CONTERM.w, ST_CONTERM(a4)
	and.b	#$fc, CONTERM.w
	move.l	ACIA_VECTOR.w, d0
	move.l	d0, ST_OLD_ACIA(a4)
	lea	ST_IRQ_VARS(a4), a0
	move.l	d0, V_OLD(a0)
	st	V_PASS(a0)
	move.l	FRCLOCK.w, ST_START(a4)
	lea	ST_IRQ(a4), a0
	move.l	a0, ACIA_VECTOR.w
	move.w	(sp)+, sr

	; Timer A plays the sets after the first; the VBL routine starts it.
	move.w	sr, -(sp)
	move.w	#$2700, sr
	clr.b	MFP_TACR.w
	move.l	TIMER_A_VECTOR.w, ST_OLD_TIMER_A(a4)
	lea	ym_timer(pc), a0
	move.l	a0, TIMER_A_VECTOR.w
	bclr	#TIMER_A_BIT, MFP_IPRA.w
	bset	#TIMER_A_BIT, MFP_IERA.w
	bset	#TIMER_A_BIT, MFP_IMRA.w
	move.w	(sp)+, sr

	; The YM2149 player goes into the first free VBL queue slot.
	clr.l	ST_VBL_SLOT(a4)
	move.w	NVBLS.w, d0
	subq.w	#1, d0
	bmi.s	.no_vbl
	move.l	VBLQUEUE.w, a0
.find_vbl:
	tst.l	(a0)
	beq.s	.got_vbl
	addq.l	#4, a0
	dbra	d0, .find_vbl
	bra.s	.no_vbl
.got_vbl:
	move.l	a0, ST_VBL_SLOT(a4)
	lea	ym_vbl(pc), a1
	move.l	a1, (a0)
	bsr	ovs_start		; the bottom border needs the VBL routine
.no_vbl:

.frame:
	move.w	ST_BACK(a4), d0
	move.w	VIDEO_FRAME_ADDR, ST_PENDING(a4)
	move.w	ST_HELD(a4,d0.w), d5
	move.w	ST_FULL(a4,d0.w), d4
	clr.w	ST_FULL(a4,d0.w)
	add.w	d0, d0
	move.l	ST_SCREENS(a4,d0.w), a1
	lea	VIDEO_SCREEN_ADDR, a0
	lea	VIDEO_STAMPS_ADDR, a2
	moveq	#0, d3
	move.w	ST_SOURCE(a4), d3
	add.w	d3, a0
	divu	#VIDEO_LINE_BYTES/2, d3	; the line's stamp
	add.w	d3, a2
	move.w	ST_LINES(a4), d3
	move.l	a4, -(sp)		; copy_line uses a4
	tst.w	d4
	bne.s	.full
.line:
	move.w	(a2)+, d2
	sub.w	d5, d2
	ble.s	.skip
	bsr	copy_line
	dbra	d3, .line
	bra.s	.copied
.skip:
	lea	VIDEO_LINE_BYTES(a0), a0
	lea	VIDEO_LINE_BYTES(a1), a1
	dbra	d3, .line
	bra.s	.copied
.full:
	bsr	copy_line
	dbra	d3, .full
.copied:
	move.l	(sp)+, a4
	move.w	ST_BACK(a4), d0
	move.w	ST_PENDING(a4), ST_HELD(a4,d0.w)

	; Show the screen just drawn from the next VBL on, then set the palette.
	add.w	d0, d0
	move.l	ST_SCREENS(a4,d0.w), d0
	bsr	set_screen
	bsr	wait_vbl
	tst.w	ST_SOURCE(a4)		; 0 = 50 Hz (see .lines_set)
	bne.s	.no_mark
	tst.b	ST_FRAME_MARK_ADDR	; the RP times the C64's frames by this
.no_mark:
	lea	VIDEO_PALETTE_ADDR, a0
	movem.l	(a0), d0-d7
	movem.l	d0-d7, PALETTE_REGS.w
	eori.w	#2, ST_BACK(a4)

	; The RP restarted (SELECT): back to the setup menu.
	move.w	BOOT_ID_ADDR, d0
	cmp.w	ST_BOOT_ID(a4), d0
	bne	rp_restarted

	; Leave when the disk menu's Q count changed. Otherwise send the key
	; and joystick state if it changed; the flag is cleared before the state
	; is read, so a change in between is sent on the next pass. A failed
	; send is retried there too.
	move.w	MENU_QUIT_ADDR, d0
	cmp.w	ST_QUIT(a4), d0
	bne	.leave
	lea	ST_IRQ_VARS(a4), a3
	tst.b	V_PASS(a3)
	beq.s	.own_keys
	move.l	FRCLOCK.w, d0
	sub.l	ST_START(a4), d0
	cmp.l	#PASS_VBLS, d0
	blo	.frame
	sf	V_PASS(a3)		; the keyboard is ours from here on
.own_keys:
	tst.b	V_CHANGED(a3)
	beq.s	.mouse
	clr.b	V_CHANGED(a3)
	movem.l	V_KEYS(a3), d3-d6
	send_sync C64INPUT_CMD,16
	lea	ST_IRQ_VARS(a4), a3
	tst.w	d0
	beq.s	.mouse
	st	V_CHANGED(a3)
.mouse:
	; The mouse likewise: counters, so a repeated command does no harm.
	tst.b	V_MOVED(a3)
	beq	.frame
	clr.b	V_MOVED(a3)
	move.l	V_MOUSE(a3), d3
	send_sync C64INPUT_MOUSE_CMD,4
	tst.w	d0
	beq	.frame
	lea	ST_IRQ_VARS(a4), a3
	st	V_MOVED(a3)
	bra	.frame

.leave:
	; Back to the desktop: no more sound, TOS's ACIA handler, screen and
	; palette, free the block.
	move.l	ST_VBL_SLOT(a4), d0
	beq.s	.no_vbl_slot
	move.l	d0, a0
	clr.l	(a0)
.no_vbl_slot:
	bsr	ovs_stop
	move.w	sr, -(sp)
	move.w	#$2700, sr
	bsr	timer_a_off
	move.l	ST_OLD_ACIA(a4), ACIA_VECTOR.w
	move.b	ST_CONTERM(a4), CONTERM.w
	move.w	(sp)+, sr
	bsr	ym_silence
	move.l	ST_TOS_SCREEN(a4), d0
	bsr	set_screen
	pea	ST_PALETTE_SAVE(a4)
	move.w	#XB_Setpalette, -(sp)
	trap	#14
	addq.l	#6, sp
	bsr	wait_vbl
	print	msg_cls(pc)
	; The block holds this code: free it last. TOS does not touch freed
	; memory before the next allocation.
	move.l	a4, -(sp)
	move.w	#Mfree, -(sp)
	trap	#1
	addq.l	#6, sp
	rts

; The RP has restarted: the C64 is gone and the cartridge will hold the
; setup menu. Take our routines out of TOS, wait until the cartridge has
; been back for BACK_VBLS, then reset the ST through the reset vector; it
; boots into the menu. The block is not freed, the reset takes everything.
rp_restarted:
	move.l	ST_VBL_SLOT(a4), d0
	beq.s	.no_vbl
	move.l	d0, a0
	clr.l	(a0)
.no_vbl:
	bsr	ovs_stop
	move.w	sr, -(sp)
	move.w	#$2700, sr
	bsr	timer_a_off
	move.l	ST_OLD_ACIA(a4), ACIA_VECTOR.w
	move.b	ST_CONTERM(a4), CONTERM.w
	move.w	(sp)+, sr
	bsr	ym_silence
	moveq	#0, d7			; VBLs the cartridge has been back
.wait_back:
	bsr	wait_vbl
	cmp.l	#CA_MAGIC_VALUE, ROM4_ADDR
	bne.s	.not_back
	move.w	BOOT_ID_ADDR, d0
	beq.s	.not_back
	cmp.w	ST_BOOT_ID(a4), d0
	beq.s	.not_back
	addq.w	#1, d7
	cmp.w	#BACK_VBLS, d7
	blo.s	.wait_back
	move.w	#$2700, sr
	move.l	$4.w, a0
	jmp	(a0)
.not_back:
	moveq	#0, d7
	bra.s	.wait_back

; VBL queue routine: copy the four sets of YM2149 registers from the
; cartridge window (so all four come from one C64 frame), write the first
; and start Timer A for the other three. TOS saves all registers around the
; queue. Timer A is stopped and its pending interrupt dropped first, so its
; interrupt cannot run while the sets are copied.
ym_vbl:
	bsr	ovs_vbl
	clr.b	MFP_TACR.w
	bclr	#TIMER_A_BIT, MFP_IPRA.w
	lea	SOUND_YM_ADDR, a0
	lea	ym_sets(pc), a1
	moveq	#YM_SET_BYTES*YM_SETS/4-1, d0
.copy:
	move.l	(a0)+, (a1)+
	dbra	d0, .copy
	lea	ym_sets(pc), a0
	bsr.s	ym_write
	addq.l	#1, a0			; register 11 is not written
	lea	ym_next(pc), a1
	move.l	a0, (a1)+
	move.w	#YM_SETS-1, (a1)	; ym_ticks
	move.b	#TIMER_A_DATA, MFP_TADR.w	; stopped: loads the counter too
	move.b	#TIMER_A_CTRL, MFP_TACR.w
	rts

; Timer A interrupt: the next set into the YM2149; after the last one, stop
; the timer. TOS runs the MFP in software end-of-interrupt mode, in which
; Timer A's in-service bit holds Timer B back: it is cleared first, and the
; IPL lowered to 5, so Timer B can interrupt the rest (see the top). The
; next Timer A interrupt is 5 ms away.
ym_timer:
	bclr	#TIMER_A_BIT, MFP_ISRA.w
	move.w	#$2500, sr
	movem.l	d0-d3/a0-a2, -(sp)
	lea	ym_next(pc), a2
	move.l	(a2), a0
	bsr.s	ym_write
	addq.l	#1, a0
	move.l	a0, (a2)+
	subq.w	#1, (a2)		; ym_ticks
	bne.s	.more
	clr.b	MFP_TACR.w
.more:
	movem.l	(sp)+, d0-d3/a0-a2
	rte

; YM2149 registers 0-10 from a0 into the chip; a0 ends on register 11.
; Register 7 keeps the chip's I/O port direction bits (6, 7); registers 14
; and 15 (floppy, printer) are not touched. Interrupts are off while it
; selects and writes a register, since TOS's interrupt code selects
; registers too (port A: floppy), and on between registers (Timer B, see
; the top). Destroys d0-d3, a1.
ym_write:
	lea	YM_SELECT.w, a1
	moveq	#0, d0
.reg:
	move.w	sr, d2
	or.w	#$0700, sr
	move.b	d0, (a1)
	move.b	(a0)+, d1
	cmp.b	#7, d0
	bne.s	.write
	and.b	#$3f, d1
	move.b	(a1), d3		; the register's current value
	and.b	#$c0, d3
	or.b	d3, d1
.write:
	move.b	d1, 2(a1)
	move.w	d2, sr
	addq.b	#1, d0
	cmp.b	#11, d0
	bne.s	.reg
	rts

; Interrupts off: stop Timer A and give its vector back to TOS.
timer_a_off:
	clr.b	MFP_TACR.w
	bclr	#TIMER_A_BIT, MFP_IERA.w
	bclr	#TIMER_A_BIT, MFP_IMRA.w
	bclr	#TIMER_A_BIT, MFP_IPRA.w
	bclr	#TIMER_A_BIT, MFP_ISRA.w
	move.l	ST_OLD_TIMER_A(a4), TIMER_A_VECTOR.w
	rts

; The sets the VBL routine copied, and where Timer A goes on.
	even
ym_sets:
	ds.b	YM_SET_BYTES*YM_SETS
ym_next:
	dc.l	0			; the next set to write
ym_ticks:
	dc.w	0			; sets still to write

; Silence the YM2149: tone and noise off, volumes 0. Destroys d0-d2, a1.
ym_silence:
	lea	YM_SELECT.w, a1
	move.w	sr, d2
	or.w	#$0700, sr
	move.b	#7, (a1)
	move.b	(a1), d1
	or.b	#$3f, d1
	move.b	d1, 2(a1)
	moveq	#8, d0
.vol:
	move.b	d0, (a1)
	move.b	#0, 2(a1)
	addq.b	#1, d0
	cmp.b	#11, d0
	bne.s	.vol
	move.w	d2, sr
	rts

; Copy one 160-byte line from a0 to a1 and advance both. Destroys d0-d2,
; d4, d6-d7, a3-a6.
copy_line:
	movem.l	(a0)+, d0-d2/d4/d6-d7/a3-a6
	movem.l	d0-d2/d4/d6-d7/a3-a6, (a1)
	movem.l	(a0)+, d0-d2/d4/d6-d7/a3-a6
	movem.l	d0-d2/d4/d6-d7/a3-a6, 40(a1)
	movem.l	(a0)+, d0-d2/d4/d6-d7/a3-a6
	movem.l	d0-d2/d4/d6-d7/a3-a6, 80(a1)
	movem.l	(a0)+, d0-d2/d4/d6-d7/a3-a6
	movem.l	d0-d2/d4/d6-d7/a3-a6, 120(a1)
	lea	VIDEO_LINE_BYTES(a1), a1
	rts

; Point the video base at the screen at d0 (256-byte aligned); the Shifter
; takes it at the next VBL.
set_screen:
	lsr.l	#8, d0
	move.b	d0, VIDEO_BASE_MID.w
	lsr.w	#8, d0
	move.b	d0, VIDEO_BASE_HI.w
	rts

; Wait for the next VBL.
wait_vbl:
	move.l	FRCLOCK.w, d0
.wait:
	cmp.l	FRCLOCK.w, d0
	beq.s	.wait
	rts

; ACIA interrupt handler (keyboard, MIDI). Runs as a copy in the RAM block;
; irq_vars travels with it. Keys set or clear their bit in V_KEYS; joystick
; packets ($FE joystick 0, $FF joystick 1) go to key bytes 14 and 15 (layout
; in rp/src/c64/c64input.h); the mouse buttons in a mouse packet's header,
; where the joystick port's fire button arrives, go to scancode bit 0 and to
; V_MOUSE, which counts the mouse's steps; other packet bytes are skipped. MIDI bytes are
; dropped. TOS runs the MFP in software end-of-interrupt mode, so the
; ACIA's in-service bit keeps the handler from being entered again; at
; IPL 5 Timer B, which opens the bottom border, can still interrupt it.
; While V_PASS is set, TOS's handler takes the interrupt instead.
irq_start:
	move.l	a0, -(sp)
	lea	irq_vars(pc), a0
	tst.b	V_PASS(a0)
	beq.s	.own
	move.l	V_OLD(a0), -(sp)	; stack: TOS's handler, a0
	move.l	4(sp), a0
	move.l	(sp)+, (sp)		; the handler's address over a0's slot
	rts				; on to TOS's handler, which returns with rte
.own:
	move.l	(sp)+, a0
	move.w	#$2500, sr		; Timer B may interrupt this
	movem.l	d0-d2/a0, -(sp)
	lea	irq_vars(pc), a0
.next:
	btst	#0, IKBD_CTRL.w
	beq	.midi
	moveq	#0, d0
	move.b	IKBD_DATA.w, d0
	tst.b	V_SKIP(a0)
	beq.s	.fresh
	subq.b	#1, V_SKIP(a0)
	move.b	V_TARGET(a0), d1
	beq.s	.next			; a byte of a skipped packet
	clr.b	V_TARGET(a0)
	tst.b	d1
	bmi.s	.steps
	cmp.b	#15, d1
	beq.s	.joy1
	move.b	d0, d2			; joystick 0: directions to bits 3-6
	and.b	#$0f, d2
	lsl.b	#3, d2
	and.b	#$80, d0
	or.b	d0, d2
	move.b	V_KEYS+14(a0), d0
	and.b	#$07, d0
	or.b	d2, d0
	move.b	d0, V_KEYS+14(a0)
	bra.s	.changed
.joy1:
	move.b	d0, V_KEYS+15(a0)
	bra.s	.changed
.steps:					; a mouse packet's X ($80), then Y ($81)
	st	V_MOVED(a0)
	btst	#0, d1
	bne.s	.steps_y
	add.b	d0, V_MOUSE(a0)
	move.b	#$81, V_TARGET(a0)
	bra	.next
.steps_y:
	add.b	d0, V_MOUSE+1(a0)
	bra	.next
.fresh:
	cmp.b	#$f6, d0
	bhs.s	.header
	move.w	d0, d1
	and.w	#$7f, d1		; scancode; its bit number, mod 8
	move.w	d1, d2
	lsr.w	#3, d2			; its byte
	tst.b	d0
	bmi.s	.release
	bset	d1, V_KEYS(a0,d2.w)
	bra.s	.changed
.release:
	bclr	d1, V_KEYS(a0,d2.w)
.changed:
	st	V_CHANGED(a0)
	bra	.next
.header:
	move.b	d0, d1			; the header itself
	sub.b	#$f6, d0
	move.b	irq_packet_bytes(pc,d0.w), V_SKIP(a0)
	cmp.b	#$f8-$f6, d0
	blo.s	.not_mouse
	cmp.b	#$fb-$f6, d0
	bhi.s	.not_mouse
	; A relative mouse packet: its header's bits 0-1 are the mouse
	; buttons, and in TOS's mouse mode the joystick port's fire button
	; comes as one of them. Either one goes to scancode bit 0 (no key
	; has scancode 0). The steps follow.
	move.b	#$80, V_TARGET(a0)
	and.b	#$03, d1
	cmp.b	V_MOUSE+2(a0), d1
	beq.s	.same_buttons
	move.b	d1, V_MOUSE+2(a0)
	st	V_MOVED(a0)
.same_buttons:
	tst.b	d1
	sne	d1
	and.b	#$01, d1
	move.b	V_KEYS(a0), d2
	and.b	#$fe, d2
	or.b	d1, d2
	cmp.b	V_KEYS(a0), d2
	beq	.next
	move.b	d2, V_KEYS(a0)
	st	V_CHANGED(a0)
	bra	.next
.not_mouse:
	cmp.b	#$fe-$f6, d0
	blo	.next
	add.b	#14-($fe-$f6), d0	; $FE -> key byte 14, $FF -> 15
	move.b	d0, V_TARGET(a0)
	bra	.next
.midi:
	btst	#0, MIDI_CTRL.w
	beq.s	.done
	tst.b	MIDI_DATA.w
	bra	.next
.done:
	movem.l	(sp)+, d0-d2/a0
	bclr	#6, MFP_ISRB.w
	rte
; Bytes that follow each header $F6..$FF.
irq_packet_bytes:
	dc.b	7, 5, 2, 2, 2, 2, 6, 2, 1, 1
	even
irq_vars:
	ds.b	V_SIZE
irq_end:

; Take Timer B (its input counts the lines the Shifter displays), if the ST
; runs at 50 Hz; the VBL routine starts it each frame. Destroys d0, a0.
ovs_start:
	btst	#1, SYNC_MODE.w
	beq.s	.done
	move.w	sr, -(sp)
	move.w	#$2700, sr
	clr.b	MFP_TBCR.w
	move.l	TIMERB_VECTOR.w, ST_OLD_TIMERB(a4)
	move.b	MFP_IERA.w, ST_OLD_IERA(a4)
	move.b	MFP_IMRA.w, ST_OLD_IMRA(a4)
	lea	ovs_timerb(pc), a0
	move.l	a0, TIMERB_VECTOR.w
	lea	ovs_old_timerc(pc), a0
	move.l	TIMERC_VECTOR.w, (a0)
	lea	ovs_timerc(pc), a0
	move.l	a0, TIMERC_VECTOR.w
	bset	#0, MFP_IERA.w
	bset	#0, MFP_IMRA.w
	st	ST_OVS(a4)
	lea	ovs_on(pc), a0
	st	(a0)
	move.w	(sp)+, sr
.done:
	rts

; Give Timer B back to TOS. Destroys d0, a0.
ovs_stop:
	tst.b	ST_OVS(a4)
	beq.s	.done
	move.w	sr, -(sp)
	move.w	#$2700, sr
	lea	ovs_on(pc), a0
	sf	(a0)
	clr.b	MFP_TBCR.w
	bclr	#0, MFP_IERA.w
	bclr	#0, MFP_IMRA.w
	move.b	#$fe, MFP_IPRA.w
	move.b	ST_OLD_IERA(a4), d0
	and.b	#1, d0
	or.b	d0, MFP_IERA.w
	move.b	ST_OLD_IMRA(a4), d0
	and.b	#1, d0
	or.b	d0, MFP_IMRA.w
	move.l	ST_OLD_TIMERB(a4), TIMERB_VECTOR.w
	move.l	ovs_old_timerc(pc), TIMERC_VECTOR.w
	sf	ST_OVS(a4)
	move.w	(sp)+, sr
.done:
	rts

; From the VBL routine: Timer B armed for the end of line 198. TOS saves
; all registers.
ovs_vbl:
	move.w	ovs_on(pc), d0
	beq.s	.done
	clr.b	MFP_TBCR.w
	move.b	#SHIFTER_LINES-1, MFP_TBDR.w
	move.b	#8, MFP_TBCR.w		; event count mode
.done:
	rts

; Timer B, at the end of line 198. Wait for the end of line 199, then
; switch to 60 Hz for a moment: the 50 Hz end of the picture is not seen
; and the Shifter goes on into the bottom border. The 60 Hz must last past
; about cycle 500 of the line, where the Shifter looks for the end (measured
; on the Atari 800XL emulator's viewer: 12 NOPs left the border closed in
; many frames, 26 in none), and must be over before the next line starts,
; at 60 Hz about cycle 52 (36 on an STE): that line would be fetched 2
; bytes longer, and the Shifter, which counts the words of the four
; bitplanes, could stay one word off from then on: shifted objects in wrong
; colours. By the cycle count, 22 NOPs go back to 50 Hz at cycle 4 to 24 of
; the next line.
; The screens start on 256-byte boundaries and line 199 ends at offset
; $7D00 (200 * 160); from the end of line 198 on, that is the first time
; the video counter's low byte is 0 (it stands still in the border to the
; right of each line). A single byte cannot be read torn, and the base
; register need not be known (it may already hold the next screen). A
; handler that never sees it leaves the border closed this frame. So does
; one that finds it 0 at once: another interrupt held it up past the end of
; line 199, and how far is unknown, so its 60 Hz could reach the next line.
ovs_timerb:
	move.w	#$2700, sr
	movem.l	d0/a0, -(sp)
	clr.b	MFP_TBCR.w		; armed again at the next VBL
	lea	VIDEO_COUNT_LOW.w, a0
	move.w	#OVS_WAIT_LOOPS, d0
	tst.b	(a0)
	beq.s	.missed			; too late
.wait:
	tst.b	(a0)
	dbeq	d0, .wait
	bne.s	.missed
	move.b	#0, SYNC_MODE.w
	rept OVS_HOLD_NOPS
	nop
	endr
	move.b	#2, SYNC_MODE.w
.missed:
	movem.l	(sp)+, d0/a0
	move.b	#$fe, MFP_ISRA.w
	rte

ovs_on:
	dc.w	0			; not 0 = the VBL routine arms Timer B

; Timer C, TOS's 200 Hz clock, while Timer B is ours. TOS's handler runs at
; IPL 6 throughout, every fourth tick for long (GEM's timer, sound, key
; repeat), and held Timer B up: the ST's 50.05 Hz against those 50 Hz put
; that tick on line 199 about every 19 s, and the border stayed closed for
; a frame. At IPL 5 Timer B, above Timer C in the MFP's order, interrupts
; it; Timer C itself stays blocked by its in-service bit until TOS clears it.
ovs_timerc:
	move.w	#$2500, sr
	move.l	ovs_old_timerc(pc), -(sp)
	rts
ovs_old_timerc:
	dc.l	0

; Wait for a key; ASCII code in d0.b.
wait_key:
	move.w	#CON, -(sp)
	move.w	#Bconin, -(sp)
	trap	#13
	addq.l	#4, sp
	rts

msg_wrong_rez:
	dc.b	27,"E","C64: bitte in niedriger Aufloesung",13,10
	dc.b	"(320x200) starten. Taste druecken.",13,10,0
msg_no_mem:
	dc.b	27,"E","C64: kein Speicher (83 KB).",13,10
	dc.b	"Taste druecken.",13,10,0
msg_cls:
	dc.b	27,"E",0
	even

	include "inc/sidecart_functions.s"

; The NOP tail: this module is the last in the cartridge image, and the
; senders' wait loop must not be the image's last code (see main.s).
	even
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	nop
userfw_end:
