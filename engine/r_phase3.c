/*
  CALICO

  Renderer phase 3 - Sprite prep
*/

#include "doomdef.h"
#include "r_local.h"
#include "vbport.h"

static void R_PrepMobj(mobj_t* thing);
static void R_PrepPSprite(pspdef_t* psp);
void R_SpritePrep(void) __attribute__((noinline));
static void R_PSpritePrep(void);
static void R_SortSprites(void) __attribute__((noinline));

//
// Project vissprite for potentially visible actor
//
static void R_PrepMobj(mobj_t *thing)
{
   fixed_t tr_x, tr_y;
   fixed_t gxt, gyt, gzt;
   fixed_t tx, tz, x1, x2, cx1, cx2;
   fixed_t xscale;
   fixed_t texmid;
   spritedef_t   *sprdef;
   spriteframe_t *sprframe;
   VINT         *sprlump;
   int          sprite;
   angle_t      ang;
   unsigned int rot;
   boolean      flip;
   int          lump, framenum;
   patch_t      *patch;
   vissprite_t  *vis;
   const state_t* state;
   boolean      fullbright;
   fixed_t      topoffset, leftoffset;

   // transform origin relative to viewpoint
   tr_x = thing->x - vd->viewx;
   tr_y = thing->y - vd->viewy;

   gxt = FixedMul(tr_x, vd->viewcos);
   gyt = FixedMul(tr_y, vd->viewsin);
   gyt = -gyt;
   tz  = gxt - gyt;

   // thing is behind view plane?
   if(tz < MINZ)
      return;

   gxt = FixedMul(tr_x, vd->viewsin);
   gxt = -gxt;
   gyt = FixedMul(tr_y, vd->viewcos);
   tx  = -(gyt + gxt);

   // too far off the side?
   if(tx > (tz << 2) || tx < -(tz<<2))
      return;

   // check sprite for validity
   state  = &states[thing->state];
   sprite = state->sprite;
   if(/*sprite < 0 || */sprite >= NUMSPRITES)
      return;

   sprdef = &sprites[sprite];
   fullbright = (state->frame & FF_FULLBRIGHT) != 0;
   framenum = (state->frame & FF_FRAMEMASK);

   // check frame for validity
   if (framenum >= sprdef->numframes)
       return;

   framenum = sprdef->firstframe + framenum;
   if (framenum < 0 || framenum >= numspriteframes)
      return;

   sprframe = &spriteframes[framenum];
   lump = sprframe->lump;
   if (lump == -1)
      return;

   if(!(lump & SL_SINGLESIDED))
   {
      sprlump = &spritelumps[sprframe->lump];
      lump = sprlump[0];
   }

   if(!(lump & SL_SINGLESIDED) && !(thing->flags & MF_STATIC))
   {
      // select proper rotation depending on player's view point
      ang  = R_PointToAngle(vd->viewx, vd->viewy, thing->x, thing->y);
      // the sixteenth of a turn it is seen from, from its front
      rot  = (ang - thing->angle + (unsigned int)ANG180) >> 28;
      lump = sprlump[rot];
   }
   else
   {
      // sprite has a single view for all rotations
   }

   flip = false;
   if (lump & SL_FLIPPED)
      flip = true;

   lump &= SL_LUMPMASK;
   if (lump < firstsprite || lump >= firstsprite + numsprites)
      return;

   patch = W_POINTLUMPNUM(lump);
   gzt = thing->z - vd->viewz;

   leftoffset = BIGSHORT(patch->leftoffset);
   topoffset = BIGSHORT(patch->topoffset);

   if (thing->flags & MF_ATTACHED)
   {
      leftoffset += thing->radius;
      topoffset += thing->height;
   }

   // calculate edges of the shape
   if (flip)
      tx -= ((fixed_t)BIGSHORT(patch->width)-leftoffset) << FRACBITS;
   else
      tx -= leftoffset << FRACBITS;

   // centerXFrac / tz in 16.16
   xscale = vb_divu64(centerXFrac>>FRACBITS, 0, tz);
   x1 = centerXFrac + FixedMul(tx, xscale);
   x2 = x1 + BIGSHORT(patch->width) * xscale;

   // off the right side?
   x1 = (x1 >> FRACBITS);
   if (x1 > viewportWidth)
       return;

   x2 = (x2 >> FRACBITS) - 1;
   // off the left side
   if (x2 < 0)
       return;

   // killough 4/9/98: clip things which are out of view due to height
   tz = FixedMul(gzt, xscale);
   if (tz > centerYFrac)
       return;

   texmid = gzt + ((fixed_t)topoffset << FRACBITS);
   tz = FixedMul(texmid, xscale);
   if (tz < viewportHeight - centerYFrac)
       return;

   cx1 = x1 < 0 ? 0 : x1;
   cx2 = x2 >= viewportWidth ? viewportWidth - 1 : x2;
   if (cx1 > cx2)
      return;

   vis = (vissprite_t *)vd->vissprite_p;

   // get a new vissprite
   if(vd->vissprite_p >= vd->vispsprites)
      return; // too many visible sprites already, leave room for psprites
   vd->vissprite_p++;

   vis->patchnum = lump;
   vis->x1       = cx1;
   vis->x2       = cx2;
   vis->gx       = thing->x >> FRACBITS;
   vis->gy       = thing->y >> FRACBITS;
   vis->startfrac = 0;
   vis->texturemid = HEIGHT16(texmid);
   vis->yscale   = FixedMul(xscale, stretch);
   vis->xscale   = xscale;
   vis->xiscale  = vb_divu64(1, 0, xscale); // 1 / xscale

   if (thing->flags & MF_ATTACHED)
   {
      vis->xscale +=1;
   }

   if(flip)
   {
      vis->xiscale = -vis->xiscale;
      vis->startfrac = ((fixed_t)BIGSHORT(patch->width) << FRACBITS) - 1;
   }

   if (x1 < 0)
       vis->startfrac += vis->xiscale * -x1;

   if (thing->flags & MF_SHADOW)
      vis->colormap = -vd->fuzzcolormap;
   else if (vd->fixedcolormap)
       vis->colormap = vd->fixedcolormap;
   else
   {
      if (fullbright)
           vis->colormap = 255;
       else
           vis->colormap = SSEC_SECTOR(thing->subsector)->lightlevel;
       vis->colormap = HWLIGHT(vis->colormap);
   }

   if (thing->flags & MF_COLORMAP2)
      vis->colormap2 = 1;
   else
      vis->colormap2 = 0;
}

