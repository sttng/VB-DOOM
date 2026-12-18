/*
  CALICO

  Renderer phase 6 - Seg Loop 
*/

#include "r_local.h"
#include "mars.h"

#define MIPSCALE 0x20000
#define LIGHTZSHIFT	10

typedef struct
{
   inpixel_t *data;
   VINT      height;
   VINT      pitch;
   drawcol_t drawcol;
   int       lightofs;      // the texture's nibble, see PLANE_LIGHT
   VINT      runbits;       // log2(height) if drawwallrun can draw it, else 0

   // decals stuff: a mip with decals gets R_DrawDecalColumn as its drawcol
   // and itself as its colormaps (R_DrawSeg sets the TLS colormap to it);
   // the wrapper composites the column, then calls the real drawer
   VINT       texcolnum;     // set by R_DrawSeg before each call
   VINT       lastcol;
   texture_t *tex;
   int8_t    *colormaps;
   uint8_t   *columncache;
   drawcol_t  decaldrawcol;  // the real drawer and colormaps
   int8_t    *decalcolormaps;
   VINT       miplevel;
} drawmip_t;

typedef struct drawtex_s
{
   VINT      maxmip;
   VINT      widthmask;
   fixed_t   texturemid;
   fixed_t   topheight;
   fixed_t   bottomheight;
   struct drawtex_s *next;
   uint8_t   *columncache;
   drawmip_t mip[MIPLEVELS];
} drawtex_t;

typedef struct
{
    viswall_t* segl;
    drawtex_t *first;          // texture list
    int lightmin, lightmax, lightsub, lightcoef;
    fixed_t scalestep;
    fixed_t uoffset, uzstep, uz;
    drawcol_t drawskycol;
#if MIPLEVELS > 1
    // keep within the mov.l @(disp,Rn) range (60 bytes)
    VINT minmip, maxmip;
#endif
    drawtex_t tex[2];

    int skypitch;
    int skylight;
    int8_t *skycolormaps;
    uint16_t skyangle;
    VINT skywidthmask;
   inpixel_t *skydata;
} seglocal_t;

static atomic_flag seg_lock = ATOMIC_FLAG_INIT;

#define R_LockSeg() do { while (atomic_flag_test_and_set(&seg_lock)); } while (0)
#define R_UnlockSeg() do { atomic_flag_clear(&seg_lock); } while (0)

static void R_DrawSeg(seglocal_t *lseg, unsigned short *restrict clipbounds) ATTR_DATA_CACHE_ALIGN __attribute__((noinline));
static void R_DrawSegSky(seglocal_t *lseg, unsigned short *restrict clipbounds) ATTR_DATA_CACHE_ALIGN __attribute__((noinline));
static void R_SetupDrawTexture(drawtex_t *drawtex, texture_t *tex, fixed_t texturemid, fixed_t topheight, fixed_t bottomheight) ATTR_DATA_CACHE_ALIGN;
static void R_DrawDecalColumn(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
    fixed_t fracstep, inpixel_t *dc_source, int dc_texheight) ATTR_DATA_CACHE_ALIGN __attribute__((noinline));
void R_SegCommands(void) ATTR_DATA_CACHE_ALIGN __attribute__((noinline));

