/*
  vbdraw.c - Virtual Boy video for d32xr

  The VIP framebuffers are 384x224, 2 bits per pixel, column major: each
  screen column is 64 bytes, a byte holds 4 vertically adjacent pixels with
  the topmost one in the low bits.

  The 3D view is rendered at half resolution in both directions and every
  rendered pixel becomes a 2x2 block (4x2 in Low detail). Textures hold 16
  grey levels; the shade tables give the pre-dithered block for each light
  level and grey level, so that a rendered column turns into whole nibbles
  and a 32-bit word covers 8 rendered rows.

  The 3D view is drawn into WRAM (vb_img), in the framebuffer format but
  with 48 bytes (the view's 192 rows) per screen column, which needs no
  back buffer: the next frame starts while the VIP is still flipping, and
  partial writes don't read display memory. I_StereoFinish copies it to
  the left eye and makes the right eye from it by shifting each pixel by
  its depth's disparity (vb_stereo_warp).

  Double buffering: the CPU draws into the framebuffer pair that is not
  displayed. A flip enables the VIP's drawing for one display frame: it
  swaps the pairs and clears the new back buffer (see vbhal.c).
*/
#include <stdlib.h>

#include "doomdef.h"
#include "r_local.h"
#include "mars.h"
#include "vbport.h"

uint8_t *vb_back_l, *vb_back_r;
/* Stereo: the 3D view is rendered once, into vb_img. While it is drawn,
   vb_disp receives the disparity (screen columns) of rendered row 2 of
   every 8. I_StereoFinish() then copies the image to the left eye and
   warps it into the right one. */
uint32_t vb_dw0;                  /* current disparity */
fixed_t vb_kw, vb_ks;             /* disparity per wall scale / sprite xscale */
uint32_t vb_kp;                   /* disparity * plane distance */
static int vb_conv;               /* disparity at the convergence distance */
int vb_flips;
int vb_back_ready;
static int sbar_world;
static void vb_sbar_world(int on);

static const int16_t *vb_cmap;       /* VBCMAP16 lump: 2 x 33 rows of 256 16-bit shade entries */
static const uint8_t *vb_cmap8;      /* VBCMAP8: same, packed to a byte (left nibble | right << 4) */
static uint8_t vb_lum[256];          /* palette index -> 0..12 level */
static uint8_t vb_dark[256];         /* darken every 2-bit pixel of a byte by one step */

int8_t *dc_colormaps, *dc_colormaps2;
int8_t *dc_hcolormaps, *dc_hcolormaps2;
int8_t *dc_lcolormaps, *dc_lcolormaps2;

/* view placement on screen, in screen pixels */
static int view_x0, view_y0;
static int vb_colw = 2;   /* screen columns per rendered column (4 in low detail) */
/* the 3D view: screen column c of the view at vb_img + c * IMG_STRIDE */
#define IMG_STRIDE 48
uint32_t vb_img_[VB_SCREEN_W * IMG_STRIDE / 4];
_Static_assert(sizeof(vb_img_) == VB_IMG_SIZE, "VB_IMG_SIZE");
#define vb_img ((uint8_t *)vb_img_)
/* the disparity of rendered rows 2 mod 8 (all the warp reads), per pair of
   screen columns: vb_disp[pair * 12 + row / 8]. In WRAM: the warp reads all
   of it every frame */
static uint8_t vb_disp[VB_SCREEN_W / 2 * 12] __attribute__((aligned(4)));


/* ------------------------------------------------------------------------ */

void R_InitColormaps(void)
{
	int l = W_CheckNumForName("VBCMAP16");
	if (l < 0)
		I_Error("VBCMAP16 lump missing:\nrebuild the WAD");
	vb_cmap = W_POINTLUMPNUM(l);
	l = W_CheckNumForName("VBCMAP8");
	vb_cmap8 = l < 0 ? NULL : W_POINTLUMPNUM(l);
	dc_colormaps = dc_colormaps2 = (int8_t *)vb_cmap;
	dc_hcolormaps = dc_hcolormaps2 = (int8_t *)vb_cmap;
	dc_lcolormaps = dc_lcolormaps2 = (int8_t *)vb_cmap;
}

void vb_init_shades(const uint8_t *pal)
{
	int i;
	for (i = 0; i < 256; i++) {
		int r = pal[i*3], g = pal[i*3+1], b = pal[i*3+2];
		int lum = (r * 77 + g * 150 + b * 29) >> 8;
		vb_lum[i] = (lum * 12 + 127) / 255;
	}
	for (i = 0; i < 256; i++) {
		int j, o = 0;
		for (j = 0; j < 4; j++) {
			int p = (i >> (j*2)) & 3;
			if (p) p--;
			o |= p << (j*2);
		}
		vb_dark[i] = o;
	}
	vb_back_l = VB_VRAM_PTR + (vb_hal_front() ? VB_FB_L0 : VB_FB_L1);
	vb_back_r = VB_VRAM_PTR + (vb_hal_front() ? VB_FB_R0 : VB_FB_R1);
}

/* brightness: the palette shifts (damage, pickups) become a brightness change */
void I_SetPalette(const byte *palette)
{
	int i, sum = 0;
	for (i = 0; i < 256*3; i += 3*16)
		sum += palette[i] + palette[i+1] + palette[i+2];
	/* reference sum for PLAYPAL 0 is computed on first call */
	{
		static int ref = 0;
		int boost;
		if (!ref) ref = sum ? sum : 1;
		boost = (sum * 32) / ref;
		if (boost < 32) boost = 32;
		if (boost > 56) boost = 56;
		vb_hal_set_brightness(boost, boost * 2, boost);
	}
}

/* the start-up screens' fades: n/d of the normal brightness (I_SetPalette's
   for the base palette) */
ATTR_LATE_CODE void I_SetFade(int n, int d)
{
	vb_hal_set_brightness(32 * n / d, 64 * n / d, 32 * n / d);
}

/* ------------------------------------------------------------------------ */
/* buffer management */

void vb_wait_back(void)
{
	if (vb_back_ready)
		return;
	{
		int t0 = I_GetFRTCounter();
		while (vb_hal_flip_busy())
			;
		vb_prof[2] += I_GetFRTCounter() - t0;
	}
	vb_back_l = VB_VRAM_PTR + (vb_hal_front() ? VB_FB_L0 : VB_FB_L1);
	vb_back_r = VB_VRAM_PTR + (vb_hal_front() ? VB_FB_R0 : VB_FB_R1);
	vb_back_ready = 1;
}

extern volatile unsigned vb_wd;
void vb_flip(void)
{
	vb_wait_back();
	vb_sbar_world(sbar_world);
	sbar_world = 0;
	vb_back_ready = 0;
	vb_hal_flip_request();
	vb_flips++;
	vb_wd = 0;	/* a frame went out: the watchdog in vbhal.c stays quiet */
}

pixel_t *I_FrameBuffer(void)
{
	vb_wait_back();
	return (pixel_t *)vb_back_l;
}

pixel_t *I_OverwriteBuffer(void)
{
	return I_FrameBuffer();
}

int I_FrameBufferHeight(void) { return 224; }
int I_IsPAL(void) { return 0; }

extern short sbar_height;

int I_ViewportYPos(void)
{
	/* in 32X screen lines: centered in the area above the status bar */
	int avail = 224 - 32;
	int y = (avail - viewportHeight * 2) / 2;
	return y & ~15;
}

pixel_t *I_ViewportBuffer(void)
{
	/* the back buffer is waited for lazily by the drawers, so BSP and wall
	   setup overlap the VIP flip */
	vb_colw = lowres ? 4 : 2;
	view_x0 = (VB_SCREEN_W - viewportWidth * vb_colw) / 2;
	view_y0 = I_ViewportYPos();
	if (viewportHeight * 2 > IMG_STRIDE * 4)
		I_Error("view too high for vb_img");
	return (pixel_t *)vb_back_l;
}

void I_ClearFrameBuffer(void)
{
	/* the VIP clears the back buffer during every flip */
}

void I_ResetLineTable(void) { }
void I_StoreScreenCopy(void) { }
void I_RestoreScreenCopy(void) { }
void I_SwapScreenCopy(void) { }
void I_LoadFonts(void) { }

/* ------------------------------------------------------------------------ */
/* 3D view column drawers

   A texel byte holds the grey levels of two images, one per nibble. The
   shade tables give, per light row, the 2x2 dither block of either nibble:
   the high nibble's table follows the low one's PLANE_LIGHT entries on, and
   the caller has added that to light for an image in the high nibbles.

   VBCMAP16 entries are 16-bit (halfword loads take half the time of word
   loads): bits 0-3 = the 2 pixels of the left screen column, bits 8-11 =
   the right screen column. OR-ing the entries of two rendered rows, the
   second shifted by 4, gives a byte of the left column in the low byte and
   a byte of the right column in the high byte. They are read with
   sign-extending loads, which their zero top bits make harmless.
*/
/* an entry with the left column in bits 0-3 and the right in bits 16-19 */
#define CMAP_WIDE(e) ((((e) << 8) | (e)) & 0x000f000fu)

/* the hot drawers run from WRAM; calls back into ROM code have to go
   through a pointer since jal can't reach 32 MB */
#ifdef VBHOST
#define WRAMCODE(name)
#else
/* each in its own section, so vb.ld can place it (see there) */
#define WRAMCODE(name) __attribute__((section(".wramtext." #name), noinline))
#endif
static void (* volatile vb_wait_back_p)(void) = vb_wait_back;
#define ENSURE_BACK() do { if (!vb_back_ready) vb_wait_back_p(); } while (0)


static const uint8_t log2tab[257] = {
	[1] = 0, [2] = 1, [4] = 2, [8] = 3, [16] = 4, [32] = 5, [64] = 6, [128] = 7, [256] = 8 };

/* The column drawer works in groups of 4 rendered rows: a group is a
   halfword of each of the rendered column's two screen columns (four in
   low detail). It is kept small, since it runs together with R_DrawSeg's
   loop and the sound interrupt, and the V810 runs code that doesn't stay
   in its 1 KB instruction cache several times slower.

   pos is the texel position: for power-of-two heights the texel index is
   in the top bits, so it wraps by itself; other heights wrap by a compare.

   The column's disparity goes into vb_disp for every 8 rows whose row 2 it
   covers. */
#define HS (IMG_STRIDE / 2)     /* the next screen column, in halfwords */

/* n rows of a rendered column, from row s / 4 of the group at h on */
static inline __attribute__((always_inline)) void vb_colrows(uint16_t *h, int s, int n,
	const int16_t *cmap, const int8_t *src, uint32_t pos, const uint32_t step, const int sh,
	const uint32_t wrap, const int npo2, const int low)
{
#define NEXT() do { pos += step; if (npo2 && pos >= wrap) pos -= wrap; } while (0)
#define FETCH(e) do { e = cmap[src[pos >> sh]]; NEXT(); } while (0)

	if (s)
		goto partial;

	for (;;) {
		/* whole groups */
		if (n >= 4) {
			do {
				/* a: rows 0-1, b: rows 2-3, each left byte | right byte << 8 */
				uint32_t a, b, e;
				FETCH(a);
				FETCH(e); a |= e << 4;
				FETCH(b);
				FETCH(e); b |= e << 4;
				if (low) {
					/* four screen columns: put the halfwords together first */
					const uint32_t l = (a & 0xff) | (b << 8), r = (a >> 8) | (b & 0xff00);
					h[0] = l;
					h[HS] = r;
					h[2 * HS] = l;
					h[3 * HS] = r;
				} else {
					/* two: four byte stores are quicker than that */
					uint8_t *const hb = (uint8_t *)h;
					hb[0] = a; hb[1] = b;
					hb[2 * HS] = a >> 8; hb[2 * HS + 1] = b >> 8;
				}
				h++;
			} while ((n -= 4) >= 4);
		}
		if (n <= 0)
			break;
		s = 0;
partial:
		/* a group with rows above or below the column */
		{
			uint32_t a = 0, m = 0, e;
			do {
				FETCH(e);
				a |= CMAP_WIDE(e) << s;
				m |= 0x000f000fu << s;
				s += 4;
				n--;
			} while (s < 16 && n > 0);
			h[0] = (h[0] & ~m) | a;
			h[HS] = (h[HS] & ~(m >> 16)) | (a >> 16);
			if (low) {
				h[2 * HS] = (h[2 * HS] & ~m) | a;
				h[3 * HS] = (h[3 * HS] & ~(m >> 16)) | (a >> 16);
			}
			h++;
		}
		if (n <= 0)
			break;
	}
#undef FETCH
#undef NEXT
}

