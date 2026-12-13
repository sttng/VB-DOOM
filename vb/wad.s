	.section .wad, "a"
	.global	_vb_wad_data
	.align	4
_vb_wad_data:
	.incbin	"vbdoom.wad"
	.align	4