#if MIPLEVELS == 1
//
// Main seg drawing loop, in two passes. The first works out each column's
// depth, light, texture column, 1/scale and the rows each texture shows (a
// segcol_t), without calls, its values in registers. The second draws a
// texture at a time, its fields in registers: all its columns in one
// drawwallrun call where it can, else column by column. The result equals
// one pass: a column's two textures cover different rows.
//
static void R_DrawSeg(seglocal_t *lseg, unsigned short *restrict clipbounds)
{
    viswall_t* segl = lseg->segl;
    const int start = segl->start;
    const int stop = segl->stop;
    const fixed_t kw = vb_kw;
    drawtex_t *tex;
    fixed_t h0 = 0, h1 = 0, h2 = 0, h3 = 0;
    int ntex = 0;
    segcol_t cols[stop - start + 1];

    if ((tex = lseg->first) != NULL)
    {
        h0 = tex->topheight, h1 = tex->bottomheight, ntex = 1;
        if ((tex = tex->next) != NULL)
            h2 = tex->topheight, h3 = tex->bottomheight, ntex = 2;
    }

    {
        fixed_t scalefrac = segl->scalefrac;
        const fixed_t scalestep = lseg->scalestep;
        fixed_t uz = lseg->uz;
        const fixed_t uzstep = lseg->uzstep, uoffset = lseg->uoffset;
        const int lightcoef = lseg->lightcoef, lightsub = lseg->lightsub;
        const int lightmin = lseg->lightmin, lightmax = lseg->lightmax;
        const int dmax = vb_dmax;
        const int cy = centerY;
        // texturelight | colnum, the segcolmask value (texturelight is a multiple of 256)
        unsigned lightcol = lseg->lightmax;
        uint16_t *restrict segcolmask = (segl->actionbits & AC_MIDTEXTURE) ? (segl->clipbounds + 1) + stop - start : NULL;
        // without 3D the depth stays as it is
        const uint8_t depth0 = vb_dw0;
        segcol_t *c = cols;
        int x = start;

        do {
            const unsigned clip = clipbounds[x];
            unsigned iscale;
            fixed_t u;

            c->depth = depth0;
            if (kw)
            {
                int d = MulHigh(scalefrac, kw);
                if (d > dmax)
                    d = dmax;
                c->depth = d;
            }

            if (lightcoef != 0)
            {
                // calc light level
                int texturelight = lightsub - FixedMul(scalefrac, lightcoef);
                if (texturelight < lightmin)
                    texturelight = lightmin;
                if (texturelight > lightmax)
                    texturelight = lightmax;
                texturelight = texturelight >> FRACBITS;
                texturelight <<= 8;
                lightcol = texturelight;
            }

            iscale = 0xffffffffu / scalefrac;

            // calculate texture offset: only bits 16..23 are used, so the
            // product may wrap
            u = FixedMul(uz, (int)iscale);
            uz += uzstep;
            u = ((unsigned)(uoffset + u) >> FRACBITS) & 0xff; // colnum
            lightcol = (lightcol & ~0xff) | u;

            if (segcolmask)
                segcolmask[x] = lightcol;

            c->iscale = iscale;
            c->lightcol = lightcol;

            if (ntex)
            {
                const int floorclipx = clip & 0x00ff, ceilingclipx = clip >> 8;
                fixed_t top, bottom;

                top = cy - MulHigh(scalefrac, h0);
                if (top < ceilingclipx)
                    top = ceilingclipx;
                bottom = cy - MulHigh(scalefrac, h1);
                if (bottom > floorclipx)
                    bottom = floorclipx;
                c->rows[0] = top < bottom ? top | (bottom << 8) : 0;

                if (ntex > 1)
                {
                    top = cy - MulHigh(scalefrac, h2);
                    if (top < ceilingclipx)
                        top = ceilingclipx;
                    bottom = cy - MulHigh(scalefrac, h3);
                    if (bottom > floorclipx)
                        bottom = floorclipx;
                    c->rows[1] = top < bottom ? top | (bottom << 8) : 0;
                }
            }

            scalefrac += scalestep;
            c++;
        } while (++x <= stop);
    }

    {
        const int cy = centerY;
        int t = 0;

        for (tex = lseg->first; tex; tex = tex->next, t++)
        {
            drawmip_t *const mip = tex->mip;
            const int widthmask = tex->widthmask;
            const fixed_t texturemid = tex->texturemid;
            inpixel_t *const data = mip->data;
            const int pitch = mip->pitch, height = mip->height;
            const int lightofs = mip->lightofs;
            const drawcol_t drawcol = mip->drawcol;
            const segcol_t *c = cols;
            int x = start;

            if (mip->runbits && drawwallrun)
            {
                wallrun_t run;
                run.data = data;
                run.texturemid = texturemid;
                run.lightofs = lightofs;
                run.texnum = t;
                run.heightbits = mip->runbits;
                run.widthmask = widthmask;
                drawwallrun(cols, start, stop - start + 1, &run);
                continue;
            }

            // only R_DrawDecalColumn reads it, and it puts it back
            I_SetThreadLocalVar(DOOMTLS_COLORMAP, mip->colormaps);
            do {
                const unsigned rows = c->rows[t];
                if (rows)
                {
                    const int top = rows & 0xff, bottom = rows >> 8;
                    const unsigned iscale = c->iscale, lightcol = c->lightcol;
                    const VINT texcolnum = lightcol & widthmask;

                    vb_dw0 = c->depth;
                    mip->texcolnum = texcolnum;

                    drawcol(x, top, bottom-1, (lightcol & ~0xff) + lightofs,
                        texturemid - (cy - top) * iscale, iscale, data + texcolnum * pitch, height);
                }
                c++;
            } while (++x <= stop);
        }
    }

    // the depth of the last column stays for what is drawn next
    vb_dw0 = cols[stop - start].depth;
}
#else
//
// Main seg drawing loop
//
static void R_DrawSeg(seglocal_t *lseg, unsigned short *restrict clipbounds)
{
    viswall_t* segl = lseg->segl;
    fixed_t scalefrac = segl->scalefrac;
    fixed_t uz = lseg->uz;
    // texturelight | colnum, the segcolmask value (texturelight is a multiple of 256)
    unsigned lightcol = lseg->lightmax;
    const int start = segl->start;
    const int stop = segl->stop;
    int x;
    drawtex_t *tex;
    uint16_t *restrict segcolmask = (segl->actionbits & AC_MIDTEXTURE) ? (segl->clipbounds + 1) + stop - start : NULL;
#if MIPLEVELS > 1
    unsigned miplevel = 0;

    // scale is linear in x, so miplevel is monotonic and its extremes are
    // at the first and the last column: maxmip holds the first one until
    // the loop is done
    lseg->maxmip = -1;
#endif

    x = start;
    do {
        fixed_t u;
        unsigned clip;
        unsigned iscale;
        fixed_t scale = scalefrac;
        // ceilingclipx and floorclipx, unpacked per texture
        clip = clipbounds[x];
        if (vb_kw)
            VB_SetDepth(MulHigh(scalefrac, vb_kw));

        //
        // texture only stuff
        //
        if (lseg->lightcoef != 0)
        {
            // calc light level
            int texturelight = lseg->lightsub - FixedMul(scalefrac, lseg->lightcoef);
            if (texturelight < lseg->lightmin)
                texturelight = lseg->lightmin;
            if (texturelight > lseg->lightmax)
                texturelight = lseg->lightmax;
            texturelight = texturelight >> FRACBITS;
            texturelight <<= 8;
            lightcol = texturelight;
        }

        iscale = 0xffffffffu / scale;

        // calculate texture offset: only bits 16..23 are used, so the
        // product may wrap
        u = FixedMul(uz, (int)iscale);
        uz += lseg->uzstep;
        u = ((unsigned)(lseg->uoffset + u) >> FRACBITS) & 0xff; // colnum
        lightcol = (lightcol & ~0xff) | u;

        if (segcolmask)
            segcolmask[x] = lightcol;

#if MIPLEVELS > 1
        // other texture drawing info
        miplevel = iscale / MIPSCALE;
        if ((int)lseg->maxmip < 0)
            lseg->maxmip = miplevel;
#endif

        //
        // draw the textures
        //
        tex = lseg->first;
        if (tex)
        do {
            fixed_t top, bottom;
            int floorclipx = clip & 0x00ff, ceilingclipx = clip >> 8;

            top = MulHigh(scalefrac, tex->topheight);
            bottom = MulHigh(scalefrac, tex->bottomheight);

            top = centerY - top;
            if (top < ceilingclipx)
                top = ceilingclipx;

            bottom = centerY - bottom;
            if (bottom > floorclipx)
                bottom = floorclipx;

            // column has no length?
            if (top < bottom)
            {
                VINT texcolnum, mipcolnum;
#if MIPLEVELS > 1
                unsigned m = miplevel;
#endif
                unsigned texiscale = iscale;
                drawmip_t *mip;
                fixed_t frac;
                inpixel_t* src;

                texcolnum = lightcol & tex->widthmask;
                mipcolnum = texcolnum;
                frac = tex->texturemid - (centerY - top) * iscale;
                mip = tex->mip;

#if MIPLEVELS > 1
                if (m > (unsigned)tex->maxmip)
                    m = tex->maxmip;
                if (m > 0) {
                    unsigned i = m;
                    do {
                        frac >>= 1;
                        mipcolnum >>= 1;
                        texiscale >>= 1;
                        mip++;
                        // keep GCC from folding the increments into mip + m*28 (mul.l)
                        // and from spilling frac to the stack on every iteration
                        __asm volatile ("" : "+r" (mip), "+r" (frac), "+r" (texiscale), "+r" (mipcolnum));
                    } while (--i);
                }
#endif
                src = mip->data + mipcolnum * mip->pitch;

                mip->texcolnum = texcolnum;
                I_SetThreadLocalVar(DOOMTLS_COLORMAP, mip->colormaps);

                mip->drawcol(x, top, bottom-1, (lightcol & ~0xff) + mip->lightofs, frac, texiscale, src, mip->height);
            }
        } while ((tex = tex->next) != NULL);

        scalefrac += lseg->scalestep;
    } while (++x <= stop);

#if MIPLEVELS > 1
    {
        // miplevel is now the last column's
        unsigned lo = lseg->maxmip, hi = miplevel;
        if (lo > hi)
            lo = miplevel, hi = lseg->maxmip;
        if (lo > MIPLEVELS)
            lo = MIPLEVELS;
        lseg->minmip = lo;
        lseg->maxmip = hi;
    }
#endif
}