/* a column's disparity v for nb rows of 8, from d on */
static inline __attribute__((always_inline)) void vb_coldisp(uint8_t *d, int nb, const uint8_t v, const int low)
{
	do {
		d[0] = v;
		if (low)
			d[12] = v;
		d++;
	} while (--nb);
}

static inline __attribute__((always_inline)) void vb_drawcol(int dc_x, int dc_yl, int dc_yh, int light,
	fixed_t frac, fixed_t fracstep, inpixel_t *dc_source, int dc_texheight, const int npo2, const int low)
{
	const int16_t *cmap = vb_cmap + 128 + light;
	const int8_t *src = (const int8_t *)dc_source;
	int n = dc_yh - dc_yl + 1;
	uint32_t pos, step, wrap = 0;
	int sh;
	uint16_t *col;

	if (n <= 0)
		return;

	if (npo2) {
		const fixed_t heightfrac = dc_texheight << FRACBITS;
		if (dc_texheight <= 0)
			return;
		if (frac < 0) {
			frac %= heightfrac;
			if (frac < 0) frac += heightfrac;
		} else if (frac >= heightfrac)
			frac %= heightfrac;
		if (fracstep >= heightfrac)
			fracstep %= heightfrac;
		pos = frac, step = fracstep, wrap = heightfrac, sh = FRACBITS;
	} else {
		const int hb = dc_texheight <= 256 ? log2tab[dc_texheight] : 8;
		if (hb == 0) {      /* 1 texel high */
			pos = step = 0, sh = 31;
		} else {
			sh = 32 - hb;
			pos = (uint32_t)frac << (16 - hb);
			step = (uint32_t)fracstep << (16 - hb);
		}
	}

	col = (uint16_t *)(vb_img + dc_x * (low ? 4 : 2) * IMG_STRIDE);
	vb_colrows(col + (dc_yl >> 2), (dc_yl & 3) * 4, n, cmap, src, pos, step, sh, wrap, npo2, low);

	{
		/* disparity: the words whose row 2 (mod 8) is in dc_yl..dc_yh */
		int b = (dc_yl + 5) >> 3, nb = ((dc_yh - 2) >> 3) - b + 1;
		if (nb > 0)
			vb_coldisp(vb_disp + dc_x * (low ? 24 : 12) + b, nb, vb_dw0, low);
	}
}

/* All the columns of one texture of a wall, for R_DrawSeg's second pass:
   what the column drawer does for each of them, without the calls, their
   arguments and register saving (as much work as an average column's
   pixels), and with the texture's values staying in registers. Heights are
   powers of two here (wallrun_t). */
static inline __attribute__((always_inline)) void vb_wallrun(const segcol_t *c, int x, int count,
	const wallrun_t *run, const int low)
{
	const int16_t *rp = &c->rows[run->texnum];
	const int8_t *const data = (const int8_t *)run->data;
	const int16_t *const cmapbase = vb_cmap + 128 + run->lightofs;
	const fixed_t texturemid = run->texturemid;
	const int widthmask = run->widthmask;
	const int hb = run->heightbits, sh = 32 - hb;
	const int cy = centerY;
	uint16_t *col = (uint16_t *)(vb_img + x * (low ? 4 : 2) * IMG_STRIDE);
	uint8_t *disp = vb_disp + x * (low ? 24 : 12);

	do {
		const int rows = *rp;
		if (rows) {
			const int top = rows & 0xff, bottom = rows >> 8;
			const uint32_t iscale = c->iscale;
			const int lightcol = c->lightcol;
			/* as in vb_drawcol, with dc_yl = top, dc_yh = bottom - 1 */
			const int b = (top + 5) >> 3, nb = ((bottom - 3) >> 3) - b + 1;

			vb_colrows(col + (top >> 2), (top & 3) * 4, bottom - top,
				cmapbase + (lightcol & ~0xff), data + ((lightcol & widthmask) << hb),
				(uint32_t)(texturemid - (cy - top) * iscale) << (16 - hb), iscale << (16 - hb),
				sh, 0, 0, low);
			if (nb > 0)
				vb_coldisp(disp + b, nb, c->depth, low);
		}
		c++;
		rp += sizeof(segcol_t) / sizeof(*rp);
		col += (low ? 4 : 2) * HS;
		disp += low ? 24 : 12;
	} while (--count);
}

WRAMCODE(I_DrawWallRun) void I_DrawWallRun(const segcol_t *cols, int x, int count, const wallrun_t *run)
{
	vb_wallrun(cols, x, count, run, 0);
}

WRAMCODE(I_DrawWallRunLow) void I_DrawWallRunLow(const segcol_t *cols, int x, int count, const wallrun_t *run)
{
	vb_wallrun(cols, x, count, run, 1);
}

WRAMCODE(I_DrawColumn) void I_DrawColumn(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	vb_drawcol(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight, 0, 0);
}

WRAMCODE(I_DrawColumnNPo2) void I_DrawColumnNPo2(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	vb_drawcol(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight, 1, 0);
}

WRAMCODE(I_DrawColumnLow) void I_DrawColumnLow(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	vb_drawcol(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight, 0, 1);
}

WRAMCODE(I_DrawColumnNPo2Low) void I_DrawColumnNPo2Low(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	vb_drawcol(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight, 1, 1);
}

/* 4-bit textures don't exist in the 32X data: draw them as 8-bit */
static drawcol_t volatile p_dc = I_DrawColumn, p_dcn = I_DrawColumnNPo2, p_dcl = I_DrawColumnLow, p_dcnl = I_DrawColumnNPo2Low;
static drawspan_t volatile p_dsl = I_DrawSpanLow;
void I_Draw4bColumn(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	p_dc(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight);
}
void I_Draw4bColumnNPo2(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	p_dcn(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight);
}
void I_Draw4bColumnLow(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	p_dcl(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight);
}
void I_Draw4bColumnNPo2Low(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	p_dcnl(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight);
}

/* spectre fuzz: darken what is already on screen, offset by a row up/down */
static VINT fuzzpos;
void I_DrawFuzzColumn(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	uint8_t *l, *r;
	int y;
	if (dc_yl < 1) dc_yl = 1;
	if (dc_yh > viewportHeight - 2) dc_yh = viewportHeight - 2;
	if (dc_yl > dc_yh) return;
	l = vb_img + dc_x * vb_colw * IMG_STRIDE;
	(void)r;
	for (y = dc_yl; y <= dc_yh; y++) {
		int sy = y + (fuzzoffset[fuzzpos] > 0 ? 1 : -1);
		int sh = (y & 1) * 4, ssh = (sy & 1) * 4;
		int k;
		if (++fuzzpos == FUZZTABLE) fuzzpos = 0;
		for (k = 0; k < vb_colw; k++) {
			uint8_t *c = l + k * IMG_STRIDE;
			unsigned v = vb_dark[(c[sy >> 1] >> ssh) & 15] & 15;
			unsigned nb = (c[y >> 1] & ~(15 << sh)) | (v << sh);
			c[y >> 1] = nb;   /* colour only: keep the disparity behind it */
		}
	}
}

void I_DrawFuzzColumnLow(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	I_DrawFuzzColumn(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight);
}

void I_DrawColumnNoDraw(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac_,
	fixed_t fracstep, inpixel_t* dc_source, int dc_texheight) { }

/* ------------------------------------------------------------------------ */
/* spans: one rendered row = one nibble in each of two screen columns */

/* disparity goes in for rendered rows 2 mod 8 only (the warp reads those):
   d is the pair's vb_disp entry */
static inline void put_nib(uint8_t *l, int sh, unsigned c, uint8_t *d)
{
	c = (c & 15) | ((c >> 4) & 0xf0);
	uint8_t a = (l[0] & ~(15 << sh)) | ((c & 15) << sh);
	uint8_t b = (l[IMG_STRIDE] & ~(15 << sh)) | ((c >> 4) << sh);
	l[0] = a;
	l[IMG_STRIDE] = b;
	if (d) d[0] = (uint8_t)vb_dw0;
}

WRAMCODE(I_DrawSpan) void I_DrawSpan(int ds_y, int ds_x1, int ds_x2, int light, fixed_t ds_xfrac,
	fixed_t ds_yfrac, fixed_t ds_xstep, fixed_t ds_ystep, inpixel_t *ds_source, int dc_texheight)
{
	const int16_t *cmap = vb_cmap + 128 + light;
	unsigned xfrac = ds_xfrac, yfrac = ds_yfrac;
	const unsigned xmask = dc_texheight - 1;
	const unsigned ymask = (dc_texheight - 1) * dc_texheight;
	const int sh = (ds_y & 1) * 4;
	uint8_t *d = (ds_y & 7) == 2 ? vb_disp + ds_x1 * 12 + (ds_y >> 3) : NULL;
	uint8_t *dest = vb_img + ds_x1 * 2 * IMG_STRIDE + (ds_y >> 1);
	int n = ds_x2 - ds_x1 + 1;

	while (n-- > 0) {
		unsigned spot = ((yfrac >> 16) & ymask) + ((xfrac >> 16) & xmask);
		put_nib(dest, sh, cmap[(int8_t)ds_source[spot]], d);
		dest += 2 * IMG_STRIDE;
		if (d)
			d += 12;
		xfrac += ds_xstep;
		yfrac += ds_ystep;
	}
}

/* low detail spans: x is in pairs of rendered columns, 4 screen columns per
   texel; d is the first pair's vb_disp entry */
static inline void put_nib2(uint8_t *l, int sh, unsigned c, uint8_t *d)
{
	c = (c & 15) | ((c >> 4) & 0xf0);
	const uint8_t m = ~(15 << sh);
	uint8_t a = (l[0] & m) | ((c & 15) << sh);
	uint8_t b = (l[IMG_STRIDE] & m) | ((c >> 4) << sh);
	uint8_t a2 = (l[2 * IMG_STRIDE] & m) | ((c & 15) << sh);
	uint8_t b2 = (l[3 * IMG_STRIDE] & m) | ((c >> 4) << sh);
	l[0] = a; l[IMG_STRIDE] = b;
	l[2 * IMG_STRIDE] = a2; l[3 * IMG_STRIDE] = b2;
	if (d) {
		uint8_t d0 = vb_dw0;
		d[0] = d0; d[12] = d0;
	}
}

/* 64x64 flats: x and y packed into one 32-bit position (x in the top 16
   bits with 10 fraction bits, y*64 below), so one add steps both; the
   8-bit shade table holds the left column's nibble low and the right's high */
#define SPAN64_SETUP \
	uint32_t pos = ((xfrac << 10) & 0xffff0000) | ((yfrac >> 12) & 0xffff); \
	const uint32_t step = ((ds_xstep << 10) & 0xffff0000) | ((ds_ystep >> 12) & 0xffff);
