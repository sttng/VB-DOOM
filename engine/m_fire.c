/*
  Victor Luchits, Samuel Villarreal and Fabien Sanglard

  The MIT License (MIT)

  Copyright (c) 2021 Victor Luchits, Derek John Evans, id Software and ZeniMax Media

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
*/

/* The title screen on the Virtual Boy: the title picture (DMAPINFO's
   titlePage) at twice its size, and in front of it, in 3D, Doom's fire
   (PSX Doom's, as Fabien Sanglard describes it and the 32X version draws
   it) along the bottom, until gameinfo.stopFireTime (60 Hz tics; 0: no
   fire).

   The fire is a grid of 2x2-pixel cells holding heat 0..FIRE_COLS-1, the
   bottom row always the hottest. Each frame moves the heat one cell up,
   cooling it by 0-2 and drifting it 1 cell right to 2 left at random.
   Every flip clears the framebuffer, so each frame draws it all. The
   grid and tables are in the 3D view's image (WRAM), idle here. */

#include "doomdef.h"
#include "mars.h"
#include "vbport.h"

#define FIRE_W		(VB_SCREEN_W / 2)		/* cells: the screen's width */
#define FIRE_H		36				/* cells: 72 rows */
#define FIRE_Y		(VB_SCREEN_H - FIRE_H * 2)	/* its top screen row (a multiple of 8) */
#define FIRE_COLS	26
#define FIRE_POP	4				/* cells the fire is in front of the screen (8 pixels of disparity) */
#define PIC_Y		16				/* the picture's top screen row (a multiple of 16) */

typedef struct {
	jagobj_t *pic;
	int start, stop;
	uint32_t rnd;
	uint16_t dbl[256];		/* 4 pixels of a column byte -> 8, each twice */
	int8_t drift[16];		/* random 4 bits -> where the heat goes, */
	int8_t cool[16];		/* and how much it cools */
	uint8_t pair[2][FIRE_COLS << 5];	/* [right column][heat << 5 | heat below]:
					   the two cells' 2x2 dither blocks, one
					   screen column's byte */
	int8_t pix[FIRE_W * (FIRE_H + 1)];	/* a row above the grid takes the top row's heat */
} m_fire_t;

_Static_assert(sizeof(m_fire_t) <= VB_IMG_SIZE, "m_fire_t");

static m_fire_t *m_fire;

/* the 32X's second CPU job; here I_DrawMenuFire moves the fire */
void Mars_Sec_M_AnimateFire(void)
{
}

ATTR_LATE_CODE void I_InitMenuFire(jagobj_t *titlepic)
{
	m_fire_t *f = (m_fire_t *)vb_img_;
	uint8_t blk[FIRE_COLS][2];
	int i, j;

	Mars_SetVDPPri(1);
	I_SetPalette(W_POINTLUMPNUM(W_GetNumForName("PLAYPALS")));

	m_fire = f;
	f->pic = titlepic;
	f->start = I_GetTime();
	f->stop = gameinfo.stopFireTime;
	f->rnd = 0x9E3779B9u ^ M_Random();

	for (i = 0; i < 256; i++)
	{
		unsigned d = 0;
		for (j = 0; j < 4; j++)
		{
			unsigned p = (i >> (j * 2)) & 3;
			d |= (p | p << 2) << (j * 4);
		}
		f->dbl[i] = d;
	}

	/* 1 cell right to 2 left, cooling by 0-2 (1 on average) */
	for (i = 0; i < 16; i++)
	{
		f->drift[i] = 1 - (i & 3);
		f->cool[i] = ((i >> 2) & 1) + (i >> 3);
	}

	/* brightness n (0..12) in proportion to the heat, not by the 32X's fire
	   colours (their brightness hardly changes from red to yellow): n/4 in
	   each pixel, the rest top left, bottom right, top right */
	for (i = 0; i < FIRE_COLS; i++)
	{
		int n = (i * 24 + FIRE_COLS - 1) / (2 * (FIRE_COLS - 1)), b = n >> 2, e = n & 3;
		int tl = b + (e > 0), br = b + (e > 1), tr = b + (e > 2), bl = b;
		blk[i][0] = tl | bl << 2;
		blk[i][1] = tr | br << 2;
	}
	for (i = 0; i < FIRE_COLS; i++)
		for (j = 0; j < FIRE_COLS; j++)
		{
			f->pair[0][i << 5 | j] = blk[i][0] | blk[j][0] << 4;
			f->pair[1][i << 5 | j] = blk[i][1] | blk[j][1] << 4;
		}

	D_memset(f->pix, 0, sizeof(f->pix));
	if (f->stop > 0)
		D_memset(f->pix + FIRE_W * FIRE_H, FIRE_COLS - 1, FIRE_W);
}

ATTR_LATE_CODE void I_StopMenuFire(void)
{
	if (!m_fire)
		return;
	D_memset(m_fire, 0, sizeof(*m_fire));
	m_fire = NULL;
}