#endif

//
// The drawcol of mips with decals (numdecals > 0): composites the column into
// the mip's column cache unless it is already there, then calls the real
// drawer. R_DrawSeg has set the TLS colormap to the mip itself and
// mip->texcolnum to the texture column.
//
static void R_DrawDecalColumn(int dc_x, int dc_yl, int dc_yh, int light, fixed_t frac,
    fixed_t fracstep, inpixel_t *dc_source, int dc_texheight)
{
    drawmip_t *mip;
    int texcolnum;

    I_GetThreadLocalVar(DOOMTLS_COLORMAP, mip);
    texcolnum = mip->texcolnum;

    if (mip->lastcol == texcolnum)
    {
        dc_source = mip->columncache;
    }
    else if (R_CompositeColumn(texcolnum, mip->tex, dc_source, mip->columncache,
        dc_texheight, mip->miplevel))
    {
        dc_source = mip->columncache;
        mip->lastcol = texcolnum;
    }

    I_SetThreadLocalVar(DOOMTLS_COLORMAP, mip->decalcolormaps);
    mip->decaldrawcol(dc_x, dc_yl, dc_yh, light, frac, fracstep, dc_source, dc_texheight);
#if MIPLEVELS == 1
    // R_DrawSeg sets it once for all the columns of a texture
    I_SetThreadLocalVar(DOOMTLS_COLORMAP, mip);
#endif
}

