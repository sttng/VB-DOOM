/* r_main.c */

#include "doomdef.h"
#include "r_local.h"
#include "vbport.h"
#include "mars.h"
#include "marshw.h"

int16_t viewportWidth, viewportHeight;
int16_t centerX, centerY;
fixed_t centerXFrac, centerYFrac;
fixed_t stretch;
fixed_t stretchX;
VINT weaponYpos;
fixed_t weaponXScale;
boolean lowres = false;

VINT detailmode;

#ifndef VB_STEREO_DEFAULT
#define VB_STEREO_DEFAULT 1
#endif
VINT vb_stereo = VB_STEREO_DEFAULT;
VINT vb_depthclamp = 1;
VINT initmathtables = 2;

drawcol_t drawcol;
drawcol_t drawfuzzcol;
drawcol_t drawcolnpo2;
drawspan_t drawspan[2];
drawcol_t draw4bcol;
drawcol_t draw4bcolnpo2;
drawwallrun_t drawwallrun;
boolean drawspan_lowres;

short fuzzoffset[FUZZTABLE] =
{
	1,-1,1,-1,1,1,-1,
	1,1,-1,1,1,1,-1,
	1,1,1,-1,-1,-1,-1,
	1,-1,-1,1,1,1,1,-1,
	1,-1,1,1,-1,-1,1,
	1,-1,-1,-1,-1,1,1,
	1,1,-1,1,1,-1,1,
	-1,-1,1,-1,1,1,1,
	1,-1,1,-1,-1,1,1
};

/*===================================== */


static int16_t	curpalette = -1;

__attribute__((aligned(16)))
pixel_t* viewportbuffer;

__attribute__((aligned(16)))
viewdef_t       *vd;

//
// Sets up the view space transform used by R_BSP.
//
static void R_SetupViewTransform(viewtransform_t *xf, fixed_t viewx, fixed_t viewy, fixed_t viewcos, fixed_t viewsin)
{
	int c = viewcos >> 3;
	int s = viewsin >> 3;

	xf->cs[0] = c;
	xf->cs[1] = s;
	xf->cs[2] = -s;
	xf->cs[3] = c;
	xf->ntz0 = -(FixedMul(viewx, c) + FixedMul(viewy, s));
	xf->ntx0 = -(FixedMul(viewy, c) - FixedMul(viewx, s));
}

VINT			framecount;		/* incremented every frame */

VINT		extralight;			/* bumped light from gun blasts */

/* */
/* precalculated math */
/* */

fixed_t *yslope/*[SCREENHEIGHT]*/;
uint16_t *distscale/*[SCREENWIDTH]*/;
uint16_t *xtoviewangle/*[SCREENWIDTH+1]*/;

/* */
/* performance counters */
/* */

r_texcache_t r_texcache;

static uint8_t *drawcode_ram;

/*
===============================================================================
=
= R_PointToAngle
=
===============================================================================
*/

static int SlopeAngle (unsigned int num, unsigned int den) ATTR_DATA_CACHE_ALIGN;

static int SlopeAngle (unsigned num, unsigned den)
{
	unsigned ans;
	angle_t *t2a;

	den >>= 8;
	if (den < 2)
		ans = SLOPERANGE;
	else
		ans = (num<<3)/den;
	t2a = tantoangle;
	ans = ans <= SLOPERANGE ? ans : SLOPERANGE;
	return t2a[ans];
}

angle_t R_PointToAngle (fixed_t x1, fixed_t y1, fixed_t x2, fixed_t y2)
{	
	int		x;
	int		y;
	int 	base = 0;
	int 	num = 0, den = 0, n = 1;
	
	x = x2 - x1;
	y = y2 - y1;
	
	if ( (!x) && (!y) )
		return 0;
	if (x>= 0)
	{	/* x >=0 */
		if (y>= 0)
		{	/* y>= 0 */
			if (x>y)
			{
				/* octant 0 */
				num = y, den = x;
			}
			else
			{
				/* octant 1 */
				base = ANG90-1, n = -1,	num = x, den = y;
			}
		}
		else
		{	/* y<0 */
			y = -y;
			if (x>y)
			{
				n = -1, num = y, den = x; /* octant 8 */
			}
			else
			{
				base = ANG270, n = 1, num = x, den = y; /* octant 7 */
			}
		}
	}
	else
	{	/* x<0 */
		x = -x;
		if (y>= 0)
		{	/* y>= 0 */
			if (x>y)
			{
				base = ANG180-1, n = -1, num = y, den = x; /* octant 3 */
			}
			else
			{
				base = ANG90, num = x, den = y; /* octant 2 */
			}
		}
		else
		{	/* y<0 */
			y = -y;
			if (x>y)
			{
				base = ANG180, num = y, den = x; /* octant 4 */
			}
			else
			{
				base = ANG270-1, n = -1, num = x, den = y; /* octant 5 */
			}
		}
	}
	return base + n * SlopeAngle(num, den);
}

