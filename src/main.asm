; Bio-Hazard Battle (US/EU, SHA-1 dca9d505302ce9ff1f98c4da95505139c7d3cafc) disassembly
; Assembler: Macroassembler AS (python tools/build.py runs asl, then p2bin)
;
; The regions in config/regions.txt are generated from your ROM by tools/disasm.py;
; everything else is a binary include of build/baserom.bin. The build must always
; match the original ROM.

	cpu	68000
	supmode	on		; allow privileged instructions (move to sr, rte)
	padding	off		; never pad odd-length dc.b data
; AS keeps explicit instruction sizes as written, so disassembled code must
; always spell out .b/.w/.l and .s/.w branch sizes to reproduce the original.

	include	"src/hardware.asm"	; generated: hardware register names
	include	"src/ram.asm"		; generated: RAM variable names
	include	"src/z80names.asm"	; generated: Z80-side address names
	include	"src/symbols.asm"	; generated: equates for code outside the regions
	include	"src/header.asm"

; ---------------------------------------------------------------------------
; $000200-$0FFFFF: disassembled regions (config/regions.txt) interleaved with
; binclude ranges of the original ROM. Regenerate with python tools/disasm.py.
; ---------------------------------------------------------------------------
	include	"src/layout.asm"