//
// Main seg drawing loop
//
static void R_DrawSegSky(seglocal_t *lseg, unsigned short *restrict clipbounds)
{
    viswall_t* segl = lseg->segl;

    fixed_t scalefrac = segl->scalefrac;
    fixed_t scalestep;

    const fixed_t ceilingheight = FROMHEIGHT16(segl->ceilingheight);
    const int start = segl->start;
    const int stop = segl->stop;
    int x;


    //
    // sky mapping
    //
    I_SetThreadLocalVar(DOOMTLS_COLORMAP, lseg->skycolormaps);
    VB_SetDepth(0);     // at infinity

    scalefrac = FixedMul(scalefrac, ceilingheight);
    scalestep = FixedMul(segl->scalestep, ceilingheight);

    const drawcollist_t list = lseg->drawskycol == drawcol ? drawcollist : NULL;
    colitem_t items[MAXCOLITEMS], *item = items;

    x = start;
    do {
        fixed_t scale2;
        int floorclipx, ceilingclipx;
        int top, bottom;

        scale2 = scalefrac;
        scalefrac += scalestep;

        ceilingclipx = clipbounds[x];
        floorclipx = ceilingclipx & 0x00ff;
        ceilingclipx = (unsigned)ceilingclipx >> 8;

        top = ceilingclipx;
        bottom = scale2>>FRACBITS;
        bottom = centerY - bottom;
        if (bottom > floorclipx)
            bottom = floorclipx;

        if (top < bottom)
        {
            unsigned colnum;

            colnum = ((uint16_t)(lseg->skyangle + xtoviewangle[x]) >> (ANGLETOSKYSHIFT-FRACBITS)) & lseg->skywidthmask;

            inpixel_t* data = lseg->skydata + colnum * lseg->skypitch;
            if (list)
            {
                item->src = data, item->frac = (top * 18204) << 2;
                item->x = x, item->top = top, item->bottom = bottom - 1;
                if (++item == items + MAXCOLITEMS)
                    list(items, MAXCOLITEMS, lseg->skylight, FRACUNIT + 7281), item = items;
            }
            else
                lseg->drawskycol(x, top, --bottom, lseg->skylight, (top * 18204) << 2, FRACUNIT + 7281, data, 128);
        }
    } while (++x <= stop);

    if (item > items)
        list(items, item - items, lseg->skylight, FRACUNIT + 7281);

    I_SetThreadLocalVar(DOOMTLS_COLORMAP, dc_colormaps);
}