#define SPAN64_SPOT ((pos >> 26) | ((pos >> 4) & 0x0fc0))

WRAMCODE(I_DrawSpanLow) void I_DrawSpanLow(int ds_y, int ds_x1, int ds_x2, int light, fixed_t ds_xfrac,
	fixed_t ds_yfrac, fixed_t ds_xstep, fixed_t ds_ystep, inpixel_t *ds_source, int dc_texheight)
{
	unsigned xfrac = ds_xfrac, yfrac = ds_yfrac;
	uint8_t *l = vb_img + ds_x1 * 4 * IMG_STRIDE + (ds_y >> 1);
	uint8_t *r = vb_disp + ds_x1 * 24 + (ds_y >> 3);
	int n = ds_x2 - ds_x1 + 1;

	if (dc_texheight == 64 && vb_cmap8) {
		const uint8_t *cmap = vb_cmap8 + 128 + light;
		const int8_t *src = (const int8_t *)ds_source;
		SPAN64_SETUP
		if (ds_y & 1) {
			while (n-- > 0) {
				unsigned c = cmap[src[SPAN64_SPOT]];
				unsigned cl = (c & 15) << 4, cr = c & 0xf0;
				uint8_t a = (l[0] & 0x0f) | cl, b = (l[IMG_STRIDE] & 0x0f) | cr;
				uint8_t a2 = (l[2 * IMG_STRIDE] & 0x0f) | cl, b2 = (l[3 * IMG_STRIDE] & 0x0f) | cr;
				l[0] = a; l[IMG_STRIDE] = b;
				l[2 * IMG_STRIDE] = a2; l[3 * IMG_STRIDE] = b2;
				l += 4 * IMG_STRIDE;
				pos += step;
			}
		} else if ((ds_y & 7) != 2) {
			while (n-- > 0) {
				unsigned c = cmap[src[SPAN64_SPOT]];
				unsigned cl = c & 15, cr = c >> 4;
				uint8_t a = (l[0] & 0xf0) | cl, b = (l[IMG_STRIDE] & 0xf0) | cr;
				uint8_t a2 = (l[2 * IMG_STRIDE] & 0xf0) | cl, b2 = (l[3 * IMG_STRIDE] & 0xf0) | cr;
				l[0] = a; l[IMG_STRIDE] = b;
				l[2 * IMG_STRIDE] = a2; l[3 * IMG_STRIDE] = b2;
				l += 4 * IMG_STRIDE;
				pos += step;
			}
		} else {
			const uint8_t d0 = vb_dw0;
			while (n-- > 0) {
				unsigned c = cmap[src[SPAN64_SPOT]];
				unsigned cl = c & 15, cr = c >> 4;
				uint8_t a = (l[0] & 0xf0) | cl, b = (l[IMG_STRIDE] & 0xf0) | cr;
				uint8_t a2 = (l[2 * IMG_STRIDE] & 0xf0) | cl, b2 = (l[3 * IMG_STRIDE] & 0xf0) | cr;
				l[0] = a; l[IMG_STRIDE] = b;
				l[2 * IMG_STRIDE] = a2; l[3 * IMG_STRIDE] = b2;
				r[0] = d0; r[12] = d0;
				l += 4 * IMG_STRIDE; r += 24;
				pos += step;
			}
		}
		return;
	}
	{
		const int16_t *cmap = vb_cmap + 128 + light;
		const unsigned xmask = dc_texheight - 1;
		const unsigned ymask = (dc_texheight - 1) * dc_texheight;
		const int sh = (ds_y & 1) * 4;
		if ((ds_y & 7) != 2)
			r = NULL;
		while (n-- > 0) {
			unsigned spot = ((yfrac >> 16) & ymask) + ((xfrac >> 16) & xmask);
			put_nib2(l, sh, cmap[(int8_t)ds_source[spot]], r);
			l += 4 * IMG_STRIDE;
			if (r)
				r += 24;
			xfrac += ds_xstep;
			yfrac += ds_ystep;
		}
	}
}

/* two rows of one framebuffer byte at once: every byte is plainly written,
   with no read-modify-write */
static inline void span_single(const vbspan_t *s, int x2)
{
	vb_dw0 = s->depth;
	I_DrawSpanLow(s->y, s->x, x2, s->light, s->xfrac, s->yfrac, s->xstep, s->ystep, s->src, s->size);
}

WRAMCODE(vb_span_pair) static void vb_span_pair(const vbspan_t *a, const vbspan_t *b, int x2)
{
	const vbspan_t *e = (a->y & 1) ? b : a, *o = (a->y & 1) ? a : b;
	const int xs = e->x > o->x ? e->x : o->x;
	int n;

	if (xs > x2 || e->size != 64 || !vb_cmap8) {
		span_single(e, x2);
		span_single(o, x2);
		return;
	}
	{
		uint8_t *l = vb_img + xs * 4 * IMG_STRIDE + (e->y >> 1);
		const uint8_t *ce = vb_cmap8 + 128 + e->light, *co = vb_cmap8 + 128 + o->light;
		const int8_t *src = (const int8_t *)e->src;
		/* same packed stepping as I_DrawSpanLow */
		const uint32_t se = (((unsigned)e->xstep << 10) & 0xffff0000) | (((unsigned)e->ystep >> 12) & 0xffff);
		const uint32_t so = (((unsigned)o->xstep << 10) & 0xffff0000) | (((unsigned)o->ystep >> 12) & 0xffff);
		uint32_t pe = (((unsigned)e->xfrac << 10) & 0xffff0000) | (((unsigned)e->yfrac >> 12) & 0xffff);
		uint32_t po = (((unsigned)o->xfrac << 10) & 0xffff0000) | (((unsigned)o->yfrac >> 12) & 0xffff);
#define SPOT(p) (((p) >> 26) | (((p) >> 4) & 0x0fc0))

		/* where one row starts before the other, it is alone up to xs: as
		   I_DrawSpanLow draws it, but here, without the call and its set-up */
		if ((n = xs - e->x) > 0) {
			uint8_t *q = l - n * 4 * IMG_STRIDE;
			uint8_t *r = (e->y & 7) == 2 ? vb_disp + e->x * 24 + (e->y >> 3) : NULL;
			const uint8_t d = e->depth;
			do {
				const unsigned c = ce[src[SPOT(pe)]];
				const unsigned cl = c & 15, cr = c >> 4;
				const uint8_t a = (q[0] & 0xf0) | cl, b = (q[IMG_STRIDE] & 0xf0) | cr;
				const uint8_t a2 = (q[2 * IMG_STRIDE] & 0xf0) | cl, b2 = (q[3 * IMG_STRIDE] & 0xf0) | cr;
				q[0] = a; q[IMG_STRIDE] = b; q[2 * IMG_STRIDE] = a2; q[3 * IMG_STRIDE] = b2;
				if (r) {
					r[0] = d; r[12] = d;
					r += 24;
				}
				q += 4 * IMG_STRIDE;
				pe += se;
			} while (--n);
		} else if ((n = xs - o->x) > 0) {
			uint8_t *q = l - n * 4 * IMG_STRIDE;
			do {
				const unsigned c = co[src[SPOT(po)]];
				const unsigned cl = (c & 15) << 4, cr = c & 0xf0;
				const uint8_t a = (q[0] & 0x0f) | cl, b = (q[IMG_STRIDE] & 0x0f) | cr;
				const uint8_t a2 = (q[2 * IMG_STRIDE] & 0x0f) | cl, b2 = (q[3 * IMG_STRIDE] & 0x0f) | cr;
				q[0] = a; q[IMG_STRIDE] = b; q[2 * IMG_STRIDE] = a2; q[3 * IMG_STRIDE] = b2;
				q += 4 * IMG_STRIDE;
				po += so;
			} while (--n);
		}
		n = x2 - xs + 1;
		if ((e->y & 7) == 2) {
			uint8_t *r = vb_disp + xs * 24 + (e->y >> 3);
			const uint8_t d = e->depth;
			do {
				unsigned c0 = ce[src[SPOT(pe)]], c1 = co[src[SPOT(po)]];
				uint8_t lo = (c0 & 15) | (c1 << 4), hi = (c0 >> 4) | (c1 & 0xf0);
				l[0] = lo; l[IMG_STRIDE] = hi; l[2 * IMG_STRIDE] = lo; l[3 * IMG_STRIDE] = hi;
				r[0] = d; r[12] = d;
				l += 4 * IMG_STRIDE; r += 24;
				pe += se; po += so;
			} while (--n);
		} else {
			do {
				unsigned c0 = ce[src[SPOT(pe)]], c1 = co[src[SPOT(po)]];
				uint8_t lo = (c0 & 15) | (c1 << 4), hi = (c0 >> 4) | (c1 & 0xf0);
				l[0] = lo; l[IMG_STRIDE] = hi; l[2 * IMG_STRIDE] = lo; l[3 * IMG_STRIDE] = hi;
				l += 4 * IMG_STRIDE;
				pe += se; po += so;
			} while (--n);
		}
#undef SPOT
	}
}

void (* volatile vb_drawspanpair)(const vbspan_t *a, const vbspan_t *b, int x2) = vb_span_pair;

void VB_DrawSpanSingle(const vbspan_t *s, int x2)
{
	vb_dw0 = s->depth;
	p_dsl(s->y, s->x, x2, s->light, s->xfrac, s->yfrac, s->xstep, s->ystep, s->src, s->size);
}

/* the low-res swap variant draws with x and y swapped in the flat */
void I_DrawSpanLowSwap(int ds_y, int ds_x1, int ds_x2, int light, fixed_t ds_xfrac,
	fixed_t ds_yfrac, fixed_t ds_xstep, fixed_t ds_ystep, inpixel_t *ds_source, int dc_texheight)
{
	p_dsl(ds_y, ds_x1, ds_x2, light, ds_xfrac, ds_yfrac, ds_xstep, ds_ystep, ds_source, dc_texheight);
}

void I_DrawSpanPotatoLow(int ds_y, int ds_x1, int ds_x2, int light, fixed_t ds_xfrac,
	fixed_t ds_yfrac, fixed_t ds_xstep, fixed_t ds_ystep, inpixel_t *ds_source, int dc_texheight)
{
	const unsigned c = vb_cmap[128 + light + (int8_t)ds_source[0]];
	const int sh = (ds_y & 1) * 4;
	uint8_t *dest = vb_img + ds_x1 * 4 * IMG_STRIDE + (ds_y >> 1);
	uint8_t *d = (ds_y & 7) == 2 ? vb_disp + ds_x1 * 24 + (ds_y >> 3) : NULL;
	int n = ds_x2 - ds_x1 + 1;
	while (n-- > 0) {
		put_nib2(dest, sh, c, d);
		dest += 4 * IMG_STRIDE;
		if (d)
			d += 24;
	}
}

void I_DrawSpanPotato(int ds_y, int ds_x1, int ds_x2, int light, fixed_t ds_xfrac,
	fixed_t ds_yfrac, fixed_t ds_xstep, fixed_t ds_ystep, inpixel_t *ds_source, int dc_texheight)
{
	I_DrawSpanPotatoLow(ds_y, ds_x1, ds_x2, light, ds_xfrac, ds_yfrac, ds_xstep, ds_ystep, ds_source, dc_texheight);
}

void I_DrawSpanNoDraw(int ds_y, int ds_x1, int ds_x2, int light, fixed_t ds_xfrac,
	fixed_t ds_yfrac, fixed_t ds_xstep, fixed_t ds_ystep, inpixel_t* ds_source, int dc_texheight) { }

