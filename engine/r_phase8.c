/*
  CALICO

  Renderer phase 8 - Sprites
*/

#include "r_local.h"
#include <stdlib.h>

// everything I_DrawSpriteCols and I_DrawMaskedCols need
typedef struct drawsprargs_s
{
   fixed_t    xfrac;
   fixed_t    fracstep;
   fixed_t    spryscale;
   patch_t   *patch;
   inpixel_t *pixels;
   drawcol_t  dcol;
   int16_t    texturemid;
   int16_t    colormap;
   int16_t    widthmask;
   uint16_t  *maskedcol;
   fixed_t    scalefrac;
   fixed_t    scalestep;
   int        lightofs;   // masked segs: the texture's nibble, see PLANE_LIGHT
} drawsprargs_t;

static boolean R_SegBehindPoint(viswall_t *viswall, int dx, int dy);
void R_DrawMaskedSegRange(viswall_t *seg, int x, int stopx);
void R_DrawVisSprite(vissprite_t* vis, unsigned short* spropening, int x, int stopx);
static void R_ClipVisSprite(vissprite_t *vis, unsigned short *spropening, int x1, int x2,
   viswall_t **walls, const uint16_t *spans);
static void R_DrawSortedSprites(int* sortedsprites);
static void R_DrawPSprites(void);
void R_Sprites(void) __attribute__((noinline));

void I_DrawSpriteColsC(drawsprargs_t *drawargs, int x, int stopx, unsigned short *spropening);
void I_DrawMaskedColsC(drawsprargs_t *drawargs, int x, int stopx, unsigned short *spropening);

//
// A patch column cursor: column col's first post and pixels. The posts and
// pixels run on from column to column, so the cursor steps to a column
// nearby, or else starts from the column's checkpoint
//
typedef struct
{
   int           col;
   const post_t *post;
   int           pix;
} colcursor_t;

static inline __attribute__((always_inline)) void R_SeekColumn(const patch_t *patch, colcursor_t *cur, int col)
{
   const int groupmask = (1 << SPR_GROUPSHIFT) - 1;
   int n = col - cur->col;
   int p;

   if (!n)
      return;
   // forward into another group, or back past the column's checkpoint
   if (n > 0 ? (col ^ cur->col) >> SPR_GROUPSHIFT : -n > (col & groupmask))
   {
      const unsigned short *g = patch->groups + 2 * (col >> SPR_GROUPSHIFT);
      cur->post = (const post_t *)((const byte *)patch + g[0]);
      cur->pix = g[1];
      n = col & groupmask;
   }
   cur->col = col;
   for (; n > 0; n--)   // forward past a column's posts
   {
      do {
         p = *cur->post++;
         cur->pix += POST_LENGTH(p);
      } while (!POST_LAST(p));
   }
   for (; n < 0; n++)   // back over the previous column's, to the last post before them
   {
      const post_t *e = cur->post - 1;
      p = *e;
      do {
         cur->pix -= POST_LENGTH(p);
         p = *--e;
      } while (!POST_LAST(p));
      cur->post = e + 1;
   }
}