static void R_SetupDrawTexture(drawtex_t *drawtex, texture_t *tex, 
    fixed_t texturemid, fixed_t topheight, fixed_t bottomheight)
{
    int j;
    int width = tex->width, height = tex->height;
    uint8_t *columncache = drawtex->columncache;
    int mipwidth, mipheight;
    int numdecals;

    // colnum is 0..255, so R_DrawSeg can mask texturelight | colnum directly
    drawtex->widthmask = (width-1) & 0xff;
    drawtex->topheight = FROMHEIGHT16(topheight);
    drawtex->bottomheight = FROMHEIGHT16(bottomheight);
    drawtex->texturemid = FROMHEIGHT16(texturemid);
#if MIPLEVELS > 1
    drawtex->maxmip = !texmips ? 0 : tex->mipcount-1;
#else
    drawtex->maxmip = 0;
#endif

    if (drawtex->mip[0].tex == tex)
        return;

    mipwidth = width;
    mipheight = height;
    j = 0;
    do {
        drawmip_t *mip = &drawtex->mip[j];

        mip->tex = tex;
        mip->height = mipheight;
        mip->pitch = mipheight;
        mip->data = tex->data[j];
        mip->lightofs = tex->lightofs;
        mip->drawcol = (mipheight & (mipheight - 1)) ? drawcolnpo2 : drawcol;
        mip->colormaps = dc_colormaps;
        mipwidth >>= 1, mipheight >>= 1;
        if (mipwidth < 1)
            mipwidth = 1;
        if (mipheight < 1)
            mipheight = 1;

        // decals stuff
        mip->lastcol = -1;
        mip->columncache = columncache;
        columncache += mip->height;

        numdecals = tex->decals & 0x3;
        if (R_InTexCache(&r_texcache, mip->data) == 1) {
            numdecals = 0;
            mip->colormaps = dc_colormaps;
        } else if (!numdecals && tex->colormaps != NULL) {
            mip->drawcol = (mipheight & (mipheight - 1)) ? draw4bcolnpo2 : draw4bcol;
            mip->colormaps = tex->colormaps;
            mip->pitch /= 2;
            if (mip->pitch < 1)
                mip->pitch = 1;
        }

        if (numdecals > 0) {
            // composite the columns first, see R_DrawDecalColumn
            mip->decaldrawcol = mip->drawcol;
            mip->decalcolormaps = mip->colormaps;
            mip->drawcol = R_DrawDecalColumn;
            mip->colormaps = (int8_t *)mip;
            mip->miplevel = j;
        }

        // drawwallrun takes plain columns of a power of two height (drawcol,
        // which wraps them by itself; 2..256) stored one after the other
        mip->runbits = 0;
        if (mip->drawcol == drawcol && mip->pitch == mip->height &&
            mip->height >= 2 && mip->height <= 256)
        {
            int bits = 1;
            while ((1 << bits) < mip->height)
                bits++;
            mip->runbits = bits;
        }
    } while (++j <= drawtex->maxmip);
}