/*
==============
=
= R_PointInSubsector
=
==============
*/

struct subsector_s *R_PointInSubsector (fixed_t x, fixed_t y)
{
	node_t	*node;
	int		side;
	int 	nodenum = numnodes-1;
	
	if (!numnodes)				/* single subsector is a special case */
		return subsectors;

	while ( (int16_t)nodenum >= 0 )
	{
		node = &nodes[nodenum];
		side = R_PointOnSide(x, y, node);
		nodenum = node->children[side];
	}
	
	return &subsectors[nodenum & ~NF_SUBSECTOR];
	
}

/*============================================================================= */

/* rendered sizes; every rendered pixel is 2x2 on the VB screen */
const VINT viewports[][3] = {
	{ 128, 64, false },
	{ 160, 80, false },
	{ 192, 96, true },
};

VINT viewportNum;
const VINT numViewports = sizeof(viewports) / sizeof(viewports[0]);

/*
================
=
= R_SetViewportSize
=
================
*/
void R_SetViewportSize(int num)
{
	int width, height;

	while (!I_RefreshCompleted())
		;

	num %= numViewports;

	width = viewports[num][0];
	height = viewports[num][1];
	if (lowres)
		width /= 2;

	viewportNum = num;
	viewportWidth = width;
	viewportHeight = height;

	centerX = viewportWidth / 2;
	centerY = viewportHeight / 2;

	centerXFrac = centerX * FRACUNIT;
	centerYFrac = centerY * FRACUNIT;

	/* square 2x2 pixels: give Doom's 1.2 pixel aspect; low detail's pixels
	   are twice as wide, which keeps stretchX (the vertical scale) the same */
	stretch = FRACUNIT * 6 / 5 * (lowres ? 2 : 1);
	weaponXScale = FRACUNIT / (lowres ? 2 : 1);
	stretchX = stretch * centerX;

	weaponYpos = 180;
	if (viewportHeight < 128) {
		weaponYpos = 120;
	} else if (viewportHeight == 128) {
		weaponYpos = 144;
	} else if (viewportHeight <= 144) {
		weaponYpos = 162;
	}
	weaponYpos = (viewportHeight - weaponYpos) / 2;
	weaponXScale = viewportWidth * FRACUNIT / 160;
	weaponYpos = 0;

	initmathtables = 2;
	clearscreen = 2;

	// refresh func pointers
	R_SetDrawFuncs(false);

	Mars_CommSlaveClearCache();
}

static drawcol_t R_CopyDrawColCode_(const uint8_t *start, const uint8_t *end, uint8_t **next)
{
	union {
		uint8_t *dest;
		drawcol_t func;
	} u = { .dest = *next };
	size_t size = (size_t)((uintptr_t)end - (uintptr_t)start);

	D_memcpy(u.dest, start, size);
	*next = u.dest + ((size + 3) & ~(size_t)3);
	return u.func;
}

static drawspan_t R_CopyDrawSpanCode_(const uint8_t *start, const uint8_t *end, uint8_t **next)
{
	union {
		uint8_t *dest;
		drawspan_t func;
	} u = { .dest = *next };
	size_t size = (size_t)((uintptr_t)end - (uintptr_t)start);

	D_memcpy(u.dest, start, size);
	*next = u.dest + ((size + 3) & ~(size_t)3);
	return u.func;
}

#define R_CopyDrawColCode(name,next) R_CopyDrawColCode_(name ## _start,name ## _end,next)
#define R_CopyDrawSpanCode(name,next) R_CopyDrawSpanCode_(name ## _start,name ## _end,next)