//
// For each column x in [x, stopx) not yet drawn (maskedcol[x] !=
// OPENMARK): mark it drawn, read the opening, walk the patch posts and call
// dcol(x, top, bottom, light, frac, iscale, src, 128); the scale changes
// per column
//
void I_DrawMaskedColsC(drawsprargs_t *drawargs, int x, int stopx, unsigned short *spropening)
{
   fixed_t       scalefrac  = drawargs->scalefrac;
   const fixed_t scalestep  = drawargs->scalestep;
   patch_t      *patch      = drawargs->patch;
   inpixel_t    *pixels     = drawargs->pixels;
   drawcol_t     dcol       = drawargs->dcol;
   const fixed_t texturemid = FROMHEIGHT16(drawargs->texturemid);
   const int     widthmask  = drawargs->widthmask;
   uint16_t     *maskedcol  = drawargs->maskedcol;
   const int     lightofs   = drawargs->lightofs;
   colcursor_t   cur;

   cur.col = -1;
   do
   {
      const int masked       = maskedcol[x];
      const fixed_t spryscale = scalefrac;
      if (vb_kw)
         VB_SetDepth(MulHigh(spryscale, vb_kw));
      const unsigned open    = spropening[x];
      const int topclip      = open >> 8;
      const int bottomclip   = (open & 0xff) - 1;
      const post_t *posts;
      inpixel_t *src;
      int post;
      fixed_t sprtop, iscale, fracbase;
      int light;

      scalefrac += scalestep;

      if (masked == OPENMARK)
         continue;
      maskedcol[x] = OPENMARK;

      // column is fully covered: don't touch the patch data at all
      if (topclip > bottomclip)
         continue;

      light = (masked & OPENMARK) + lightofs;

      // the column's posts and pixels
      R_SeekColumn(patch, &cur, masked & widthmask);
      posts = cur.post;
      post = *posts;
      if (POST_EMPTY(post))
         continue;
      src = pixels + cur.pix;

      sprtop   = centerYFrac - FixedMul(texturemid, spryscale);
      iscale   = 0xffffffffu / spryscale;
      fracbase = FixedMul(-sprtop, iscale);

      do {
         const int topdelta = post & 0xff;
         const int count    = POST_LENGTH(post);
         int top    = topdelta * spryscale + sprtop;
         int bottom = count * spryscale + top;
         fixed_t frac;

         top = (top + FRACUNIT - 1) >> FRACBITS;
         bottom = (bottom - 1) >> FRACBITS;

         // posts go from top to bottom: once a post starts below the
         // opening, so do all the posts that follow it
         if (top > bottomclip)
            break;

         // clip to bottom
         if (bottom > bottomclip)
            bottom = bottomclip;

         // clip to top
         if (topclip > top)
            top = topclip;

         // nothing left of the post after clipping
         if (top <= bottom)
         {
            // The texture position is measured from the top of the column, not
            // from the post's first screen row, so that posts that touch are
            // drawn exactly like a single post
            // fracbase + top * iscale is FixedMul((top << FRACBITS) - sprtop, iscale)
            frac = fracbase + top * iscale - (topdelta << FRACBITS);
            if (frac < 0)
               frac = 0;

            dcol(x, top, bottom, light, frac, iscale, src, 128);
         }

         if (POST_LAST(post))
            break;
         src += count;
         post = *++posts;
      } while (1);
   } while (++x < stopx);
}