void R_SegCommands(void)
{
    int i;
    viswall_t *segl, *last;
    seglocal_t lseg;
    drawtex_t* toptex, * bottomtex;
    int extralight;
    uint32_t clipbounds_[SCREENWIDTH / 2 + 1];
    uint16_t *clipbounds = (uint16_t *)clipbounds_;
    volatile int8_t *addedsegs = (volatile int8_t *)&MARS_SYS_COMM6;
    volatile uint8_t *readysegs = (volatile uint8_t *)addedsegs + 1;

    // initialize the clipbounds array
    R_InitClipBounds(clipbounds_);

    D_memset(&lseg, 0, sizeof(lseg));

    toptex = &lseg.tex[0];
    bottomtex = &lseg.tex[1];

    // sky setup
    lseg.skywidthmask = skytexture.width-1;
    lseg.skycolormaps = dc_colormaps;
    lseg.skypitch = 128;
    lseg.drawskycol = drawcol;
    lseg.skyangle = vd->viewangle >> FRACBITS;
    lseg.skydata = skydata;
    lseg.skylight = skylightofs;
    if (skytexture.depth == 2) {
        lseg.skypitch = 64;
        lseg.drawskycol = draw4bcol;
		// 4-bit skies have a custom colormap appended at the end of the file
        lseg.skycolormaps = (int8_t *)skydata + (unsigned)skytexture.width*64;
    }

    I_GetThreadLocalVar(DOOMTLS_COLUMNCACHE, toptex->columncache);
    bottomtex->columncache = toptex->columncache + COLUMN_CACHE_SIZE;
    bottomtex->next = NULL;

    extralight = vd->extralight;
    last = vd->lastwallcmd;
    i = 0;

    for (segl = vd->viswalls; segl < last; segl++)
    {
        int seglight;
        int actionbits;

        if (*addedsegs == -1)
            return; // the other cpu is done drawing segments, so should we
        while (*readysegs <= i) {
            SH2_Delay64();
            continue;
        }
        i++;

        R_LockSeg();
        actionbits = *(volatile short *)&segl->actionbits;
        if (actionbits & AC_DRAWN || !(actionbits & (AC_TOPTEXTURE | AC_BOTTOMTEXTURE | AC_MIDTEXTURE | AC_ADDSKY))) {
            R_UnlockSeg();
            goto post_draw;
        } else {
            segl->actionbits = actionbits|AC_DRAWN;
            R_UnlockSeg();
        }

        lseg.segl = segl;
#if MIPLEVELS > 1
        lseg.minmip = MIPLEVELS;
        lseg.maxmip = 0;
#endif

        if (vd->fixedcolormap)
        {
            lseg.lightmin = lseg.lightmax = vd->fixedcolormap;
            lseg.lightcoef = 0;
        }
        else
        {
            seglight = segl->seglightlevel & 0xff;
            seglight += (int8_t)((unsigned)segl->seglightlevel >> 8);
            if (seglight < 0)
                seglight = 0;
            lseg.lightmax = seglight;
            lseg.lightmax += extralight;
            if (lseg.lightmax > 255)
                lseg.lightmax = 255;

            seglight = seglight - (255 - seglight - seglight/2) * 2;
            seglight += extralight;
            if (seglight < MINLIGHT)
                seglight = MINLIGHT;
            if (seglight > lseg.lightmax)
                seglight = lseg.lightmax;
            lseg.lightmin = seglight;
            lseg.lightcoef = 0;

            if (lseg.lightmin != lseg.lightmax)
            {
                int light1, light2;

                lseg.lightmin <<= FRACBITS;
                lseg.lightmax <<= FRACBITS;
                lseg.lightcoef = (unsigned)(lseg.lightmax - lseg.lightmin) / (800 - 160);
                lseg.lightsub = 160 * lseg.lightcoef;
                lseg.lightcoef <<= LIGHTZSHIFT;

                // calculate lighting values at both end points
                // if they are the same, disable gradient lighting

                light1 = FixedMul(segl->scalefrac, lseg.lightcoef) - lseg.lightsub;
                if (light1 < lseg.lightmin)
                    light1 = lseg.lightmin;
                else if (light1 > lseg.lightmax)
                    light1 = lseg.lightmax;

                light2 = FixedMul(segl->scale2, lseg.lightcoef) - lseg.lightsub;
                if (light2 < lseg.lightmin)
                    light2 = lseg.lightmin;
                else if (light2 > lseg.lightmax)
                    light2 = lseg.lightmax;

                if (light1 == light2)
                {
                    lseg.lightcoef = 0;
                    lseg.lightmax = HWLIGHT((unsigned)light1>>FRACBITS);
                }
                else
                {
                    int t;

                    // perform HWLIGHT calculations on the coefficients
                    // to reduce the number of calculations we will do
                    // later per column
                    t = lseg.lightmax;
                    lseg.lightmax = -lseg.lightmin;
                    lseg.lightmin = -t;

                    if (lseg.lightmax > 0)
                        lseg.lightmax = 0;

                    lseg.lightsub += 255 * FRACUNIT;
                    lseg.lightmax += 255 * FRACUNIT;
                    lseg.lightmin += 255 * FRACUNIT;

                    lseg.lightcoef = (unsigned)lseg.lightcoef >> 3;
                    lseg.lightsub = (unsigned)lseg.lightsub >> 3;
                    lseg.lightmax = (unsigned)lseg.lightmax >> 3;
                    lseg.lightmin = (unsigned)lseg.lightmin >> 3;
                }
            }
            else
            {
                lseg.lightmax = HWLIGHT((unsigned)lseg.lightmax);
            }
        }

        if (actionbits & AC_TOPTEXTURE)
        {
            R_SetupDrawTexture(toptex, &textures[segl->t_texturenum],
                segl->t_texturemid, segl->t_topheight, segl->t_bottomheight);
        }

        if (actionbits & AC_BOTTOMTEXTURE)
        {
            R_SetupDrawTexture(bottomtex, &textures[segl->b_texturenum],
                segl->b_texturemid, segl->b_topheight, segl->b_bottomheight);
        }

        // top, then bottom texture
        toptex->next = (actionbits & AC_BOTTOMTEXTURE) ? bottomtex : NULL;
        lseg.first = (actionbits & AC_TOPTEXTURE) ? toptex : toptex->next;

        if ((actionbits & (AC_TOPTEXTURE|AC_BOTTOMTEXTURE|AC_MIDTEXTURE)) != 0)
        {
            lseg.scalestep = segl->scalestep;
            lseg.uoffset = segl->uoffset;
            lseg.uzstep = segl->uzstep;
            lseg.uz = segl->uzstart;
            R_DrawSeg(&lseg, clipbounds);
        }

        if ((actionbits & AC_ADDSKY) != 0)
            R_DrawSegSky(&lseg, clipbounds);

        *(int16_t *)&segl->miplevels[0] = 0;
#if MIPLEVELS > 1
        if (lseg.maxmip >= MIPLEVELS)
            lseg.maxmip = MIPLEVELS-1;
        segl->miplevels[0] = lseg.minmip;
        segl->miplevels[1] = lseg.maxmip;
#endif

post_draw:
        if(actionbits & (AC_NEWFLOOR|AC_NEWCEILING) && segl + 1 < last)
        {
            unsigned w = segl->stop - segl->start + 1;
            short *restrict src = (short *)segl->clipbounds + segl->start;
            short *restrict dst = (short *)clipbounds + segl->start;

            do {
                *dst = *src, src++, dst++;
            } while (--w);
        }
    }

    // mark all segments as rendered
    *addedsegs = -1;
}


void Mars_Sec_R_SegCommands(void)
{
    Mars_ClearCache();

    R_SegCommands();
}


