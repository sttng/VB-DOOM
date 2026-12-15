/* Virtual Boy link script: ROMSIZE ROM at 0x07000000 (the Makefile passes
   it; 2 MB by default), 64 KB WRAM at 0x05000000 */
OUTPUT_FORMAT("elf32-v810")
OUTPUT_ARCH(v810)
ENTRY(_start)

ROMSIZE = DEFINED(ROMSIZE) ? ROMSIZE : 0x200000;

/* Hot code placement. The V810's instruction cache is 1 KB, direct mapped,
   with 8-byte lines: code 1024 bytes apart shares a line, and code that
   doesn't stay in the cache runs several times slower. The loops that run
   together (a wall drawer with the sound interrupt, which comes 4200 times
   a second; the column drawer with the sprite and sky loops; the plane
   loop with R_RecordPlane, ...) are placed at these positions in the
   cache (address mod 1024) so that they don't push each other out; each
   group starts at the next address with its position. The positions were
   picked by measuring (VB_BENCH at three viewpoints, in full and Low
   detail); L_x=n on the make command line overrides one.
   The code without a position of its own is in three groups that start at
   L_TXT (the engine's files up to f_main.c), L_TXT2 (its other files) and
   L_TXT3 (the VB layer and the libraries): its functions share the cache
   with the placed ones, the best starts are 0.8% faster than the worst,
   and a change in one group doesn't move the others. The title's, the
   frame loop's and the melt's code, and the menus and intermission
   (in_main.c, m_main.c, o_main.c), come after it (.latetext). The
   melt's three loops start at L_MELT and stay in this order: melt_strips,
   which calls the other two, is in the middle, less than 1 KB from the far
   end of either. */
L_IRQ_DEF = 224;
L_DS_DEF = 560;
L_WP_DEF = 128;
L_SC_DEF = 512;
L_MP_DEF = 576;
L_PLL_DEF = 0;
L_BSP_DEF = 512;
L_SP_DEF = 592;
L_MR_DEF = 0;
L_DSP_DEF = 168;
L_DC_DEF = 96;
L_SL_DEF = 528;
L_SW_DEF = 512;
L_DCL_DEF = 64;
L_WR_DEF = 560;
L_WRL_DEF = 560;
L_TXT_DEF = 1000;
L_TXT2_DEF = 936;
L_TXT3_DEF = 844;
L_MELT_DEF = 372;

MEMORY
{
	rom  (rx) : ORIGIN = 0x07000000, LENGTH = 16M
	wram (rw) : ORIGIN = 0x05000000, LENGTH = 64K
}

