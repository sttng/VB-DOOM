/* definitions shared by the VB and the host build */
#ifndef VBPORT_H
#define VBPORT_H

#include <stdint.h>
#include "vbhw.h"

/* the timer period while sounds play: 12 ticks of 20 us, a sample each
   (4167 Hz; tools/vbwad.py's SFX_US) */
#define VB_SFX_US     240

#ifdef VBHOST
extern uint8_t vb_vram_sim[0x40000];
#define VB_VRAM_PTR   (vb_vram_sim)
#else
#define VB_VRAM_PTR   ((uint8_t *)0)
#endif

/* zone: VIP memory from BGMap segment 1 (segment 0 holds the SPTR globals
   and the status bar's map) up to the renderer scratch */
#define VB_ZONE_BASE  (VB_VRAM_PTR + 0x22000)
#define VB_ZONE_SIZE  (0x3D800 - 0x22000 - VB_SCRATCH_SIZE)

/* renderer scratch in VIP memory, below the worlds: the visplanes' open
   arrays and the segs' clip bounds (R_Setup); between frames also map info
   parsing and the melt. The 3D view and its disparities are in WRAM, as VIP
   memory loads take twice as long. */
#define VB_SCRATCH_SIZE 0x4C00
#define VB_SCRATCH    (VB_VRAM_PTR + 0x3D800 - VB_SCRATCH_SIZE)

/* globals that must be SPTR-addressable: BGMap segment 0 */
#define VB_SPTR_GLOBALS (VB_VRAM_PTR + 0x20000)

/* renderer work buffer in WRAM */
#define VB_WORKBUF_SIZE (17*1024 + 128)

/* level-setup scratch: the left back framebuffer and the CHR block after it */
extern uint8_t *vb_back_l, *vb_back_r;
#define VB_TEMP_BASE  (vb_back_l)
#define VB_TEMP_SIZE  0x8000

/* screen layout */
#define VB_SCREEN_W   384

#define VB_SCREEN_H   224
#define VB_UI_XOFS    32      /* 320-wide UI coordinates, centred on 384 */

/* the 3D view's image in WRAM (vbdraw.c); the title screen keeps its fire
   there (engine/m_fire.c) */
extern uint32_t vb_img_[];
#define VB_IMG_SIZE   (VB_SCREEN_W * 48)

/* the timer interrupt's variables (vbsound.c), together so one register
   reaches them (VBI_* there) */
typedef struct {
	const void *list[6];    /* 0: the sounds playing (vbsound.c's isnd_t), NULL-terminated */
	unsigned mus_acc;       /* 24: microseconds towards the next music tick */
	unsigned mus_tick_us;   /* 28: microseconds per music tick */
	unsigned ms;            /* 32: milliseconds, for timing within a frame */
	uint16_t us_acc;        /* 36: microseconds towards the next millisecond */
	uint16_t us_inc;        /* 38: microseconds per interrupt */
	uint8_t mus_on;         /* 40: music plays */
} vb_irq_t;
extern volatile vb_irq_t vb_irq;
#define vb_ms (vb_irq.ms)

extern uint8_t *vb_wadbase;
extern volatile unsigned vb_vblank_count;

/* the save RAM, a byte per byte (vbhal.c, host/hostmain.c) */
void I_ReadSRAM(uint8_t *buffer, int offset, int len);
void I_WriteSRAM(const uint8_t *buffer, int offset, int len);

/* 64/32 divide */
int32_t vb_div64(int32_t hi, uint32_t lo, int32_t d);
extern const uint8_t vb_bitlen8[256];

/* (hi:lo) / dvsr, saturating. The renderer's dividends are below 2^40: one
   or two 32-bit divides; anything else takes vb_div64 (vbsys.c, some 400
   cycles). */
static inline int32_t vb_divu64(int32_t hi, uint32_t lo, int32_t dvsr)
{
	const uint32_t h = hi, d = dvsr;
	if (dvsr > 0) {
		if (h == 0) {
			const uint32_t q = lo / d;
			return q > 0x7fffffffu ? 0x7fffffff : q;
		}
		if (h < 256 && h < (d >> 17)) {
			/* 40/32 bits in one divide: drop the low sh bits of both (the
			   divisor keeps 16 or more, so the quotient is good to about
			   1/65536). Deterministic: shared vertices project alike. */
			const int sh = vb_bitlen8[h];
			const uint32_t q = ((h << (32 - sh)) | (lo >> sh)) / (d >> sh);
			return q > 0x7fffffffu ? 0x7fffffff : q;
		}
		if (h < 128) {
			/* a divisor below 2^24 here: exact, by long division, the
			   dividend's top 32 bits first, then its last 7 */
			const uint32_t n = (h << 25) | (lo >> 7);
			const uint32_t q = n / d, r = n - q * d;
			if (q >= (1u << 24))
				return 0x7fffffff;
			return (q << 7) | (((r << 7) | (lo & 127)) / d);
		}
	}
	return vb_div64(hi, lo, dvsr);
}

/* HAL (vbhal.c on the VB, host/hostmain.c on the PC) */
void vb_hal_init(void);
unsigned vb_hal_read_pad(void);
void vb_hal_pad_start(void);
int vb_hal_frt(void);
void vb_hal_error(const char *msg);
void vb_hal_flip_request(void);
int vb_hal_flip_busy(void);
int vb_hal_front(void);
unsigned vb_hal_frames(void);      /* display frames (50 a second) so far */
void vb_hal_set_brightness(int a, int b, int c);
void vb_hal_fade(int to, int frames, int atflip);   /* to 0..256 (normal) over display frames */
int vb_hal_fading(void);

/* vbdraw.c */
void vb_init_shades(const uint8_t *palette);
void vb_flip(void);
void vb_wait_back(void);

#endif