/* ------------------------------------------------------------------------ */
/* 2D: single screen pixels, 320x224 32X coordinates centered on 384 */

static inline void pset(int x, int y, unsigned v)
{
	int ofs = x * 64 + (y >> 2);
	int sh = (y & 3) * 2;
	uint8_t b = (vb_back_l[ofs] & ~(3 << sh)) | (v << sh);
	vb_back_l[ofs] = b;
	vb_back_r[ofs] = b;
}

static inline unsigned dither2(int level, int x, int y)
{
	static const uint8_t bayer[4] = { 0, 2, 3, 1 };
	return (level + bayer[(x & 1) | ((y & 1) << 1)]) >> 2;
}

/* VB native graphics: per column, (pixels, mask) uint32 pairs of 16 rows */
/* while set (by ST_Drawer), 2-bit objects and EraseBlock go into the status
   bar world's characters, which persist across flips, not the framebuffers */
int vb_sbar_chr;
static int sbar_ready, sbar_h;
static void vb_sbar_obj(jagobj_t *jo, int x, int y, int src_x, int src_y, int src_w, int src_h);

static void vb_draw_vbobj(jagobj_t *jo, int x, int y, int src_x, int src_y, int src_w, int src_h)
{
	int width = BIGSHORT(jo->width), height = BIGSHORT(jo->height);
	int nw = BIGSHORT(jo->index);
	const uint32_t *src;
	uint32_t rowmask_lo, rowmask_hi;
	int i;

	if (src_w <= 0) src_w = width;
	if (src_h <= 0) src_h = height;
	if (src_x < 0) { src_w += src_x; x -= src_x; src_x = 0; }
	if (src_x + src_w > width) src_w = width - src_x;
	if (src_y + src_h > height) src_h = height - src_y;
	if (src_w <= 0 || src_h <= 0)
		return;
	if (vb_sbar_chr && sbar_ready == 1) {
		vb_sbar_obj(jo, x, y, src_x, src_y, src_w, src_h);
		return;
	}

	vb_wait_back();
	x += VB_UI_XOFS;
	/* rows src_y..src_y+src_h-1 of the object end up at screen y.. */
	y -= src_y;
	src = (const uint32_t *)jo->data + src_x * nw * 2;
	(void)rowmask_lo; (void)rowmask_hi;

	for (i = 0; i < src_w; i++, src += nw * 2) {
		int sx = x + src_x + i - src_x;
		uint32_t *dl, *dr;
		int k, s, w0;
		if (sx < 0 || sx >= VB_SCREEN_W)
			continue;
		dl = (uint32_t *)(vb_back_l + sx * 64);
		dr = (uint32_t *)(vb_back_r + sx * 64);
		for (k = 0; k < nw; k++) {
			int r0 = k * 16;                 /* first object row of this word */
			uint32_t v = src[k*2], m = src[k*2+1];
			int sy = y + r0;
			/* clip to the requested source rows */
			if (r0 + 16 <= src_y || r0 >= src_y + src_h)
				continue;
			if (r0 < src_y) { uint32_t c = ~0u << ((src_y - r0) * 2); v &= c; m &= c; }
			if (r0 + 16 > src_y + src_h) { int n = src_y + src_h - r0; uint32_t c = n >= 16 ? ~0u : ((1u << (n * 2)) - 1); v &= c; m &= c; }
			if (!m)
				continue;
			if (sy < 0) {
				if (sy <= -16) continue;
				v >>= (-sy) * 2; m >>= (-sy) * 2; sy = 0;
			}
			w0 = sy >> 4;
			s = (sy & 15) * 2;
			if (w0 < 14) {
				uint32_t mm = m << s;
				uint32_t a = (dl[w0] & ~mm) | (v << s);
				dl[w0] = a; dr[w0] = a;
			}
			if (s && w0 + 1 < 14) {
				uint32_t mm = m >> (32 - s);
				uint32_t a = (dl[w0+1] & ~mm) | (v >> (32 - s));
				dl[w0+1] = a; dr[w0+1] = a;
			}
		}
	}
}

/* a picture without a mask (depth 4) at x (320-wide coordinates) and y (a
   multiple of 16), into the left (eyes & 1) and right (eyes & 2) eye: the
   start-up screens */
ATTR_LATE_CODE void I_DrawPicEyes(jagobj_t *jo, int x, int y, int eyes)
{
	const int width = BIGSHORT(jo->width), nw = BIGSHORT(jo->index);
	const uint32_t *src = (const uint32_t *)jo->data;
	const int w0 = y / 16;
	int i, k;

	vb_wait_back();
	x += VB_UI_XOFS;
	for (i = 0; i < width; i++, x++, src += nw) {
		if (x < 0 || x >= VB_SCREEN_W)
			continue;
		for (k = 0; k < nw && w0 + k < VB_SCREEN_H / 16; k++) {
			if (eyes & 1)
				((uint32_t *)(vb_back_l + x * 64))[w0 + k] = src[k];
			if (eyes & 2)
				((uint32_t *)(vb_back_r + x * 64))[w0 + k] = src[k];
		}
	}
}

/* the same through DrawJagobj: from the top of the screen, both eyes */
static ATTR_LATE_CODE void vb_draw_vbpic(jagobj_t *jo, int x)
{
	const int width = BIGSHORT(jo->width), nw = BIGSHORT(jo->index);
	const int n = nw < VB_SCREEN_H / 16 ? nw : VB_SCREEN_H / 16;
	const uint32_t *src = (const uint32_t *)jo->data;
	int i, k;

	vb_wait_back();
	x += VB_UI_XOFS;
	for (i = 0; i < width; i++, x++, src += nw) {
		uint32_t *dl, *dr;
		if (x < 0 || x >= VB_SCREEN_W)
			continue;
		dl = (uint32_t *)(vb_back_l + x * 64);
		dr = (uint32_t *)(vb_back_r + x * 64);
		for (k = 0; k + 1 < n; k += 2) {
			dl[k] = src[k]; dl[k + 1] = src[k + 1];
			dr[k] = src[k]; dr[k + 1] = src[k + 1];
		}
		if (k < n) {
			dl[k] = src[k];
			dr[k] = src[k];
		}
	}
}

void DrawJagobj2(jagobj_t *jo, int x, int y, int src_x, int src_y, int src_w, int src_h, pixel_t *fb)
{
	int width = BIGSHORT(jo->width), height = BIGSHORT(jo->height);
	int depth = BIGSHORT(jo->depth);
	const uint8_t *src;
	int i, j;

	if (depth == 4) {
		vb_draw_vbpic(jo, x);
		return;
	}
	if (depth == 2) {
		vb_draw_vbobj(jo, x, y, src_x, src_y, src_w, src_h);
		return;
	}
	if (depth != 3)
		return;
	if (src_w <= 0) src_w = width;
	if (src_h <= 0) src_h = height;
	if (src_x + src_w > width) src_w = width - src_x;
	if (src_y + src_h > height) src_h = height - src_y;

	vb_wait_back();
	x += VB_UI_XOFS;
	src = jo->data + src_y * width + src_x;

	for (j = 0; j < src_h; j++, src += width) {
		int sy = y + j;
		if (sy < 0 || sy >= VB_SCREEN_H)
			continue;
		for (i = 0; i < src_w; i++) {
			int sx = x + i;
			unsigned p = src[i];
			if (!p || sx < 0 || sx >= VB_SCREEN_W)
				continue;
			pset(sx, sy, dither2(vb_lum[p], sx, sy));
		}
	}
}

void DrawJagobj(jagobj_t *jo, int x, int y)
{
	DrawJagobj2(jo, x, y, 0, 0, 0, 0, NULL);
}

void DrawJagobjLump(int lumpnum, int x, int y, int *ow, int *oh)
{
	jagobj_t *jo;
	int packed;
	if (lumpnum < 0)
		return;
	/* a packed picture is unpacked into the zone while it is drawn (not
	   W_POINTLUMPNUM's temporary buffer: that is the back buffer) */
	packed = W_IsCompressed(lumpnum);
	jo = packed ? W_CacheLumpNum(lumpnum, PU_STATIC) : (jagobj_t *)W_POINTLUMPNUM(lumpnum);
	if (ow) *ow = BIGSHORT(jo->width);
	if (oh) *oh = BIGSHORT(jo->height);
	DrawJagobj(jo, x, y);
	if (packed)
		Z_Free(jo);
}

/* a sprite at twice its size, as the 32X shows it (the finale's cast):
   its origin at (x, y) in 32X screen coordinates, its 16 grey levels
   dithered at full light; flags: 1 flipped, 2 a shadow (the spectre: every
   other pixel) */
ATTR_LATE_CODE void I_DrawCastSprite(int lump, int x, int y, int flags)
{
	int flip = flags & 1, shadow = flags & 2;
	const uint8_t *h = W_POINTLUMPNUM(lump);
	const uint8_t *pix = R_CheckSpritePixels(lump);
	int sh = (BIGSHORT(plengths[lump - firstsprite]) & 0x8000) ? 4 : 0;
	int w = (int16_t)(h[0] << 8 | h[1]);
	int left = (int16_t)(h[2] << 8 | h[3]), top = (int16_t)(h[4] << 8 | h[5]);
	int c, i, j;

	vb_wait_back();
	x += VB_UI_XOFS;
	for (c = 0; c < w; c++) {
		int sx = flip ? x + 2 * (left - 1 - c) : x + 2 * (c - left);
		/* the column's entry: first post, then its pixels or the rest's place */
		const uint8_t *e = h + 6 + 4 * c, *post = e;
		const uint8_t *p = pix + (e[2] | e[3] << 8);
		if (e[0] == 0xff)
			continue;
		if (!(e[1] & 0x80)) {
			const uint8_t *rest = h + (e[2] | e[3] << 8);
			p = pix + (rest[0] | rest[1] << 8);
			e = rest;           /* the further posts follow the pixel offset */
		}
		for (;;) {
			int td = post[0], len = post[1];
			int q;
			for (q = 0; q <= (len & 0x7f); q++) {
				int sy = y + 2 * (td + q - top), g = ((p[q] >> sh) & 15) * 12 / 15;
				for (i = 0; i < 2; i++)
					for (j = 0; j < 2; j++)
						if (sx + i >= 0 && sx + i < VB_SCREEN_W && sy + j >= 0 && sy + j < VB_SCREEN_H
						 && !(shadow && ((sx + i + sy + j) & 1)))
							pset(sx + i, sy + j, dither2(g, sx + i, sy + j));
			}
			if (len & 0x80)
				break;
			p += (len & 0x7f) + 1;
			post = e += 2;
		}
	}
}

void DrawFillRect(int x, int y, int w, int h, int c)
{
	int i, j;
	vb_wait_back();
	x += VB_UI_XOFS;
	for (j = y; j < y + h; j++)
		for (i = x; i < x + w; i++)
			if (i >= 0 && i < VB_SCREEN_W && j >= 0 && j < VB_SCREEN_H)
				pset(i, j, dither2(vb_lum[c & 255], i, j));
}

static void vb_sbar_erase(int x, int y, int w, int h);
void EraseBlock(int x, int y, int width, int height)
{
	/* the framebuffers need none: every flip clears them */
	if (vb_sbar_chr && sbar_ready == 1)
		vb_sbar_erase(x, y, width, height);
}
void DrawTiledBackground2(int flat) { }
void DrawTiledBackground(void) { }

/* status bar background: a VIP world (BGMap segment 0, chars in CHR block 2),
   drawn by the VIP while it clears the new back buffer at each flip */