static void R_LoadDrawCode(boolean finale)
{
}

void R_SetDrawFuncs(boolean finale)
{
	if (debugmode == DEBUGMODE_NODRAW)
	{
		drawcol = I_DrawColumnNoDraw;
		drawcolnpo2 = I_DrawColumnNoDraw;
		drawfuzzcol = I_DrawColumnNoDraw;
		drawspan[0] = drawspan[1] = I_DrawSpanNoDraw;
		draw4bcol = I_DrawColumnNoDraw;
		draw4bcolnpo2 = I_DrawColumnNoDraw;
		drawwallrun = NULL;
		drawspan_lowres = false;
		goto done;
	}

	if (detailmode < detmode_potato || detailmode >= MAXDETAILMODES)
		detailmode = DETAILMODE_DEFAULT;

	if (lowres)
	{
		drawcol = I_DrawColumnLow;
		drawwallrun = I_DrawWallRunLow;
		draw4bcol = I_Draw4bColumnLow;
		drawcolnpo2 = I_DrawColumnNPo2Low;
		draw4bcolnpo2 = I_Draw4bColumnNPo2Low;
		drawfuzzcol = I_DrawFuzzColumnLow;
		switch (detailmode) {
			case detmode_potato:
				drawspan[0] = I_DrawSpanPotatoLow;
				drawspan[1] = I_DrawSpanPotatoLow;
				break;
			default:
				drawspan[0] = I_DrawSpanLow;
				drawspan[1] = I_DrawSpanLowSwap;
				break;
		}
	}
	else
	{
		drawcol = I_DrawColumn;
		drawwallrun = I_DrawWallRun;
		draw4bcol = I_Draw4bColumn;
		drawcolnpo2 = I_DrawColumnNPo2;
		draw4bcolnpo2 = I_Draw4bColumnNPo2;
		drawfuzzcol = I_DrawFuzzColumn;
		switch (detailmode) {
			case detmode_potato:
				drawspan[0] = I_DrawSpanPotatoLow;	
				drawspan[1] = I_DrawSpanPotatoLow;
				break;
			case detmode_lowres:
				drawspan[0] = I_DrawSpanLow;
				drawspan[1] = I_DrawSpanLowSwap;
				break;
			default:
				drawspan[0] = I_DrawSpan;
				drawspan[1] = I_DrawSpan;
				break;
		}
	}

done:
	drawspan_lowres = drawspan[0] == I_DrawSpanLow ||
		drawspan[0] == I_DrawSpanPotatoLow;

	R_LoadDrawCode(finale);

	Mars_ClearCache();
	Mars_CommSlaveClearCache();
}

int R_DefaultViewportSize(void)
{
	int i;

	for (i = 0; i < numViewports; i++)
	{
		const VINT* vp = viewports[i];
		if (vp[2] == true)
			return i;
	}

	return 0;
}

/*
==============
=
= R_Init
=
==============
*/

void R_Init (void)
{
D_printf ("R_InitData\n");
	R_InitData ();
D_printf ("Done\n");

	R_InitTexCache(&r_texcache);

	R_SetViewportSize(viewportNum);

	R_EnableLowResMode(lowres);

	framecount = 0;

	R_SetDrawFuncs(false);
}

/*
==============
=
= R_SetTextureData
=
==============
*/
void R_SetTextureData(texture_t *tex, uint8_t *start, int size, boolean skipheader)
{
	int j;
	int mipcount = 1;
	int w = tex->width, h = tex->height;
	jagobj_t *header = NULL;
	uint8_t *data = skipheader ? R_SkipJagObjHeader(start, size, w, h, &header) : start;
	uint8_t *end = start + size;
#if MIPLEVELS > 1
	boolean masked = tex->lumpnum >= firstsprite && tex->lumpnum < firstsprite + numsprites;

	if (texmips && !masked)
		mipcount = tex->mipcount;
#endif
	int bpp = header ?  BIGSHORT(header->depth) : 3;
	int flags = header ? BIGSHORT(header->flags) : 0;

	tex->colormaps = NULL;
	if ((bpp == 2) && (flags & 0x8) != 0) {
		tex->colormaps = (int8_t *)end - 33*16*2;
	}

	for (j = 0; j < mipcount; j++)
	{
		int size;
		if (bpp == 2)
			size = w * ((h + 1) & ~1) / 2;
		else
			size = w * h;

		tex->data[j] = data;
		if (!data) {
			continue;
		}

#if MIPLEVELS > 1
		if (j && data+size > end) {
			// no mipmaps
			tex->mipcount = 1;
			break;
		}
#endif

		data += size;

		w >>= 1;
		if (w < 1)
			w = 1;

		h >>= 1;
		if (h < 1)
			h = 1;
	}
}