SECTIONS
{
	.text 0x07000000 : {
		*(.text.start)
		__pad_irq = (1024 + (DEFINED(L_IRQ) ? L_IRQ : L_IRQ_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_irq;
		*(.text.vb_timer_irq)
		__pad_ds = (1024 + (DEFINED(L_DS) ? L_DS : L_DS_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_ds;
		*(.text.R_DrawSeg)
		*(.text.FixedDiv)
		__pad_wp = (1024 + (DEFINED(L_WP) ? L_WP : L_WP_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_wp;
		*(.text.Mars_Sec_R_WallPrep)
		__pad_sc = (1024 + (DEFINED(L_SC) ? L_SC : L_SC_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_sc;
		*(.text.R_SegCommands)
		*(.text.R_DrawSegSky)
		__pad_mp = (1024 + (DEFINED(L_MP) ? L_MP : L_MP_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_mp;
		*(.text.R_MapPlane)
		__pad_pll = (1024 + (DEFINED(L_PLL) ? L_PLL : L_PLL_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_pll;
		*(.text.R_PlaneLoopLow)
		*(.text.R_RecordPlane*)
		*(.text.R_PlaneLoop)
		__pad_mr = (1024 + (DEFINED(L_MR) ? L_MR : L_MR_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_mr;
		*(.text.R_MapRows*)
		*(.text.R_NextSpanJob*)
		__pad_dsp = (1024 + (DEFINED(L_DSP) ? L_DSP : L_DSP_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_dsp;
		*(.text.R_DrawSpans*)
		__pad_bsp = (1024 + (DEFINED(L_BSP) ? L_BSP : L_BSP_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_bsp;
		*(.text.R_RenderBSPNode)
		__pad_sp = (1024 + (DEFINED(L_SP) ? L_SP : L_SP_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_sp;
		*(.text.I_DrawSpriteColsC)
		*(.text.I_DrawMaskedColsC)
		*(.text.R_DrawVisSprite)
		__pad_txt = (1024 + (DEFINED(L_TXT) ? L_TXT : L_TXT_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_txt;
		*am_main.o(.text .text.*) *comnjag.o(.text .text.*) *comnnew.o(.text .text.*)
		*d_main.o(.text .text.*) *d_mapinfo.o(.text .text.*) *f_main.o(.text .text.*)
		__pad_txt2 = (1024 + (DEFINED(L_TXT2) ? L_TXT2 : L_TXT2_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_txt2;
		*/engine/*.o(EXCLUDE_FILE(*in_main.o *m_main.o *o_main.o) .text EXCLUDE_FILE(*in_main.o *m_main.o *o_main.o) .text.*)
		__pad_txt3 = (1024 + (DEFINED(L_TXT3) ? L_TXT3 : L_TXT3_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_txt3;
		*(EXCLUDE_FILE(*in_main.o *m_main.o *o_main.o) .text EXCLUDE_FILE(*in_main.o *m_main.o *o_main.o) .text.*)
		__pad_melt = (1024 + (DEFINED(L_MELT) ? L_MELT : L_MELT_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_melt;
		*(.latetext.melt1) *(.latetext.melt2) *(.latetext.melt3)
		*in_main.o(.text .text.*) *m_main.o(.text .text.*) *o_main.o(.text .text.*)
		*(.latetext .latetext.*)
		*(.rodata .rodata.* .rodata1)
		. = ALIGN(4);
	} >rom

	.wad : { . = ALIGN(4); *(.wad) } >rom

	.data : {
		__data_start = .;
		__pad_dc = (1024 + (DEFINED(L_DC) ? L_DC : L_DC_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_dc;
		*(.wramtext.I_DrawColumn)
		*(.wramtext.I_DrawColumnNPo2)
		/* the gaps before the positions take what fits: the drawer with no
		   position of its own and the larger tables */
		*(.wramtext.I_DrawSpan)
		__pad_sl = (1024 + (DEFINED(L_SL) ? L_SL : L_SL_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_sl;
		*(.wramtext.I_DrawSpanLow)
		*(.wramtext.vb_span_pair)
		*(.data.fuzzoffset)
		__pad_sw = (1024 + (DEFINED(L_SW) ? L_SW : L_SW_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_sw;
		*(.wramtext.vb_stereo_warp)
		*(.wramtext.warp_cover_back)
		*(.data.rndtable)
		__pad_dcl = (1024 + (DEFINED(L_DCL) ? L_DCL : L_DCL_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_dcl;
		*(.wramtext.I_DrawColumnLow)
		*(.wramtext.I_DrawColumnNPo2Low)
		__pad_wr = (1024 + (DEFINED(L_WR) ? L_WR : L_WR_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_wr;
		*(.wramtext.I_DrawWallRun)
		. = ALIGN(4);
		*(.data.S_sfx)
		__pad_wrl = (1024 + (DEFINED(L_WRL) ? L_WRL : L_WRL_DEF) - (ABSOLUTE(.) & 1023)) & 1023; . += __pad_wrl;
		*(.wramtext.I_DrawWallRunLow)
		*(.wramtext .wramtext.*)
		*(.data .data.* .sdata .sdata.* .gnu.linkonce.d.*)
		. = ALIGN(4);
		__data_end = .;
	} >wram AT>rom
	__data_lma = LOADADDR(.data);

	.bss (NOLOAD) : {
		__bss_start = .;
		*(.sbss .sbss.* .bss .bss.* COMMON)
		. = ALIGN(4);
		__bss_end = .;
	} >wram

	__gp = 0x05008000;
	__stack_top = 0x0500FFFC;
	__rom_end = __data_lma + SIZEOF(.data);

	ASSERT(__rom_end <= 0x07000000 + ROMSIZE - 0x220, "the ROM content does not fit: make ROMSIZE=0x400000")
	.vbheader 0x07000000 + ROMSIZE - 0x220 : { KEEP(*(.vbheader)) } >rom
	.vbvectors 0x07000000 + ROMSIZE - 0x200 : { KEEP(*(.vbvectors)) } >rom

	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