#define SBAR_CHR0   1024                 /* first char of CHR block 2 */
#define SBAR_MAPROW 8                    /* rows 0-7 of BGMap 0 hold SPTR globals */
/* once, at start-up (ST_Init): the bar's picture into the characters */
ATTR_LATE_CODE void I_InitSbar(jagobj_t *jo)
{
	int w, h, nw, cx, cy;
	const uint32_t *src;
	volatile uint16_t *chr = (volatile uint16_t *)(VB_VRAM_PTR + VB_CHR2);
	volatile uint16_t *bg = (volatile uint16_t *)(VB_VRAM_PTR + VB_CHR3);
	volatile uint16_t *map = (volatile uint16_t *)(VB_VRAM_PTR + VB_BGMAP) + SBAR_MAPROW * 64;

	sbar_ready = -1;
	if (BIGSHORT(jo->depth) != 2) return;
	w = BIGSHORT(jo->width); h = BIGSHORT(jo->height); nw = BIGSHORT(jo->index);
	if (w > 320 || h > 40) return;
	src = (const uint32_t *)jo->data;
	/* chars are row major: 8 rows of 16 bits, pixel x at bits 2x */
	for (cy = 0; cy < (h + 7) / 8; cy++) {
		for (cx = 0; cx < (w + 7) / 8; cx++) {
			int n = cy * 40 + cx, r, i;
			for (r = 0; r < 8; r++) {
				int y = cy * 8 + r;
				uint16_t row = 0;
				for (i = 0; i < 8; i++) {
					int x = cx * 8 + i;
					if (x < w && y < h) {
						uint32_t v = src[x * nw * 2 + (y >> 4) * 2];
						row |= ((v >> ((y & 15) * 2)) & 3) << (i * 2);
					}
				}
				chr[n * 8 + r] = row;
				bg[n * 8 + r] = row;    /* the bare bar, for EraseBlock */
			}
			map[cy * 64 + cx] = SBAR_CHR0 + n;
		}
	}
	sbar_h = h;
	sbar_ready = 1;
	{ extern void ST_VBInvalidate(void); ST_VBInvalidate(); }
}

/* the bar's characters are row major: 8 rows of 16 bits, pixel x at bits
   2x; (x, y) from the bar's top left in 320-wide units */
#define SBAR_ROW(chr, x, y) ((chr) + (((y) >> 3) * 40 + ((x) >> 3)) * 8 + ((y) & 7))

/* EraseBlock: the bar's own picture back (y from the bar's top), a row of a
   character at a time from the bare copy in CHR block 3 */
static void vb_sbar_erase(int x, int y, int w, int h)
{
	volatile uint16_t *chr = (volatile uint16_t *)(VB_VRAM_PTR + VB_CHR2);
	volatile uint16_t *bg = (volatile uint16_t *)(VB_VRAM_PTR + VB_CHR3);
	int cx, j;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > 320) w = 320 - x;
	if (y + h > sbar_h) h = sbar_h - y;
	if (w <= 0 || h <= 0)
		return;
	for (cx = x >> 3; cx <= (x + w - 1) >> 3; cx++) {
		const int lo = x > cx * 8 ? x - cx * 8 : 0;
		const int hi = x + w - 1 < cx * 8 + 7 ? x + w - 1 - cx * 8 : 7;
		const unsigned m = ((1u << (2 * hi + 2)) - 1) & ~((1u << (2 * lo)) - 1);
		for (j = y; j < y + h; j++) {
			volatile uint16_t *r = SBAR_ROW(chr, cx * 8, j);
			*r = (*r & ~m) | (*SBAR_ROW(bg, cx * 8, j) & m);
		}
	}
}

/* a 2-bit object over the bar; y is a screen row (the bar starts at 224 - its
   height). A character column at a time: its pixels are gathered into rows
   of 8 (value and mask), then each row goes into the character with one
   read and write */
static void vb_sbar_obj(jagobj_t *jo, int x, int y, int src_x, int src_y, int src_w, int src_h)
{
	volatile uint16_t *chr = (volatile uint16_t *)(VB_VRAM_PTR + VB_CHR2);
	const int nw = BIGSHORT(jo->index);
	const uint32_t *src = (const uint32_t *)jo->data;
	const int base = y - (224 - sbar_h) - src_y;    /* bar row of source row j: base + j */
	int j0 = src_y, j1 = src_y + src_h, bx0 = x, bx1 = x + src_w, cx;
	uint16_t v[40], m[40];

	if (j0 < -base) j0 = -base;
	if (j1 > sbar_h - base) j1 = sbar_h - base;
	if (bx0 < 0) bx0 = 0;
	if (bx1 > 320) bx1 = 320;
	if (j1 <= j0 || bx1 <= bx0)
		return;
	for (cx = bx0 >> 3; cx <= (bx1 - 1) >> 3; cx++) {
		const int xa = bx0 > cx * 8 ? bx0 : cx * 8;
		const int xb = bx1 < cx * 8 + 8 ? bx1 : cx * 8 + 8;
		int bx, r;
		for (r = 0; r < j1 - j0; r++)
			v[r] = m[r] = 0;
		for (bx = xa; bx < xb; bx++) {
			const uint32_t *c = src + (src_x + bx - x) * nw * 2;
			const int s = (bx & 7) * 2;
			int j = j0;
			r = 0;
			while (j < j1) {
				/* the rest of this 16-row word */
				int k = 16 - (j & 15);
				uint32_t cv = c[(j >> 4) * 2] >> ((j & 15) * 2);
				uint32_t cm = c[(j >> 4) * 2 + 1] >> ((j & 15) * 2);
				if (k > j1 - j)
					k = j1 - j;
				j += k;
				do {
					if (cm & 3) {
						m[r] |= 3 << s;
						v[r] |= (cv & 3) << s;
					}
					cv >>= 2; cm >>= 2; r++;
				} while (--k);
			}
		}
		for (r = 0; r < j1 - j0; r++)
			if (m[r]) {
				volatile uint16_t *row = SBAR_ROW(chr, cx * 8, base + j0 + r);
				*row = (*row & ~m[r]) | v[r];
			}
	}
}

static void vb_sbar_world(int on)
{
	volatile uint16_t *w31 = (volatile uint16_t *)(VB_VRAM_PTR + VB_WORLD + 31 * 32);
	volatile uint16_t *w30 = (volatile uint16_t *)(VB_VRAM_PTR + VB_WORLD + 30 * 32);
	if (!on || sbar_ready != 1) {
		w31[0] = 0x0040;    /* END */
		return;
	}
	w31[1] = VB_UI_XOFS;    /* GX */
	w31[2] = 0;             /* GP */
	w31[3] = 224 - sbar_h;  /* GY */
	w31[4] = 0;             /* MX */
	w31[5] = 0;             /* MP */
	w31[6] = SBAR_MAPROW * 8; /* MY */
	w31[7] = 320 - 1;       /* W */
	w31[8] = sbar_h - 1;    /* H */
	w30[0] = 0x0040;        /* END */
	w31[0] = 0xC000;        /* LON | RON, normal mode, BGMap 0 */
}

/* the status bar can be drawn into its characters (see vb_sbar_chr) */
int I_VBSbarChr(void) { return sbar_ready == 1; }

void I_DrawSbar(void)
{
	sbar_world = 1;
}

/* ------------------------------------------------------------------------ */
/* 8x8 font: characters 32-95 (lowercase is drawn as uppercase) */

#include "font8.h"

int I_Print8Len(const char *string)
{
	int c, len = 0, ckey = 0;
	while ((c = *string++)) {
		if (ckey) { ckey--; continue; }
		if (c == '^') { ckey = 2; continue; }
		len++;
	}
	return len;
}

static void I_Print8_(int x, int y, const char *string);
void I_Print8(int x, int y, const char *string)
{
	if (vb_flips < 2) {
		/* early boot messages: put them on every buffer so they're seen */
		uint8_t *sl = vb_back_l, *sr = vb_back_r;
		int i;
		for (i = 0; i < 2; i++) {
			vb_back_l = VB_VRAM_PTR + (i ? VB_FB_L1 : VB_FB_L0);
			vb_back_r = VB_VRAM_PTR + (i ? VB_FB_R1 : VB_FB_R0);
			I_Print8_(x, y, string);
		}
		vb_back_l = sl; vb_back_r = sr;
		return;
	}
	vb_wait_back();
	I_Print8_(x, y, string);
}

static void I_Print8_(int x, int y, const char *string)
{
	int c, ckey = 0;
	int px = x * 8, py = y * 8;

	if (py > 224 - 8)
		return;
	px += VB_UI_XOFS;
	while ((c = *string++) && px < VB_SCREEN_W - 8) {
		const uint8_t *s;
		int i, j;
		if (ckey) { ckey--; continue; }
		if (c == '^') { ckey = 2; continue; }
		if (c >= 'a' && c <= 'z') c -= 32;
		if (c < 32 || c >= 96) { px += 8; continue; }
		s = font8 + ((c - 32) << 3);
		/* a cell's column is one halfword (8 rows, 2 bits each); row 7 is kept */
		for (i = 0; i < 8; i++) {
			const int ofs = (px + i) * 64 + (py >> 2);
			unsigned m = *(uint16_t *)(vb_back_l + ofs) & 0xc000;
			for (j = 0; j < 7; j++)
				if (s[j] & (0x80 >> i))
					m |= 3u << (2 * j);
			*(uint16_t *)(vb_back_l + ofs) = m;
			*(uint16_t *)(vb_back_r + ofs) = m;
		}
		px += 8;
	}
}

/* ------------------------------------------------------------------------ */
/* Screen melt. The VIP has two framebuffer pairs and clears one of them at
   every flip, so the old and the new screen can't both be kept while a
   third picture is put together. Instead the melt works in the pair that
   is on display, which holds the old screen, and takes the new screen from
   the back pair, where the new loop's first frame is drawn but not shown.
   The VIP's drawing stays off meanwhile: no flip and no clear. When the
   melt is done the displayed pair equals the back pair, so the flip that
   follows shows no change.

   Reading VIP memory is slow (moving every column down in place takes
   more than a display frame), so the old screen's columns are first copied
   to WRAM as far as the 3D view's buffers, idle now, have room: the left
   eye's and most of the right eye's. Those are written from the copy, the
   others move in place. The view's image has to come back afterwards (the
   view behind the menu is not drawn anew every frame): it waits in the
   renderer's scratch area in VIP memory. */

#define MELT_STRIP  2                           /* screen columns that move together */
#define MELT_STRIPS (VB_SCREEN_W / MELT_STRIP)
#define MELT_SPEED  6                           /* rows per display frame: a screen in 0.75 s */
#define MELT_DELAY  21                          /* a strip starts up to this many frames late */
#define MELT_WORDS  (VB_SCREEN_H / 16)          /* a column: 14 words of 16 rows, row 0 in the low bits */

/* before the new loop sets up: the old loop's last frame is drawn but not
   shown. Show it, with the status bar world off for the buffer the VIP
   clears now: the new screen is drawn on black (the frame that goes on
   display has its bar already) */
ATTR_LATE_CODE void I_MeltStart(void)
{
	if (vb_back_ready) {
		sbar_world = 0;
		vb_flip();
	}
	vb_wait_back();
}

/* after a loop's set-up: its first frame starts on black. Level set-up
   uses the back buffer as scratch memory (I_TempBuffer), and what the
   frame doesn't cover (beside the status bar) would stay on screen */
ATTR_LATE_CODE void I_ClearBackBuffer(void)
{
	uint32_t *l, *r;
	int i;

	vb_wait_back();
	l = (uint32_t *)vb_back_l;
	r = (uint32_t *)vb_back_r;
	for (i = 0; i < VB_FB_SIZE / 4; i++)
		l[i] = r[i] = 0;
}