/*
==============
=
= R_SetFlatData
=
==============
*/
void R_SetFlatData(int f, uint8_t *start, int size)
{
	int j;
	int w = 64;
	uint8_t *data = start;

	for (j = 0; j < MIPLEVELS; j++)
	{
		flatpixels[f].data[j] = data;
		if (!data) {
			continue;
		}
		if (texmips) {
			data += w * w;
			w >>= 1;
		}
	}
}

void R_ClearTextures(void)
{
	int i;

	// reset pointers from previous level
	for (i = 0; i < numtextures; i++)
		R_SetTextureData(&textures[i], NULL, 0, 0);
	for (i=0 ; i<numflats ; i++)
		R_SetFlatData(i, NULL, 0);
}

void R_FixupTextures(void)
{
	int i;

	// reset pointers from previous level
	for (i = 0; i < numtextures; i++)
	{
		int length;
		boolean skipheader;
		uint8_t *data;
		int lump = textures[i].lumpnum;

		if (textures[i].data[0]) {
			continue;
		}

		if (lump >= firstsprite && lump < firstsprite + numsprites) {
			length = R_SpritePixelsLength(lump);
			data = R_CheckSpritePixels(lump);
			skipheader = false;
		} else if (W_IsCompressed(lump)) {
			length = W_LumpLength(lump);
			data = Z_Malloc (length,PU_LEVEL);
			W_ReadLump(lump, data);
			skipheader = true;
		} else {
			length = W_LumpLength(lump);
			data = R_CheckPixels(lump);
			skipheader = true;
		}

		R_SetTextureData(&textures[i], data, length, skipheader);
	}

	for (i=0 ; i<numflats ; i++)
	{
		int length;
		uint8_t *data;
		int lump = firstflat + i;

		if (flatpixels[i].data[0]) {
			continue;
		}

		data = R_CheckPixels(lump);
		length = W_LumpLength(lump);
		if (W_IsCompressed(lump)) {
			data = Z_Malloc (length, PU_LEVEL);
			W_ReadLump(lump, data);
		}

		R_SetFlatData(i, data, length);
	}
}

/*
==============
=
= R_SetupTextureCaches
=
==============
*/
void R_SetupTextureCaches(int gamezonemargin)
{
	int zonefree;
	int cachezonesize;
	void *margin;
	const int zonemargin = gamezonemargin;
	const int flatblocksize = sizeof(memblock_t) + ((sizeof(texcacheblock_t) + 15) & ~15) + 64*64 + 32;

	/* textures are read straight from ROM */
	goto nocache;
	// functioning texture cache requires at least 8kb of ram
	zonefree = Z_LargestFreeBlock(mainzone);
	if (zonefree < zonemargin+flatblocksize)
		goto nocache;

	cachezonesize = zonefree - zonemargin - 128; // give the main zone some slack
	if (cachezonesize < flatblocksize)
		goto nocache;
	
	margin = Z_Malloc(zonemargin, PU_LEVEL);

	R_InitTexCacheZone(&r_texcache, cachezonesize);

	Z_Free(margin);
	return;

nocache:
	R_InitTexCacheZone(&r_texcache, 0);
}

void R_SetupLevel(int gamezonemargin)
{
	R_SetupTextureCaches(gamezonemargin);

	R_SetViewportSize(viewportNum);

	R_EnableLowResMode(lowres);

	curpalette = -1;
}

static void R_ColorShiftPalette(const uint8_t *in, int idx, uint8_t *out) __attribute__((noinline));