void I_DrawSpriteColsC(drawsprargs_t *drawargs, int x, int stopx, unsigned short *spropening)
{
   fixed_t       xfrac     = drawargs->xfrac;
   const fixed_t fracstep  = drawargs->fracstep;
   const fixed_t spryscale = drawargs->spryscale;
   patch_t      *patch     = drawargs->patch;
   inpixel_t    *pixels    = drawargs->pixels;
   drawcol_t     dcol      = drawargs->dcol;
   const fixed_t sprtop    = centerYFrac - FixedMul(FROMHEIGHT16(drawargs->texturemid), spryscale);
   const int     light     = drawargs->colormap;
   const fixed_t iscale    = FixedRecip(spryscale); // CALICO_FIXME: -1 in GAS... test w/o.
   const fixed_t fracbase  = FixedMul(-sprtop, iscale);
   unsigned short *opening = spropening + x;
   const drawcollist_t list = dcol == drawcol ? drawcollist : NULL;
   colitem_t items[MAXCOLITEMS], *item = items;
   colcursor_t cur;

   cur.col = -1;
   do
   {
      const unsigned open    = *opening++;
      const int topclip      = open >> 8;
      const int bottomclip   = (open & 0xff) - 1;
      const int colnum       = xfrac >> FRACBITS;
      const post_t *posts;
      inpixel_t *src;
      int post;

      xfrac += fracstep;

      // column is fully covered: don't touch the patch data at all
      if (topclip > bottomclip)
         continue;

      // the column's posts and pixels
      R_SeekColumn(patch, &cur, colnum);
      posts = cur.post;
      post = *posts;
      if (POST_EMPTY(post))
         continue;
      src = pixels + cur.pix;

      do {
         const int topdelta = post & 0xff;
         const int count    = POST_LENGTH(post);
         int top    = topdelta * spryscale + sprtop;
         int bottom = count * spryscale + top;
         fixed_t frac;

         top = (top + FRACUNIT - 1) >> FRACBITS;
         bottom = (bottom - 1) >> FRACBITS;

         // posts go from top to bottom: once a post starts below the
         // opening, so do all the posts that follow it
         if (top > bottomclip)
            break;

         // clip to bottom
         if (bottom > bottomclip)
            bottom = bottomclip;

         // clip to top
         if (topclip > top)
            top = topclip;

         // nothing left of the post after clipping
         if (top <= bottom)
         {
            // The texture position is measured from the top of the column, not
            // from the post's first screen row, so that posts that touch are
            // drawn exactly like a single post
            // fracbase + top * iscale is FixedMul((top << FRACBITS) - sprtop, iscale)
            frac = fracbase + top * iscale - (topdelta << FRACBITS);
            if (frac < 0)
               frac = 0;

            if (list)
            {
               item->src = src, item->frac = frac;
               item->x = x, item->top = top, item->bottom = bottom;
               if (++item == items + MAXCOLITEMS)
                  list(items, MAXCOLITEMS, light, iscale), item = items;
            }
            else
               dcol(x, top, bottom, light, frac, iscale, src, 128);
         }

         if (POST_LAST(post))
            break;
         src += count;
         post = *++posts;
      } while (1);
   } while (++x < stopx);

   if (item > items)
      list(items, item - items, light, iscale);
}


void R_DrawMaskedSegRange(viswall_t *seg, int x, int stopx)
{
   drawsprargs_t drawargs;
   texture_t *texture;

   if (x > stopx)
      return;

   texture = &textures[seg->m_texturenum];
   if (texture->lumpnum < firstsprite || texture->lumpnum >= firstsprite + numsprites)
      return;

   drawargs.patch      = W_POINTLUMPNUM(texture->lumpnum);
   drawargs.pixels     = /*W_POINTLUMPNUM(texture->lumpnum+1)*/texture->data[0];
   drawargs.dcol       = drawcol;
   drawargs.texturemid = seg->m_texturemid;
   drawargs.widthmask  = texture->width - 1;
   drawargs.maskedcol  = seg->clipbounds + (seg->stop - seg->start + 1);
   drawargs.scalestep  = seg->scalestep;
   drawargs.scalefrac  = seg->scalefrac + (x - seg->start) * seg->scalestep;
   drawargs.lightofs   = texture->lightofs;

   I_DrawMaskedCols(&drawargs, x, stopx + 1, seg->clipbounds);
}

//
// Draw columns x..stopx (inclusive) of the sprite; the caller clips the
// range to its part of the screen
//
void R_DrawVisSprite(vissprite_t *vis, unsigned short *spropening, int x, int stopx)
{
   drawsprargs_t drawargs;

   if (x > stopx)
      return;

   drawargs.xfrac      = vis->startfrac + (x - vis->x1) * vis->xiscale;
   drawargs.fracstep   = vis->xiscale;

   drawargs.patch      = W_POINTLUMPNUM(vis->patchnum);
   drawargs.pixels     = R_CheckSpritePixels(vis->patchnum);
   drawargs.spryscale  = vis->yscale;
   drawargs.dcol       = vis->colormap < 0 ? drawfuzzcol : drawcol;
   drawargs.texturemid = vis->texturemid;
   drawargs.colormap   = (vis->colormap < 0 ? -vis->colormap : vis->colormap) + R_SpriteLightOfs(vis->patchnum);

   if (vb_ks)
      VB_SetDepth(MulHigh(vis->xscale, vb_ks));
   I_DrawSpriteCols(&drawargs, x, stopx + 1, spropening);
}