/* the status bar into the back buffer, as the VIP draws it from the next
   flip on */
static ATTR_LATE_CODE void vb_sbar_soft(void)
{
	const uint16_t *chr = (const uint16_t *)(VB_VRAM_PTR + VB_CHR2);
	int x, y;

	for (y = 0; y < sbar_h; y++)
		for (x = 0; x < 320; x++)
			pset(x + VB_UI_XOFS, VB_SCREEN_H - sbar_h + y, (*SBAR_ROW(chr, x, y) >> ((x & 7) * 2)) & 3);
}

/* The loops over a column's words are unrolled, and a strip's two columns
   go through them together: a taken branch costs as much as five other
   instructions, and the loads and the branch are most of a word's time.
   The switch enters at the first word below the boundary and runs to the
   bottom word (o: a word's place from the column's end). These are
   functions of their own, so that their few values stay in registers, and
   melt_strips stands between the two it calls: either pair is within the
   instruction cache's 1 KB. */
#ifdef VBHOST
#define MELT_CODE(name)
#else
#define MELT_CODE(name) __attribute__((section(".latetext." #name), noinline))   /* vb.ld keeps their order */
#endif
#define MELT_UNROLL(n, X) switch (n) { \
	case 13: X(-13); case 12: X(-12); case 11: X(-11); case 10: X(-10); case 9: X(-9); \
	case 8: X(-8); case 7: X(-7); case 6: X(-6); case 5: X(-5); case 4: X(-4); \
	case 3: X(-3); case 2: X(-2); case 1: X(-1); default: break; }

/* From the copy s of the strip's old columns: the old picture from row ny
   down */
static MELT_CODE(melt1) void melt_strip_copied(uint32_t *f, const uint32_t *s, const uint32_t *e, int oyny)
{
	const int oy = oyny & 255, ny = oyny >> 8;
	const int kb = ny >> 4, m = (ny & 15) * 2, rr = 32 - m, n = MELT_WORDS - 1 - kb;
	int k = oy >> 4;

	if (kb < MELT_WORDS) {
		uint32_t *const pe = f + MELT_WORDS;
		const uint32_t *const se = s + n + 1;
		if (m) {
			const uint32_t lom = ~(~0u << m);
			uint32_t pa = s[0], pb = s[MELT_WORDS];
			f[kb] = (pa << m) | (e[kb] & lom);
			f[kb + 16] = (pb << m) | (e[kb + 16] & lom);
#define X(o) do { const uint32_t ca = se[o], cb = se[(o) + MELT_WORDS]; \
	pe[o] = (ca << m) | (pa >> rr); pe[(o) + 16] = (cb << m) | (pb >> rr); pa = ca; pb = cb; } while (0)
			MELT_UNROLL(n, X)
#undef X
		} else {
			/* the boundary on a word's edge: rare, a plain loop */
			int o;
			for (o = -n - 1; o < 0; o++) {
				pe[o] = se[o];
				pe[o + 16] = se[o + MELT_WORDS];
			}
		}
	}
	for (; k < kb; k++) {
		f[k] = e[k];
		f[k + 16] = e[k + 16];
	}
}

static void melt_strip(uint32_t *f, const uint32_t *e, int oyny);

/* n strips from f on: y and ny are their old and new rows; s is the copy
   of their old columns, or NULL for strips that move in place */
static MELT_CODE(melt2) void melt_strips(uint32_t *f, const uint32_t *e, const uint32_t *s, const short *y, const short *ny, int n)
{
	for (; n > 0; n--, y++, ny++, f += MELT_STRIP * 16, e += MELT_STRIP * 16) {
		const int to = *ny;
		int oy = *y;
		if (oy < 0)
			oy = 0;
		if (to > oy) {
			if (s)
				melt_strip_copied(f, s, e, oy | (to << 8));
			else
				melt_strip(f, e, oy | (to << 8));
		}
		if (s)
			s += MELT_STRIP * MELT_WORDS;
	}
}

/* In place: the strip at f, whose old picture starts at row oy, moves down
   to start at row ny (0 < ny - oy < 16); the rows above ny are the new
   picture's (oyny: oy | ny << 8) */
static MELT_CODE(melt3) void melt_strip(uint32_t *f, const uint32_t *e, int oyny)
{
	const int oy = oyny & 255, ny = oyny >> 8;
	const int r = (ny - oy) * 2, rr = 32 - r, kb = ny >> 4, m = (ny & 15) * 2;
	int k = oy >> 4;

	if (kb < MELT_WORDS) {
		uint32_t *const pe = f + MELT_WORDS;
		uint32_t pa = f[kb], pb = f[kb + 16];   /* the words above, as they were */
		uint32_t va = pa << r, vb = pb << r;
		if (kb) {
			va |= f[kb - 1] >> rr;
			vb |= f[kb - 1 + 16] >> rr;
		}
		if (m) {
			const uint32_t lom = ~(~0u << m);
			va = (va & ~lom) | (e[kb] & lom);
			vb = (vb & ~lom) | (e[kb + 16] & lom);
		}
		f[kb] = va;
		f[kb + 16] = vb;
#define X(o) do { const uint32_t ca = pe[o], cb = pe[(o) + 16]; \
	pe[o] = (ca << r) | (pa >> rr); pe[(o) + 16] = (cb << r) | (pb >> rr); pa = ca; pb = cb; } while (0)
		MELT_UNROLL(MELT_WORDS - 1 - kb, X)
#undef X
	}
	for (; k < kb; k++) {
		f[k] = e[k];
		f[k + 16] = e[k + 16];
	}
}

ATTR_LATE_CODE void I_Melt(void)
{
	short y[MELT_STRIPS], ny[MELT_STRIPS];      /* the row the old picture starts at; < 0: not moving yet */
	uint32_t *front[2], *copy[2];
	const uint32_t *back[2];
	int ncopy[2];                               /* strips copied to copy[0], to both */
	unsigned seed = vb_hal_frt() * 2 + 1, g;
	int i, done;

	vb_wait_back();
	if (sbar_world && sbar_ready == 1)
		vb_sbar_soft();
	front[0] = (uint32_t *)(VB_VRAM_PTR + (vb_hal_front() ? VB_FB_L1 : VB_FB_L0));
	front[1] = (uint32_t *)(VB_VRAM_PTR + (vb_hal_front() ? VB_FB_R1 : VB_FB_R0));
	back[0] = (const uint32_t *)vb_back_l;
	back[1] = (const uint32_t *)vb_back_r;

	/* the old screen's strips, left eye first, into the view's image and
	   the free part of the renderer's work buffer */
	_Static_assert(sizeof(vb_img_) <= VB_SCRATCH_SIZE, "the view image doesn't fit the scratch area");
	D_memcpy((void *)VB_SCRATCH, vb_img_, sizeof(vb_img_));
	copy[0] = vb_img_;
	copy[1] = (uint32_t *)I_WorkBuffer();
	ncopy[0] = sizeof(vb_img_) / (MELT_STRIP * MELT_WORDS * 4);
	ncopy[1] = ncopy[0] + I_WorkBufferFree() / (MELT_STRIP * MELT_WORDS * 4);
	if (ncopy[0] > MELT_STRIPS)
		ncopy[0] = MELT_STRIPS;
	if (ncopy[1] > 2 * MELT_STRIPS)
		ncopy[1] = 2 * MELT_STRIPS;
#ifdef VBHOST
	if (getenv("MELTNOCOPY"))               /* test: every strip in place */
		ncopy[0] = ncopy[1] = 0;
#endif
	for (i = 0; i < ncopy[1] * MELT_STRIP; i++) {
		const uint32_t *f = front[i >= VB_SCREEN_W] + (i % VB_SCREEN_W) * 16;
		uint32_t *s = i < ncopy[0] * MELT_STRIP ? copy[0] + i * MELT_WORDS
			: copy[1] + (i - ncopy[0] * MELT_STRIP) * MELT_WORDS;
		int k;
		for (k = 0; k < MELT_WORDS; k++)
			s[k] = f[k];
	}

	/* neighbouring strips start at most a frame apart, as in Doom's melt */
	for (i = 0; i < MELT_STRIPS; i++) {
		int v;
		seed = seed * 1103515245u + 12345u;
		v = i ? y[i - 1] + (int)((seed >> 16) % 3) - 1 : -(int)((seed >> 16) % (MELT_DELAY + 1));
		y[i] = v > 0 ? 0 : v < -MELT_DELAY ? -MELT_DELAY : v;
	}

	g = vb_hal_frames();
	do {
		unsigned n;
		int from;
		/* from the start of a display frame: the left screen is lit first,
		   and its strips are done before the display gets to them */
		while ((n = vb_hal_frames() - g) == 0)
			;
		g += n;
		if (n > 2)
			n = 2;
		done = 1;
		for (i = 0; i < MELT_STRIPS; i++) {
			int v = y[i];
			unsigned t;
			for (t = 0; t < n; t++) {
				if (v < 0)
					v++;
				else if (v < VB_SCREEN_H) {
					v += v < MELT_SPEED ? v + 1 : MELT_SPEED;
					if (v > VB_SCREEN_H)
						v = VB_SCREEN_H;
				}
			}
			ny[i] = v;
			if (v < VB_SCREEN_H)
				done = 0;
		}
		/* the strips of both eyes in a row, 0 to 2 * MELT_STRIPS: those with
		   a copy in copy[0], those in copy[1], those without */
		for (from = 0; from < 2 * MELT_STRIPS; ) {
			const int eye = from >= MELT_STRIPS, i0 = from - eye * MELT_STRIPS;
			const uint32_t *s = from < ncopy[0] ? copy[0] + from * MELT_STRIP * MELT_WORDS
				: from < ncopy[1] ? copy[1] + (from - ncopy[0]) * MELT_STRIP * MELT_WORDS : NULL;
			int to = from < ncopy[0] ? ncopy[0] : from < ncopy[1] ? ncopy[1] : 2 * MELT_STRIPS;
			if (to > (eye + 1) * MELT_STRIPS)
				to = (eye + 1) * MELT_STRIPS;
			melt_strips(front[eye] + i0 * MELT_STRIP * 16, back[eye] + i0 * MELT_STRIP * 16, s, y + i0, ny + i0, to - from);
			from = to;
		}
		for (i = 0; i < MELT_STRIPS; i++)
			y[i] = ny[i];
	} while (!done);
	D_memcpy(vb_img_, (void *)VB_SCRATCH, sizeof(vb_img_));
}

/* a screen column of the text: its 7 font rows in bits 1 to 7 */
static inline __attribute__((always_inline)) unsigned print8_column(const char *string, int len, int c)
{
	const uint8_t *s;
	unsigned g = 0;
	int ch, j;

	if (c < 0 || c >= len * 8)
		return 0;
	ch = string[c >> 3];
	if (ch >= 'a' && ch <= 'z') ch -= 32;
	if (ch < 32 || ch >= 96)
		return 0;
	s = font8 + ((ch - 32) << 3);
	for (j = 0; j < 7; j++)
		if (s[j] & (0x80 >> (c & 7)))
			g |= 2u << j;
	return g;
}

/* the 8x8 font with a black outline, for text on a picture; (x, y) in
   pixels of the 320-wide screen. A screen column at a time: the letters' 7
   rows and the outline's 2 are within 12 rows that start at a multiple of
   4, which are 3 bytes of the column */