//
// Project player weapon sprite
//
static void R_PrepPSprite(pspdef_t *psp)
{
   spritedef_t   *sprdef;
   spriteframe_t *sprframe;
   int          lump, framenum;
   patch_t      *patch;
   vissprite_t  *vis;
   fixed_t      center, xscale;
   fixed_t      topoffset, texmid;
   fixed_t      tx, x1, x2, cx1, cx2;
   const state_t* state;
   boolean      flip = handedness != 0;

   state = &states[psp->state];
   sprdef = &sprites[state->sprite];
   framenum = sprdef->firstframe + (state->frame & FF_FRAMEMASK);
   if (framenum < 0 || framenum >= numspriteframes)
      return;

   sprframe = &spriteframes[framenum];
   if (sprframe->lump == -1)
      return;
   lump     = sprframe->lump & SL_LUMPMASK;
   patch    = W_POINTLUMPNUM(lump);

   if (lump < firstsprite || lump >= firstsprite + numsprites)
      return;

   /* PC-size weapon graphics, scaled to the viewport width */
   xscale = weaponXScale;
   center = centerXFrac - 80 * weaponXScale;

   tx = psp->sx + FixedDiv(center, xscale) - (BIGSHORT(patch->leftoffset) << FRACBITS);
   topoffset = (((fixed_t)BIGSHORT(patch->topoffset) - weaponYpos) << FRACBITS) - psp->sy;

   texmid = BASEYCENTER * FRACUNIT + topoffset;

   // calculate edges of the shape
   x1 = FixedMul(tx, xscale);
   x2 = x1 + BIGSHORT(patch->width) * xscale;

   x1 = (x1 >> FRACBITS);
   x2 = (x2 >> FRACBITS) - 1;

   /* the other hand (handedness): the weapon, its place and its bob
      mirrored about the view's centre */
   if (flip)
   {
      fixed_t t = x1;
      x1 = viewportWidth - 1 - x2;
      x2 = viewportWidth - 1 - t;
   }

   // off the right side?
   if (x1 > viewportWidth)
       return;

   // off the left side
   if (x2 < 0)
       return;

   cx1 = x1 < 0 ? 0 : x1;
   cx2 = x2 >= viewportWidth ? viewportWidth - 1 : x2;
   if (cx1 > cx2)
      return;

   // store information in vissprite
   if(vd->vispsprite_p >= vd->vispsprites + NUMPSPRITES)
      return; // out of vissprites

   vis = (vissprite_t *)vd->vispsprite_p;
   vd->vispsprite_p++;

   vis->patchnum = lump;
   vis->x1 = cx1;
   vis->x2 = cx2;
   vis->yscale = lowres ? xscale : xscale / 2;
   vis->texturemid = HEIGHT16(texmid);
   vis->startfrac = 0;
   vis->xscale = xscale;
   if (vd->shadow)
      vis->colormap = -vd->fuzzcolormap;
   else if (vd->fixedcolormap)
       vis->colormap = vd->fixedcolormap;
   else
   {
       if (state->frame & FF_FULLBRIGHT)
           vis->colormap = 255;
       else
           vis->colormap = vd->lightlevel;
       vis->colormap = HWLIGHT(vis->colormap);
   }
   vis->colormap2 = 0;
   vis->xiscale  = vb_divu64(1, 0, xscale); // 1 / xscale

   if (flip)
   {
      vis->xiscale = -vis->xiscale;
      vis->startfrac = ((fixed_t)BIGSHORT(patch->width) << FRACBITS) - 1;
   }

   if (x1 < 0)
       vis->startfrac += vis->xiscale * -x1;
}