static void R_ColorShiftPalette(const uint8_t *in, int idx, uint8_t *out)
{
	int	i;
	const uint8_t *pin;
	uint8_t *pout;
	int r, g, b, shift, steps;
	static const uint8_t palette_shifts[][5] = {
		{ 255, 0, 0, 1, 9 }, // 1
		{ 255, 0, 0, 2, 9 }, // 2
		{ 255, 0, 0, 3, 9 }, // 3
		{ 255, 0, 0, 4, 9 }, // 4
		{ 255, 0, 0, 5, 9 }, // 5
		{ 255, 0, 0, 6, 9 }, // 6
		{ 255, 0, 0, 7, 9 }, // 7
		{ 255, 0, 0, 8, 9 }, // 8
		{ 215, 186, 69, 1, 8 }, // 9
		{ 215, 186, 69, 2, 8 }, // 10
		{ 215, 186, 69, 3, 8 }, // 11
		{ 215, 186, 69, 4, 8 }, // 12
		{ 0, 255, 0, 1, 8 }, // 13
		{ 0, 0, 255, 1, 8 }, // 14
	};

	if (idx == 0 || idx > (int)(sizeof(palette_shifts)/sizeof(palette_shifts[0]))) {
		return;
	}

	--idx;

	r = palette_shifts[idx][0];
	g = palette_shifts[idx][1];
	b = palette_shifts[idx][2];
	shift = palette_shifts[idx][3];
	steps = palette_shifts[idx][4];

	pin = in;
	pout = out;

	for (i = 0; i < 256; i++)
	{
		int nr = pin[0] + (((r - pin[0])*shift)/steps);
		int ng = pin[1] + (((g - pin[1])*shift)/steps);
		int nb = pin[2] + (((b - pin[2])*shift)/steps);

		if (nr < 0) nr = 0;
		if (nr > 255) nr = 255;

		if (ng < 0) ng = 0;
		if (ng > 255) ng = 255;

		if (nb < 0) nb = 0;
		if (nb > 255) nb = 255;

		pout[0] = nr;
		pout[1] = ng;
		pout[2] = nb;

		pin += 3;
		pout += 3;
	}
}

/*============================================================================= */


/*
==================
=
= R_SetupPlaneColumns
=
= For each column, precompute the cosine and sine of its view angle
= premultiplied by the distance scale, so that R_MapPlane only needs
= to scale them by the plane distance.
=
==================
*/

/* finesine() inline: the quarter table, mirrored and negated by quadrant */
static inline fixed_t R_FineSine(unsigned a)
{
	extern const unsigned short finesine_[FINEANGLES/4];
	const unsigned i = a & (FINEANGLES/4 - 1);
	const unsigned q = (a / (FINEANGLES/4)) & 3;
	const int r = finesine_[(q & 1) ? FINEANGLES/4 - 1 - i : i];
	return q >= 2 ? -r : r;
}

static void R_SetupPlaneColumns(void)
{
	int x;
	const angle_t viewangle = vd->viewangle;
	int16_t *pc = vd->planecols;

	for (x = 0; x < viewportWidth; x++)
	{
		fixed_t ds = (fixed_t)distscale[x] << 1;
		angle_t angle = (viewangle + (xtoviewangle[x]<<FRACBITS)) >> ANGLETOFINESHIFT;
		*pc++ = (FixedMul(R_FineSine(angle + FINEANGLES/4), ds)) >> PLANECOLSHIFT;
		*pc++ = (FixedMul(R_FineSine(angle), ds)) >> PLANECOLSHIFT;
	}
}

/*
==================
=
= R_Setup
=
==================
*/