ATTR_LATE_CODE void I_Print8Outline(int x, int y, const char *string)
{
	static const uint8_t spread[16] = { 0x00, 0x03, 0x0c, 0x0f, 0x30, 0x33, 0x3c, 0x3f,
		0xc0, 0xc3, 0xcc, 0xcf, 0xf0, 0xf3, 0xfc, 0xff };   /* a bit per row -> 2 bits */
	const int row0 = (y - 1) & ~3, sh = (y - 1 - row0) * 2;
	unsigned prev = 0, cur = 0, next;
	int len = 0, c;

	if (y < 1 || row0 + 12 > VB_SCREEN_H)
		return;
	while (string[len])
		len++;
	vb_wait_back();
	x += VB_UI_XOFS;
	for (c = -1; c <= len * 8; c++, prev = cur, cur = next) {
		const int sx = x + c;
		unsigned t, o, m, v;
		uint8_t *dl, *dr;

		next = print8_column(string, len, c + 1);
		t = prev | cur | next;
		if (!t || sx < 0 || sx >= VB_SCREEN_W)
			continue;
		o = t | (t << 1) | (t >> 1);         /* rows -1 to 7: black around every letter pixel */
		m = (spread[o & 15] | (spread[(o >> 4) & 15] << 8) | (spread[o >> 8] << 16)) << sh;
		dl = vb_back_l + sx * 64 + (row0 >> 2);
		dr = vb_back_r + sx * 64 + (row0 >> 2);
		v = dl[0] | (dl[1] << 8) | (dl[2] << 16);
		v = (v & ~m) | ((spread[cur & 15] | (spread[cur >> 4] << 8)) << sh);
		dl[0] = v; dl[1] = v >> 8; dl[2] = v >> 16;
		dr[0] = v; dr[1] = v >> 8; dr[2] = v >> 16;
	}
}

/* the text font (MSGFONT, mk32xvbwad.py's msg_font): the fill of each
   glyph, its black outline drawn around it. Lowercase is drawn as
   uppercase; a character the font lacks as a space */
#define MSG_SPACE 4                      /* columns a space adds */
static const uint8_t *msgfont;
static uint16_t msgofs[64];              /* a character's first column */

static ATTR_LATE_CODE int msg_char(int c, const uint16_t **cols)
{
	int i, o;
	if (!msgfont) {
		int l = W_CheckNumForName("MSGFONT");
		if (l < 0)
			return 0;
		msgfont = W_POINTLUMPNUM(l);
		for (i = o = 0; i < msgfont[1] && i < 64; i++) {
			msgofs[i] = o;
			o += msgfont[2 + i];
		}
	}
	if (c >= 'a' && c <= 'z')
		c -= 32;
	c -= msgfont[0];
	if (c < 0 || c >= msgfont[1] || c >= 64 || !msgfont[2 + c])
		return 0;
	*cols = (const uint16_t *)(msgfont + 2 + msgfont[1]) + msgofs[c];
	return msgfont[2 + c];
}

/* the columns a string takes, outline included */
ATTR_LATE_CODE int I_PrintMsgLen(const char *string)
{
	const uint16_t *cols;
	int c, w = 1;
	while ((c = *string++)) {
		int n = msg_char(c, &cols);
		w += n ? n + 1 : MSG_SPACE;
	}
	return w;
}

/* a string with its top-left outline pixel at (x, y), 320-wide screen
   pixels, both eyes. Its columns first (a blank one before the first
   glyph and after each, MSG_SPACE for a space), then a screen column at a
   time: the fill (2 bits a row, rows y+1 to y+7) and black wherever its own
   or a neighbouring column's fill is next to it (rows y to y+8, within the
   12 rows that start at y & ~3: 3 bytes of the column, a halfword and a
   byte where they start at a multiple of 8) */
#define MSG_MAXCOLS 320

ATTR_LATE_CODE void I_PrintMsg(int x, int y, const char *string)
{
	const int row0 = y & ~3, sh = (y - row0) * 2;
	uint16_t cols[MSG_MAXCOLS + 1];
	const uint16_t *g;
	unsigned mp = 0, mc, mn;
	int n = 1, c, i, k, sx;

	if (y < 0 || row0 + 12 > VB_SCREEN_H)
		return;
	cols[0] = 0;
	while ((c = *string++) && n < MSG_MAXCOLS - MSG_SPACE - 8) {
		k = msg_char(c, &g);
		if (!k) {
			for (i = 0; i < MSG_SPACE; i++)
				cols[n++] = 0;
			continue;
		}
		while (k--)
			cols[n++] = *g++;
		cols[n++] = 0;
	}
	cols[n] = 0;
	vb_wait_back();
	sx = x + VB_UI_XOFS;
	mc = 0;
	mn = (cols[0] | (cols[0] >> 1)) & 0x1555; mn |= mn << 1;
	for (i = 0; i < n; i++, sx++) {
		unsigned t, m, v, cur = cols[i];
		uint8_t *dl, *dr;
		mp = mc; mc = mn;
		mn = (cols[i + 1] | (cols[i + 1] >> 1)) & 0x1555; mn |= mn << 1;
		if (!(mp | mc | mn) || sx < 0 || sx >= VB_SCREEN_W)
			continue;
		t = (mp | mc | mn) << 2;
		m = (t | (t << 2) | (t >> 2)) << sh;     /* fill and outline */
		dl = vb_back_l + sx * 64 + (row0 >> 2);
		dr = vb_back_r + sx * 64 + (row0 >> 2);
		if (!((row0 >> 2) & 1)) {
			v = *(uint16_t *)dl | (dl[2] << 16);
			v = (v & ~m) | ((cur << 2) << sh);
			*(uint16_t *)dl = v; dl[2] = v >> 16;
			*(uint16_t *)dr = v; dr[2] = v >> 16;
		} else {
			v = dl[0] | (dl[1] << 8) | (dl[2] << 16);
			v = (v & ~m) | ((cur << 2) << sh);
			dl[0] = v; dl[1] = v >> 8; dl[2] = v >> 16;
			dr[0] = v; dr[1] = v >> 8; dr[2] = v >> 16;
		}
	}
}

/* automap lines (320x224 coordinates); the back buffer is already black */
void vb_am_line(int x0, int y0, int x1, int y1, int miny, int maxy, int color)
{
	int dx = x1 - x0, dy = y1 - y0;
	int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
	int err, e2, n;
	unsigned v = dither2(vb_lum[color & 255], 0, 0);
	if (v == 0) v = 1;
	vb_wait_back();
	dx = dx < 0 ? -dx : dx;
	dy = dy < 0 ? -dy : dy;
	err = dx - dy;
	for (n = 0; n < 2000; n++) {
		if (x0 >= 0 && x0 < 320 && y0 >= miny && y0 <= maxy)
			pset(x0 + VB_UI_XOFS, y0, v);
		if (x0 == x1 && y0 == y1)
			break;
		e2 = err * 2;
		if (e2 > -dy) { err -= dy; x0 += sx; }
		if (e2 < dx) { err += dx; y0 += sy; }
	}
}

/* ------------------------------------------------------------------------ */
/* stereo warp */

#ifndef VB_STEREO_B
#define VB_STEREO_B   9     /* eye separation, map units */
#endif
#ifndef VB_STEREO_ZC
#define VB_STEREO_ZC  128   /* convergence (screen plane) distance, map units */
#endif
#ifndef VB_MAX_POP
#define VB_MAX_POP    16    /* nearest walls/sprites: at most this far in front of the
                               screen plane; none with Depth clamp on, so the weapon
                               and status bar at screen depth are never behind what
                               they cover */
#endif
int vb_dmax = 62;

void I_StereoSetup(int stereo, fixed_t stretch_, int centerx, int vpwidth)
{
	const int64_t bf = (int64_t)VB_STEREO_B * (vpwidth * vb_colw / 2);
	if (!stereo) {
		vb_kw = vb_ks = 0; vb_kp = 0; vb_conv = 0;
		return;
	}
	vb_kw = (fixed_t)((bf << 32) / ((int64_t)stretch_ * centerx));
	vb_ks = (fixed_t)((bf << 16) / centerx);
	vb_kp = (uint32_t)(bf << 16);
	vb_conv = (int)(bf / VB_STEREO_ZC);
	vb_dmax = vb_conv + (vb_depthclamp ? 0 : VB_MAX_POP);
	if (vb_dmax > 62)
		vb_dmax = 62;
}

/* a pair at column p lands at t = p - d + conv (d <= 62, conv <= 13), straight
   in the right eye; positions no pair landed on are kept as sorted [a, b)
   ranges. b is always a landed position (or past the row), which is what
   fills the range */
#define WARP_PADL 64
typedef struct { int16_t a, b; } warp_gap_t;
#define WARP_MAXGAPS (VB_SCREEN_W / 2 + 4)
static warp_gap_t warp_gaps[WARP_MAXGAPS];
static int warp_ng, warp_me;   /* gap count; everything from warp_me on is unlanded */
#ifdef VBHOST
#define VB_WARP_C 1
#else
#define VB_WARP_C 0
#endif

/* a pair landed at s, left of the frontier: take [s, s+2) out of the gaps */
WRAMCODE(warp_cover_back) static void warp_cover_back(int s)
{
	int i;
	if (s + 2 > warp_me)
		warp_me = s + 2;
	for (i = warp_ng - 1; i >= 0; i--) {
		warp_gap_t *g = &warp_gaps[i];
		if (g->b <= s)
			break;
		if (g->a >= s + 2 || g->a >= g->b)
			continue;
		if (g->a >= s) {
			if (g->b <= s + 2) g->b = g->a;    /* all of it */
			else g->a = s + 2;                 /* its left end */
		} else if (g->b <= s + 2) {
			g->b = s;                          /* its right end */
		} else if (warp_ng < WARP_MAXGAPS) {   /* the middle: split it */
			int j;
			for (j = warp_ng; j > i + 1; j--)
				warp_gaps[j] = warp_gaps[j - 1];
			warp_gaps[i + 1].a = s + 2;
			warp_gaps[i + 1].b = g->b;
			g->b = s;
			warp_ng++;
		}
	}
}

/* vb_img -> the left eye as it is and the right eye warped, a word (8
   rendered rows of one screen column) at a time, into the display memory
   of both. Each pair of screen columns moves left by its disparity, then
   right by the convergence shift. Going left to right, nearer pixels land
   last and win. Holes are filled from the right, which is where the
   uncovered background is. */