//
// Compare the vissprite to a viswall. Similar to R_PointOnSegSide, but less accurate.
//
static boolean R_SegBehindPoint(viswall_t *viswall, int dx, int dy)
{
   fixed_t x1, y1, sdx, sdy;
   mapvertex_t *v1 = &viswall->v1, *v2 = &viswall->v2;

   x1  = v1->x;
   y1  = v1->y;
   sdx = v2->x;
   sdy = v2->y;

   sdx -= x1;
   sdy -= y1;

   dx  -= x1;
   dy  -= y1;

   dx  *= sdy;
   sdx *=  dy;

   return (sdx < dx);
}

//
// Clip columns x1..x2 (inclusive) of a sprite to the openings created by
// walls; the caller clips the range to its part of the screen. spans has
// each wall's columns, start | stop << 8, next to each other: most walls
// don't meet the sprite, and need no more than that. The last, for the NULL
// that ends walls, meets every sprite.
//
#define SPANEND (0 | 255 << 8)

static void R_ClipVisSprite(vissprite_t *vis, unsigned short *spropening, int x1, int x2,
   viswall_t **walls, const uint16_t *spans)
{
   int     x;          // r15
   fixed_t scalefrac; // FP+3
   int     r1;         // FP+7
   int     r2;         // r18
   unsigned silhouette; // FP+4
   int16_t *sil;     // FP+6
   int16_t *opening;
   int top;        // r19
   int bottom;     // r20
   unsigned short openmark = OPENMARK;
   unsigned vph = (uint16_t)viewportHeight;
   viswall_t *ds;      // r17

   // keeps vph in one register (GCC otherwise keeps a sign-extended copy
   // for (int8_t)vph and spills it)
   __asm ("" : "+r" (vph));
   scalefrac = vis->yscale;  

   if (x1 > x2)
       return;

   {
      unsigned short *p = spropening + x2 + 1;
      x = x2 - x1 + 1;
      unsigned n = (x + 3) >> 2;
      switch (x & 3)
      {
         case 0: do { *--p = vph;
         case 3:      *--p = vph;
         case 2:      *--p = vph;
         case 1:      *--p = vph;
         } while (--n > 0);
      }
   }

   for (;; walls++, spans++)
   {
      while ((*spans & 0xff) > x2 || (*spans >> 8) < x1)            // does not intersect
         walls++, spans++;
      ds = *walls;
      if (ds == NULL)
         return;

      r1 = ds->start < x1 ? x1 : ds->start;
      r2 = ds->stop  > x2 ? x2 : ds->stop;

      if((ds->scalefrac < scalefrac && ds->scale2 < scalefrac) ||
         ((ds->scalefrac <= scalefrac || ds->scale2 <= scalefrac) && R_SegBehindPoint(ds, vis->gx, vis->gy))) {
         if (ds->actionbits & AC_MIDTEXTURE)
            R_DrawMaskedSegRange(ds, r1, r2);
         continue;
      }

      sil = (int16_t *)ds->clipbounds + r1;
      opening = (int16_t *)spropening + r1;
      x = r2 - r1 + 1;

      silhouette = (ds->actionbits & (AC_TOPSIL | AC_BOTTOMSIL | AC_SOLIDSIL));
      silhouette /= AC_TOPSIL;
      if(silhouette == 0)
         continue;

      if(silhouette < 3)
      {
         int8_t *popn = (int8_t *)opening;
         int8_t *psil = (int8_t *)sil;
         int mark = 0;

         // little endian: the top clip is the high (second) byte
         if (silhouette == 2)
            mark = (int8_t)vph;
         else
            popn++, psil++;

         unsigned n = (x + 3) >> 2;
         switch (x & 3)
         {
            case 0: do { if(*popn == mark) *popn = *psil; popn += 2, psil += 2;
            case 3:      if(*popn == mark) *popn = *psil; popn += 2, psil += 2;
            case 2:      if(*popn == mark) *popn = *psil; popn += 2, psil += 2;
            case 1:      if(*popn == mark) *popn = *psil; popn += 2, psil += 2;
            } while (--n > 0);
         }
      }
      else if (silhouette == 3)
      {
         int clip = 0;
         int ivph = vph, omark = openmark;
         do
         {
            clip = *sil++;
            top    = *opening;
            __asm volatile ("" : "+r" (clip), "+r" (top), "+r" (sil));
            bottom = top & 0xff;
            top = top & omark;
            if(bottom == ivph)
               bottom = clip & 0xff;
            if(top == 0)
               top = clip & omark;
            *opening++ = top | bottom;
         } while (--x);
      }
      else
      {
         opening += x;
         unsigned n = (x + 3) >> 2;
         switch (x & 3)
         {
            case 0: do { *--opening = openmark;
            case 3:      *--opening = openmark;
            case 2:      *--opening = openmark;
            case 1:      *--opening = openmark;
            } while (--n > 0);
         }
      }
   }
}