static void R_Setup (int displayplayer, sector_t **vissectors_, int16_t *planecols_)
{
	int 		i;
	int		damagecount, bonuscount;
	player_t *player;
	unsigned short  *tempbuf;
	int		palette = 0;

/* */
/* set up globals for new frame */
/* */
	if (debugmode == DEBUGMODE_NODRAW)
		I_ClearFrameBuffer();

	I_SetBankPage(segspage);

	framecount++;	
	validcount[0]++;

	player = &players[displayplayer];

	vd->psprites = player->psprites;
	vd->lastpsprite = &player->psprites[NUMPSPRITES];
	vd->viewx = player->mo->x;
	vd->viewy = player->mo->y;
	vd->viewz = player->viewz;
	vd->viewangle = player->mo->angle;
	I_StereoSetup(vb_stereo, stretch, centerX, viewportWidth);
	if (vb_stereo)
	{
		/* render from the left eye; the right one is warped from it */
		angle_t a = vd->viewangle >> ANGLETOFINESHIFT;
		vd->viewx -= FixedMul(VB_EYE_SEP, finesine(a));
		vd->viewy += FixedMul(VB_EYE_SEP, finecosine(a));
	}

	vd->viewsin = finesine(vd->viewangle>>ANGLETOFINESHIFT);
	vd->viewcos = finecosine(vd->viewangle>>ANGLETOFINESHIFT);
	vd->rcpcenterx = 0xffffffffu / (unsigned)centerX;
	R_SetupViewTransform(&vd->xf, vd->viewx, vd->viewy, vd->viewcos, vd->viewsin);
	SH2_DIVU_DVSR = stretchX;
	SH2_DIVU_DVDNTH = 0x10000;
	SH2_DIVU_DVDNTL = 0;
	vd->rcpplanelight = SH2_DIVU_DVDNTL;

	vd->displayplayer = displayplayer;
	vd->lightlevel = SSEC_SECTOR(player->mo->subsector)->lightlevel;
	vd->fixedcolormap = 0;

	vd->sprscreenhalf = viewportWidth;

	damagecount = player->damagecount;
	bonuscount = player->bonuscount;


	vd->extralight = player->extralight << 4;

	if (player->powers[pw_invulnerability] > 0)
	{
		if (player->powers[pw_invulnerability] > 60
			|| (player->powers[pw_invulnerability] & 4))
			vd->fixedcolormap = INVERSECOLORMAP;
	}
    else if (player->powers[pw_infrared] > 0)
    {
		if (player->powers[pw_infrared] > 4*32
			|| (player->powers[pw_infrared] & 4) )
		{
			// almost full bright
			vd->fixedcolormap = 1*256;
		}
	}

	if (player->powers[pw_invisibility] > 4*32
		|| player->powers[pw_invisibility] & 4)
	{
		vd->shadow = true;
	}
	else
	{
		vd->shadow = false;
	}

	viewportbuffer = (pixel_t*)I_ViewportBuffer();

	palette = 0;

	i = 0;
	if (player->powers[pw_strength] > 0)
		i = 12 - player->powers[pw_strength] / 64;
	if (i < damagecount)
		i = damagecount;

	if (gamepaused)
		palette = 14;
	else
	{
		if (i)
		{
			palette = (i + 7) / 8;
			if (palette > 7)
				palette = 7;
			palette += 1;
		}
		else if (bonuscount)
		{
			palette = (bonuscount + 7) / 8;
			if (palette > 3)
				palette = 3;
			palette += 9;
		}
		else if (player->powers[pw_ironfeet] > 60
			|| (player->powers[pw_ironfeet] & 4))
			palette = 13;
	}
	
	if (palette != curpalette) {
		curpalette = palette;

		if (palette == 0) {
			I_SetPalette(dc_playpals);
		} else {
			R_ColorShiftPalette(dc_playpals, palette, dc_cshift_playpals);
			I_SetPalette(dc_cshift_playpals);
		}
	}

	if (vd->fixedcolormap == INVERSECOLORMAP)
		vd->fuzzcolormap = INVERSECOLORMAP;
	else
		vd->fuzzcolormap = 12 * 256;

	tempbuf = (unsigned short *)I_WorkBuffer();

	vd->visplanes = (void*)tempbuf;
	vd->visplanes[0].flatandlight = 0;
	tempbuf += sizeof(*vd->visplanes) * MAXVISPLANES / sizeof(*tempbuf);

/* */
/* plane filling */
/*	 */
	{
		/* the open arrays and the clip bounds are in VIP memory (vbport.h) */
		unsigned short *vram = (unsigned short *)VB_SCRATCH + 2; // padding
		for (i = 0; i < MAXVISPLANES; i++) {
			vd->visplanes[i].open = vram;
			vram += SCREENWIDTH+2;
		}
		vd->segclip = vram;
		vram += MAXOPENINGS;
		if ((uint8_t *)vram > VB_SCRATCH + VB_SCRATCH_SIZE)
			I_Error("VB_SCRATCH_SIZE");
	}

	tempbuf = (unsigned short*)(((intptr_t)tempbuf + 3) & ~3);
	vd->viswalls = (void*)tempbuf;
	tempbuf += sizeof(*vd->viswalls) * MAXWALLCMDS / sizeof(*tempbuf);

	vd->sortedvisplanes = (void *)tempbuf;
	vd->gsortedvisplanes = NULL;

	vd->gsortedsprites = (void *)tempbuf;
	tempbuf += sizeof(*vd->gsortedsprites) * (MAXVISSPRITES+1) / sizeof(*tempbuf);

	vd->vissprites = (void *)vd->viswalls;
	vd->vispsprites = vd->vissprites + MAXVISSPRITES - NUMPSPRITES;

	vd->lastwallcmd = vd->viswalls;			/* no walls added yet */
	vd->lastsegclip = vd->segclip;

	vd->lastvisplane = vd->visplanes + 1;		/* visplanes[0] is left empty */
	vd->visplanes_hash = NULL;

	tempbuf = (unsigned short*)(((intptr_t)tempbuf + 3) & ~3);
	vd->columncache[0] = (uint8_t*)tempbuf;
	tempbuf += sizeof(uint8_t) * COLUMN_CACHE_SIZE * 2 / sizeof(*tempbuf);

	tempbuf = (unsigned short*)(((intptr_t)tempbuf + 3) & ~3);
	vd->columncache[1] = (uint8_t*)tempbuf;
	tempbuf += sizeof(uint8_t) * COLUMN_CACHE_SIZE * 2 / sizeof(*tempbuf);

	if ((byte *)tempbuf > I_WorkBuffer() + I_WorkBufferFree())
		I_Error("VB_WORKBUF_SIZE");

	//I_Error("%d", ((uint16_t *)I_FrameBuffer() + 64*1024-0x100 - tempbuf) * 2);

	I_SetThreadLocalVar(DOOMTLS_FRAMEBUFFER, viewportbuffer);
	I_SetThreadLocalVar(DOOMTLS_COLUMNCACHE, vd->columncache[0]);

	/* */
	/* clear sprites */
	/* */
	vd->vissprite_p = vd->vissprites;
	vd->vispsprite_p = vd->vispsprites;

	vd->vissectors = (volatile sector_t **)vissectors_;
	vd->lastvissector = vd->vissectors;	/* no subsectors visible yet */
	vd->pvissector = vd->vissectors - 1;
	vd->psecthing = NULL;

	vd->planecols = planecols_;

}


