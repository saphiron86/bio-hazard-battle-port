; ---------------------------------------------------------------------------
; 68000 vectors ($000000-$0000FF) and cartridge header ($000100-$0001FF)
; ---------------------------------------------------------------------------
; Taken from your ROM as they are, so the game's name and copyright line are not
; copied into this repository. The vectors point at ErrorTrap ($000200), NullInt
; ($000202), EntryPoint ($000204), VInt ($007BB8) and an rte in RAM ($FFFF06) for
; HInt; the unused ones carry their vector number in the top byte, and vector 63
; holds the sound driver's RAM address ($FFF26E).
Vectors:
	binclude	"build/baserom.bin",$0,$200