static void R_DrawSortedSprites(int* sortedsprites)
{
   int i;
   const int x1 = 0, x2 = viewportWidth - 1;
   uint16_t spropening[SCREENWIDTH];
   int count = sortedsprites[0];
   viswall_t *walls[MAXWALLCMDS+1], **pwalls;
   uint16_t spans[MAXWALLCMDS+1], *pspans = spans;
   viswall_t *ds;

   // compile the list of walls that clip sprites
   pwalls = walls;

   ds = vd->lastwallcmd;
   if (ds == vd->viswalls)
       return;
   do
   {
      --ds;

      if(ds->start > x2 || ds->stop < x1 ||                             // does not intersect
         !(ds->actionbits & (AC_TOPSIL | AC_BOTTOMSIL | AC_SOLIDSIL | AC_MIDTEXTURE)))  // does not clip sprites
         continue;

      *pwalls++ = ds;
      *pspans++ = ds->start | ds->stop << 8;
   } while (ds != vd->viswalls);

   if (pwalls == walls)
      return;
   *pwalls = NULL;
   *pspans = SPANEND;

   sortedsprites++;
   for (i = 0; i < count; i++)
   {
      vissprite_t* ds;
      int sx1, sx2;

      ds = (vissprite_t *)(vd->vissprites + (sortedsprites[i] & 0xff));

      // within the view
      sx1 = ds->x1 < x1 ? x1 : ds->x1;
      sx2 = ds->x2 > x2 ? x2 : ds->x2;

      R_ClipVisSprite(ds, spropening, sx1, sx2, walls, spans);
      R_DrawVisSprite(ds, spropening, sx1, sx2);
   }

   // draw masked segments
   pwalls = walls;
   ds = *pwalls++;
   do
   {
      int r1, r2;

      r1 = ds->start < x1 ? x1 : ds->start;
      r2 = ds->stop  > x2 ? x2 : ds->stop;

      if (ds->actionbits & AC_MIDTEXTURE)
         R_DrawMaskedSegRange(ds, r1, r2);

      ds = *pwalls++;
   } while (ds != NULL);
}

static void R_DrawPSprites(void)
{
    unsigned i;
    unsigned short spropening[SCREENWIDTH];
    viswall_t *spr;
    unsigned vph = viewportHeight;
    const int sx1 = 0, sx2 = viewportWidth - 1;

    // draw psprites
    for (spr = vd->vispsprites; spr < vd->vispsprite_p; spr++)
    {
        vissprite_t *vis = (vissprite_t *)spr;
        int x1 = vis->x1, x2 = vis->x2;

        // clear out the clipping array across the range of the psprite
        {
            unsigned short *p = spropening + x2 + 1;
            i = x2 - x1 + 1;
            do {
                *--p = vph;
            } while (--i);
        }

        R_DrawVisSprite(vis, spropening, x1 < sx1 ? sx1 : x1, x2 > sx2 ? sx2 : x2);
    }
}


//
// Render all sprites
//
void R_Sprites(void)
{
   R_DrawSortedSprites(vd->gsortedsprites);

   // in stereo the weapon comes after the warp: R_DrawPlayerSprites
   if (!vb_kp)
      R_DrawPSprites();
}

void R_DrawPlayerSprites(void)
{
   R_DrawPSprites();
}

// EOF