void Mars_Sec_R_Setup(void)
{
	Mars_ClearCache();

	if (detailmode != detmode_potato)
		R_SetupPlaneColumns();

	I_SetThreadLocalVar(DOOMTLS_FRAMEBUFFER, viewportbuffer);
	I_SetThreadLocalVar(DOOMTLS_COLUMNCACHE, vd->columncache[1]);
}


//
// Check for a matching visplane in the visplanes array, or set up a new one
// if no compatible match can be found.
//
#define R_PlaneHash(height, lightlevel) \
	((((unsigned)(height) >> 8) + (flatandlight>>16)) ^ (flatandlight&0xffff)) & (NUM_VISPLANES_BUCKETS - 1)

void R_MarkOpenPlane(visplane_t* pl)
{
	unsigned longs = ((unsigned)viewportWidth + 1) >> 1;
	unsigned * open = (unsigned *)pl->open;
	const unsigned v = ((unsigned)OPENMARK << 16) | OPENMARK;
	unsigned i = longs / 2;

	do {
		*open++ = v;
		*open++ = v;
	} while (--i > 0);
}

void R_InitClipBounds(uint32_t *clipbounds)
{
	// initialize the clipbounds array
	uint32_t longs = (uint32_t)(viewportWidth + 1) / 2;
	uint32_t* clip = clipbounds;
	const uint32_t v = ((uint32_t)viewportHeight << 16) | viewportHeight;
	int i = longs / 2;

	do
	{
		*clip++ = v;
		*clip++ = v;
	} while (--i > 0);
}