//
// Process actors in all visible subsectors, then the player's weapon, and
// sort them
//
void R_SpritePrep(void)
{
   sector_t **pse;

   for (pse = vd->vissectors; pse < vd->lastvissector; pse++)
   {
      mobj_t *thing = SPTR_TO_LPTR((*pse)->thinglist);

      while (thing != NULL)
      {
         mobj_t *next = SPTR_TO_LPTR(thing->snext);
         R_PrepMobj(thing);
         thing = next;
      }
   }

   R_PSpritePrep();
   R_SortSprites();
}


//
// Project player weapon sprites
//
static void R_PSpritePrep(void)
{
   pspdef_t     *psp;

   // draw player weapon sprites
   for(psp = vd->psprites; psp < vd->lastpsprite; psp++)
   {
      if(psp->state)
         R_PrepPSprite(psp);
   }
}

//
// Sort the vissprites by distance, once they and the psprites are ready.
//
static void R_SortSprites(void)
{
   int i, count;
   int sortedsprites[MAXVISSPRITES+1];
   viswall_t *wc;

   // sort mobj sprites by distance (back to front)
   count = 0;
   for (wc = vd->vissprites, i = 0; wc != vd->vissprite_p; wc++, i++)
   {
       vissprite_t* ds = (vissprite_t *)wc;

       // composite sort key: distance + id
       sortedsprites[1+count++] = ((unsigned)ds->xscale << 8) + i;
   }

   // sort in RAM, then copy to the work buffer
   sortedsprites[0] = count;
   D_isort(sortedsprites+1, count);
   for (i = 0; i < count+1; i++)
      vd->gsortedsprites[i] = sortedsprites[i];
}

// EOF