/* one cell up: grid row y is f->pix row y + 1 */
static ATTR_LATE_CODE void fire_spread(m_fire_t *f, int cooling)
{
	uint32_t st = f->rnd, bits = 0;
	int8_t *grid = f->pix + FIRE_W;
	const int8_t *drift = f->drift, *cool = f->cool;
	int x, y, n = 0;

	if (cooling)
	{
		/* the heat source goes out: cool the bottom rows */
		for (y = FIRE_H - 4; y < FIRE_H; y++)
			for (x = 0; x < FIRE_W; x++)
			{
				int8_t *s = grid + y * FIRE_W + x;
				int h;
				if (!*s)
					continue;
				if (!n)
				{
					st ^= st << 13; st ^= st >> 17; st ^= st << 5;
					bits = st, n = 16;
				}
				h = *s - (bits & 3);
				bits >>= 2, n--;
				*s = h < 0 ? 0 : h;
			}
		n = 0;
	}

	for (x = 0; x < FIRE_W; x++)
	{
		int8_t *s = grid + FIRE_W + x;
		for (y = 1; y < FIRE_H; y++, s += FIRE_W)
		{
			int h = *s;
			if (h > 0)
			{
				int k;
				if (!n)
				{
					st ^= st << 13; st ^= st >> 17; st ^= st << 5;
					bits = st, n = 8;
				}
				k = bits & 15;
				bits >>= 4, n--;
				h -= cool[k];
				s[drift[k] - FIRE_W] = h < 0 ? 0 : h;
			}
			else
				s[-FIRE_W] = 0;
		}
	}
	f->rnd = st;
}

ATTR_LATE_CODE void I_DrawMenuFire(void)
{
	m_fire_t *f = m_fire;
	jagobj_t *pic;
	int e, i, j;

	if (!f)
		return;
	vb_wait_back();

	/* the picture, each pixel 2x2, down to the fire's top (2-bit; the
	   buffer is clear, so just its pixels) */
	pic = f->pic;
	if (pic && BIGSHORT(pic->depth) == 2)
	{
		const int w = BIGSHORT(pic->width);
		const int nw = BIGSHORT(pic->index);
		const uint16_t *dbl = f->dbl;
		const uint32_t *src = (const uint32_t *)pic->data;
		int x = (VB_SCREEN_W - w * 2) / 2;
		int nk = nw * 2 < FIRE_Y / 16 - PIC_Y / 16 + 1 ? nw * 2 : FIRE_Y / 16 - PIC_Y / 16 + 1;

		for (i = 0; i < w && x >= 0; i++, x += 2, src += nw * 2)
		{
			uint32_t *l = (uint32_t *)(vb_back_l + x * 64) + PIC_Y / 16;
			uint32_t *r = (uint32_t *)(vb_back_r + x * 64) + PIC_Y / 16;
			for (j = 0; j < nk; j++)
			{
				uint32_t v = src[j & ~1] >> (j & 1) * 16;
				v = dbl[v & 255] | (uint32_t)dbl[(v >> 8) & 255] << 16;
				l[j] = v; l[j + 16] = v; r[j] = v; r[j + 16] = v;
			}
		}
	}

	if (f->stop <= 0)
		return;
	fire_spread(f, I_GetTime() - f->start > f->stop);

	/* the fire in front of it: the right eye's FIRE_POP cells further left
	   (wrapping round, as the fire's drift does). Four cell rows per
	   halfword of a screen column; only those that aren't black, and in
	   the top one, which the picture may reach, only the cells that burn */
	for (e = 0; e < 2; e++)
	{
		uint8_t *fb = (e ? vb_back_r : vb_back_l) + FIRE_Y / 4;
		for (i = 0; i < FIRE_W; i++)
		{
			const int8_t *s = f->pix + FIRE_W + (e ? (i + FIRE_POP) % FIRE_W : i);
			uint16_t *d = (uint16_t *)(fb + i * 128);
			for (j = 0; j < FIRE_H / 4; j++, s += FIRE_W * 4)
			{
				unsigned a = s[0] << 5 | s[FIRE_W], b = s[FIRE_W * 2] << 5 | s[FIRE_W * 3];
				unsigned v0, v1;
				if (!(a | b))
					continue;
				v0 = f->pair[0][a] | f->pair[0][b] << 8;
				v1 = f->pair[1][a] | f->pair[1][b] << 8;
				if (!j)
				{
					unsigned m = (s[0] ? 0x000f : 0) | (s[FIRE_W] ? 0x00f0 : 0)
						| (s[FIRE_W * 2] ? 0x0f00 : 0) | (s[FIRE_W * 3] ? 0xf000 : 0);
					v0 |= d[0] & ~m;
					v1 |= d[32] & ~m;
				}
				d[j] = v0;
				d[j + 32] = v1;
			}
		}
	}
}