visplane_t* R_FindPlane(fixed_t height, 
	int flatandlight, int start, int stop)
{
	visplane_t *check, *tail, *next;
	int hash = R_PlaneHash(height, flatandlight);

	tail = vd->visplanes_hash[hash];
	for (check = tail; check; check = next)
	{
		next = check->next;

		if (height == check->height && // same plane as before?
			flatandlight == check->flatandlight)
		{
			if (MARKEDOPEN(check->open[start]))
			{
				// found a plane, so adjust bounds and return it
				if (start < check->minx)
					check->minx = start; // mark the new edge
				if (stop > check->maxx)
					check->maxx = stop;  // mark the new edge
				return check; // use the same one as before
			}
		}
	}

	if (vd->lastvisplane == vd->visplanes + MAXVISPLANES)
		return vd->visplanes;

	// make a new plane
	check = vd->lastvisplane;
	++vd->lastvisplane;

	check->height = height;
	check->flatandlight = flatandlight;
	check->minx = start;
	check->maxx = stop;

	R_MarkOpenPlane(check);

	check->next = tail;
	vd->visplanes_hash[hash] = check;

	return check;
}

void R_BSP (void) __attribute__((noinline));
void R_WallPrep (void) __attribute__((noinline));
void R_SpritePrep (void) __attribute__((noinline));
boolean R_LatePrep (void) __attribute__((noinline));
void R_Cache (void) __attribute__((noinline));
void R_SegCommands (void) __attribute__((noinline));
void R_DrawPlanes (void) __attribute__((noinline));
void R_Sprites (void) __attribute__((noinline));
void R_Update (void) __attribute__((noinline));

/*
==============
=
= R_RenderView
=
==============
*/

extern	boolean	debugscreenactive;


/* the timer only for the benchmark's breakdown (make EXTRA+=-DVB_BENCH_PARTS) */
#if defined(VB_BENCH) && defined(VB_BENCH_PARTS)
#define R_FRT() I_GetFRTCounter()
#else
#define R_FRT() 0
#endif

void R_RenderPlayerView(int displayplayer)
{
	int t_bsp, t_prep, t_segs, t_planes, t_sprites, t_total;
	boolean drawworld = !(players[consoleplayer].automapflags & AF_ACTIVE);
	sector_t *vissectors_[MAXVISSSEC+1];
	// aligned to the SH-2 cache line, so clearing its cache lines touches nothing else
	__attribute__((aligned(16)))
	int16_t planecols_[SCREENWIDTH*2];

	t_total = R_FRT();

	R_Setup(displayplayer, vissectors_+1, planecols_);

	Mars_R_BeginWallPrep(drawworld);

	t_bsp = R_FRT();
	R_BSP();
	t_bsp = R_FRT() - t_bsp;

	Mars_R_EndWallPrep();

	if (!drawworld)
	{
		Mars_R_SecWait();
		return;
	}

	t_prep = R_FRT();
	R_Cache();
	t_prep = R_FRT() - t_prep;

	t_segs = R_FRT();
	R_SegCommands();
	t_segs = R_FRT() - t_segs;

	Mars_ClearCacheLine(&vd->lastsegclip);

	if (vd->lastsegclip - vd->segclip > MAXOPENINGS)
		I_Error("lastsegclip > MAXOPENINGS: %d", vd->lastsegclip - vd->segclip);
	if (vd->lastvissector - vd->vissectors > MAXVISSSEC)
		I_Error("lastvissector > MAXVISSSEC: %d", vd->lastvissector - vd->vissectors);

	t_planes = R_FRT();
	R_DrawPlanes();
	t_planes = R_FRT() - t_planes;

	t_sprites = R_FRT();
	R_SpritePrep();
	R_Sprites();
	t_sprites = R_FRT() - t_sprites;
	I_StereoFinish();
	if (vb_kp) {
		/* stereo: the weapon has no depth, so it goes over both eyes alike */
		I_WeaponBegin();
		R_DrawPlayerSprites();
		I_WeaponEnd();
	}
	
	R_Update();

	t_total = R_FRT() - t_total;

	(void)t_prep;
#ifdef VB_BENCH
	{
		extern int vb_bench[8], ticon;
		if (ticon >= BENCH_FIRST && ticon < BENCH_FIRST + BENCH_FRAMES)
		{
			vb_bench[1] += t_bsp;
			vb_bench[2] += t_segs;
			vb_bench[3] += t_planes;
			vb_bench[4] += t_sprites;
			vb_bench[5] += t_total;
			vb_bench[6]++;
		}
	}
#endif
}