WRAMCODE(vb_stereo_warp) static void vb_stereo_warp(void)
{
	const int w = viewportWidth * vb_colw;
	const int nw = viewportHeight >> 3;
	const uint32_t *lb = vb_img_;
	uint32_t *lv, *rb;
	int b;
#define IW (IMG_STRIDE / 4)

	ENSURE_BACK();
	lv = (uint32_t *)(vb_back_l + view_x0 * 64 + (view_y0 >> 2));
	rb = (uint32_t *)(vb_back_r + view_x0 * 64 + (view_y0 >> 2));

	if (!vb_kp) {
		int x;
		for (x = 0; x < w; x++) {
			const uint32_t *s = lb + x * IW;
			uint32_t *l = lv + x * 16, *d = rb + x * 16;
			for (b = 0; b < nw; b++)
				l[b] = d[b] = s[b];
		}
		return;
	}

	for (b = 0; b < nw; b++) {
		const uint32_t *lp = lb + b;
		uint32_t *lvp = lv + b;
		uint32_t *rp = rb + b;
		/* disparities are 0..63, so the sign-extending byte loads need no mask */
		const int8_t *dp = (const int8_t *)vb_disp + b;
		const int conv = vb_conv;
		const int pt = w < 66 ? w : 66;
		int p, t, tmin = VB_SCREEN_W, sb = conv, me = -WARP_PADL, ng = 0;

		/* only the first columns can be the leftmost to land (d <= 62) */
#define WARP_PAIR(TRACK) do { \
			const int d = *dp; \
			const uint32_t c0 = lp[0], c1 = lp[IW]; \
			lvp[0] = c0; lvp[16] = c1; \
			dp += 12; lp += 2 * IW; lvp += 32; \
			{ \
				const int s = sb - d; \
				uint32_t *o = rp + s * 16; \
				if ((unsigned)s <= (unsigned)(w - 2)) { \
					o[0] = c0; o[16] = c1; \
				} else if (s == -1) { \
					o[16] = c1;             /* only its second column is in view */ \
				} else if (s == w - 1) { \
					o[0] = c0; \
				} \
				if (TRACK && s < tmin) tmin = s; \
				if (s >= me) { \
					if (s > me && ng < WARP_MAXGAPS) { \
						warp_gaps[ng].a = me; warp_gaps[ng].b = s; ng++; \
					} \
					me = s + 2; \
				} else { \
					warp_ng = ng; warp_me = me; \
					warp_cover_back(s); \
					ng = warp_ng; me = warp_me; \
				} \
			} \
			sb += 2; \
		} while (0)
		p = 0;
		if (VB_WARP_C) {
			for (; p < pt; p += 2)
				WARP_PAIR(1);
			if (tmin == VB_SCREEN_W)
				for (; p < w; p += 2)
					WARP_PAIR(1);
			else
				for (; p < w; p += 2)
					WARP_PAIR(0);
		} else if (p < w) {
#ifndef VBHOST
			/* the same steps in assembly. Only a landing that is new or
			   left of the frontier can be the leftmost, so tmin is kept
			   on those paths; a landing left of the frontier that may cut
			   into a hole goes back to C */
			warp_gap_t *gp = warp_gaps + ng;
			int lastb = ng ? warp_gaps[ng - 1].b : -0x8000;
			const int esb = w + conv;
			warp_gap_t *const gend = warp_gaps + WARP_MAXGAPS;
			const int wm2 = w - 2;
			for (;;) {
				int st, sl, d, c0, c1, a;
				__asm__ volatile (
				"1:	ld.b	0[%[dp]], %[d]\n"
				"	ld.w	0[%[lp]], %[c0]\n"
				"	ld.w	48[%[lp]], %[c1]\n"
				"	st.w	%[c0], 0[%[lv]]\n"
				"	st.w	%[c1], 64[%[lv]]\n"
				"	add	12, %[dp]\n"
				"	addi	96, %[lp], %[lp]\n"
				"	addi	128, %[lv], %[lv]\n"
				"	mov	%[sb], %[s]\n"
				"	sub	%[d], %[s]\n"
				"	mov	%[s], %[a]\n"
				"	shl	6, %[a]\n"
				"	add	%[rp], %[a]\n"
				"	cmp	%[wm2], %[s]\n"
				"	bh	9f\n"                  /* a column out of view */
				"	st.w	%[c0], 0[%[a]]\n"
				"	st.w	%[c1], 64[%[a]]\n"
				"10:	cmp	%[me], %[s]\n"
				"	bne	3f\n"
				"	add	2, %[me]\n"
				"2:	add	2, %[sb]\n"
				"	cmp	%[esb], %[sb]\n"
				"	blt	1b\n"
				"	mov	0, %[st]\n"
				"	br	8f\n"
				"3:	cmp	%[tmin], %[s]\n"
				"	bge	6f\n"
				"	mov	%[s], %[tmin]\n"
				"6:	cmp	%[me], %[s]\n"
				"	blt	4f\n"
				"	cmp	%[gend], %[gp]\n"
				"	bge	5f\n"
				"	st.h	%[me], 0[%[gp]]\n"
				"	st.h	%[s], 2[%[gp]]\n"
				"	add	4, %[gp]\n"
				"	mov	%[s], %[lastb]\n"
				"5:	mov	%[s], %[me]\n"
				"	add	2, %[me]\n"
				"	br	2b\n"
				"4:	cmp	%[lastb], %[s]\n"
				"	blt	7f\n"
				"	add	2, %[s]\n"
				"	cmp	%[me], %[s]\n"
				"	ble	2b\n"
				"	mov	%[s], %[me]\n"
				"	br	2b\n"
				"9:	cmp	-1, %[s]\n"
				"	bne	11f\n"
				"	st.w	%[c1], 64[%[a]]\n"     /* s = -1: its second column is in view */
				"	br	10b\n"
				"11:	mov	%[wm2], %[d]\n"
				"	add	1, %[d]\n"
				"	cmp	%[d], %[s]\n"
				"	bne	10b\n"
				"	st.w	%[c0], 0[%[a]]\n"      /* s = w - 1: its first column is */
				"	br	10b\n"
				"7:	mov	1, %[st]\n"
				"8:\n"
				: [dp] "+r" (dp), [lp] "+r" (lp), [lv] "+r" (lvp), [sb] "+r" (sb), [me] "+r" (me),
				  [gp] "+r" (gp), [lastb] "+r" (lastb), [tmin] "+r" (tmin),
				  [st] "=&r" (st), [s] "=&r" (sl), [d] "=&r" (d), [c0] "=&r" (c0),
				  [c1] "=&r" (c1), [a] "=&r" (a)
				: [rp] "r" (rp), [esb] "r" (esb), [gend] "r" (gend), [wm2] "r" (wm2)
				: "memory", "cc");
				if (!st)
					break;
				/* left of the frontier where a hole may end past it */
				warp_ng = gp - warp_gaps; warp_me = me;
				warp_cover_back(sl);
				gp = warp_gaps + warp_ng; me = warp_me;
				lastb = warp_ng ? warp_gaps[warp_ng - 1].b : -0x8000;
				sb += 2;
				if (sb >= esb)
					break;
			}
			ng = gp - warp_gaps;
#endif
		}
#undef WARP_PAIR
		if (tmin < 0) tmin = 0;
		if (tmin > w) tmin = w;
		/* nothing is known past the left eye's edges: black there */
		for (t = 0; t < tmin; t++)
			rp[t * 16] = 0;
		{
			const warp_gap_t *g = warp_gaps, *ge = warp_gaps + ng;
			const int end = me < w ? me : w;
			uint32_t *r = rp + t * 16;
			for (;;) {
				int a, z, gb;
				uint32_t v;
				/* next gap that reaches past t */
				while (g < ge && (g->b <= t || g->a >= g->b))
					g++;
				a = g < ge ? g->a : end;
				if (a > end) a = end;
				if (t < a) {                    /* landed: already there */
					r += (a - t) * 16;
					t = a;
				}
				if (g >= ge || t >= end)
					break;
				gb = g->b;
				z = gb < end ? gb : end;
				v = gb < w ? rp[gb * 16] : 0;
				for (; t < z; t++, r += 16)     /* a hole: from its right */
					*r = v;
				g++;
			}
			for (; t < w; t++, r += 16)
				*r = 0;
		}
	}
}


/* called from ROM code: WRAM is out of jal range */
static void (* volatile vb_stereo_warp_p)(void) = vb_stereo_warp;
void I_StereoFinish(void)
{
#ifdef VBHOST
	if (getenv("NOWARP")) return;
#endif
	vb_stereo_warp_p();
}

/* The weapon in stereo has no depth: it is drawn into vb_img after the warp
   and then copied to the same place in both eyes. The column drawers are
   wrapped meanwhile to note the rows of each column it covers. */
#define WPN_MAXRUNS 512
uint32_t wpn_runs[WPN_MAXRUNS];             /* x | yl << 8 | yh << 16 */
int wpn_n;
drawcol_t wpn_col0;
static drawcol_t wpn_fuzz0;

static void wpn_note(int x, int yl, int yh)
{
	if (yl <= yh && wpn_n < WPN_MAXRUNS)
		wpn_runs[wpn_n++] = x | yl << 8 | yh << 16;
}

#ifdef VBHOST
static void wpn_col(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	wpn_note(dc_x, dc_yl, dc_yh);
	wpn_col0(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight);
}
#else
/* the same, short (it runs between drawer calls, from a cold cache) and
   jumping on to the drawer with the arguments as they came */
void wpn_col(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight);
__asm__(
	"	.section .text.wpn_col, \"ax\"\n"
	"	.align	1\n"
	"	.global	_wpn_col\n"
	"_wpn_col:\n"
	"	cmp	r8, r7\n"
	"	bgt	1f\n"
	"	movhi	hi(_wpn_n), r0, r12\n"
	"	ld.w	lo(_wpn_n)[r12], r11\n"
	"	movea	" "511" ", r0, r10\n"
	"	cmp	r10, r11\n"
	"	bgt	1f\n"
	"	mov	r7, r10\n"
	"	shl	8, r10\n"
	"	or	r6, r10\n"
	"	mov	r8, r13\n"
	"	shl	16, r13\n"
	"	or	r13, r10\n"
	"	mov	r11, r13\n"
	"	shl	2, r13\n"
	"	movhi	hi(_wpn_runs), r13, r13\n"
	"	st.w	r10, lo(_wpn_runs)[r13]\n"
	"	add	1, r11\n"
	"	st.w	r11, lo(_wpn_n)[r12]\n"
	"1:	movhi	hi(_wpn_col0), r0, r10\n"
	"	ld.w	lo(_wpn_col0)[r10], r10\n"
	"	jmp	[r10]\n"
	"	.text\n");
#endif

static void wpn_fuzz(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
	fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
	/* the fuzz keeps a row away from the view's edges */
	wpn_note(dc_x, dc_yl < 1 ? 1 : dc_yl, dc_yh > viewportHeight - 2 ? viewportHeight - 2 : dc_yh);
	wpn_fuzz0(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight);
}

void I_WeaponBegin(void)
{
	wpn_n = 0;
	wpn_col0 = drawcol;
	wpn_fuzz0 = drawfuzzcol;
	drawcol = wpn_col;
	drawfuzzcol = wpn_fuzz;
}

/* The left eye is vb_img as it was before the weapon, so it takes whole
   words; the right eye takes only the weapon's rows. A word is 8 rendered
   rows, 4 bits each. */
void I_WeaponEnd(void)
{
	int i, k;
	const int colw = vb_colw;
	uint32_t *const bl = (uint32_t *)vb_back_l + view_x0 * 16 + (view_y0 >> 4);
	uint32_t *const br = (uint32_t *)vb_back_r + view_x0 * 16 + (view_y0 >> 4);
	drawcol = wpn_col0;
	drawfuzzcol = wpn_fuzz0;
	ENSURE_BACK();
	for (i = 0; i < wpn_n; i++) {
		const uint32_t r = wpn_runs[i];
		const int x = r & 0xff, yl = (r >> 8) & 0xff, yh = r >> 16;
		const int w0 = yl >> 3, w1 = yh >> 3;
		uint32_t m0 = ~0u << (4 * (yl & 7));
		const uint32_t m1 = ~0u >> (4 * (7 - (yh & 7)));
		if (w0 == w1)
			m0 &= m1;
		for (k = 0; k < colw; k++) {
			const int sc = x * colw + k;
			const uint32_t *s = vb_img_ + sc * (IMG_STRIDE / 4) + w0;
			uint32_t *dl = bl + sc * 16 + w0, *dr = br + sc * 16 + w0;
			uint32_t v = *s;
			int n = w1 - w0;
			*dl = v;
			*dr = m0 == ~0u ? v : (*dr & ~m0) | (v & m0);
			if (n == 0)
				continue;
			while (--n > 0) {
				v = *++s;
				*++dl = v;
				*++dr = v;
			}
			v = s[1];
			dl[1] = v;
			dr[1] = m1 == ~0u ? v : (dr[1] & ~m1) | (v & m1);
		}
	}
}
