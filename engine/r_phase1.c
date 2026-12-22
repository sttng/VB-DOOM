/*
  CALICO

  Renderer phase 1 - BSP traversal
*/

#include "doomdef.h"
#include "r_local.h"

// may_alias: entries are moved around as ints
typedef struct __attribute__((aligned(4), may_alias))
{
   VINT first;
   VINT last;
} cliprange_t;

#define MAXSEGS 32

typedef struct
{
   cliprange_t *newend;
   cliprange_t *solidsegs;
   seg_t       *curline;
   sector_t    *curfsector, *curbsector;
   side_t      *curside;
   line_t      *curldef;
   viewtransform_t *xf; /* view space transform, &vd->xf */
   uint32_t   colmul; /* centerX */
} rbspWork_t;

static void R_AddLine(rbspWork_t *rbsp, seg_t* line);
static void R_ClipWallSegment(rbspWork_t *rbsp, fixed_t first, fixed_t last, boolean solid);
static boolean R_CheckBBox(rbspWork_t *rbsp, int16_t bspcoord[4]);
static void R_Subsector(rbspWork_t *rbsp, int num);
static void R_StoreWallRange(rbspWork_t *rbsp, int start, int stop);
// not inlined or cloned: vb.ld places it by its section's name
static void R_RenderBSPNode(rbspWork_t *rbsp, int bspnum, const int16_t *outerbbox) __attribute__((noinline, noclone));

__attribute__((aligned(4)))
static int8_t checkcoord[12][4] =
{
   { 3, 0, 2, 1 },
   { 3, 0, 2, 0 },
   { 3, 1, 2, 0 },
   { 0, 0, 0, 0 },
   { 2, 0, 2, 1 },
   { 0, 0, 0, 0 },
   { 3, 1, 3, 0 },
   { 0, 0, 0, 0 },
   { 2, 0, 3, 1 },
   { 2, 1, 3, 1 },
   { 2, 1, 3, 0 },
   { 0, 0, 0, 0 }
};

//
// R_ProjectVertex projects a map vertex into view space.
//
// R_PointToColumn gives the screen column of a
// point inside the view frustum, counted from the right edge:
// floor(centerX * b / tz) with b = tz + tx, 0 <= b <= 2*tz, tz > 0.
// viewportWidth minus this is ceil(centerX - centerX * tx / tz), the first
// column at or right of the point (like Doom's original viewangletox),
// in 0..viewportWidth.
//
// Exactly, it is FixedMul(FixedDiv(b, tz), centerX): the 16.16 quotient
// is rounded down first, so the result is one below that floor when
// centerX * b / tz is less than centerX / 65536 over a whole number.
// FixedDiv costs some 450 cycles, twice per line. R_PointToColumn gets the
// same from one multiply and one divide: q = centerX * b / tz, remainder
// r, unless r is small; only then does it go the long way. b of 512.0 and
// up is halved with tz to keep the product in 32 bits, which moves the
// quotient by under 2^-14: then an r near tz goes the long way too.


static ATTR_FORCE_INLINE
void R_ProjectVertex(const viewtransform_t *xf, const mapvertex_t *v, int *ptz, int *ptx)
{
   *ptz = v->x * xf->cs[0] + v->y * xf->cs[1] + xf->ntz0;
   *ptx = v->x * xf->cs[2] + v->y * xf->cs[3] + xf->ntx0;
}

static int R_PointToColumnExact(uint32_t b, uint32_t tz) __attribute__((noinline));
static int R_PointToColumnExact(uint32_t b, uint32_t tz)
{
   return FixedMul(FixedDiv(b, tz), centerX);
}

static ATTR_FORCE_INLINE
int R_PointToColumn(const rbspWork_t *rbsp, uint32_t b, uint32_t tz)
{
   uint32_t sb = b, stz = tz;
   uint32_t n, q, r, m;

   while (sb >= (1u << 25))
      sb >>= 1, stz >>= 1;
   n = sb * rbsp->colmul;   // centerX <= 127
   q = n / stz;
   r = n - q * stz;
   m = (stz >> 8) + 1;      // more than stz * centerX / 65536 plus the halving's part
   if (r - m < stz - m - (stz >> 14) - 1)
      return q;
   return R_PointToColumnExact(b, tz);
}


//
// Projects the map point (x, y) into view space.
//
static ATTR_FORCE_INLINE
void R_ProjectPoint(const viewtransform_t *xf, int x, int y, int *ptz, int *ptx)
{
   *ptz = R_MulsW(x, xf->cs[0]) + R_MulsW(y, xf->cs[1]) + xf->ntz0;
   *ptx = R_MulsW(x, xf->cs[2]) + R_MulsW(y, xf->cs[3]) + xf->ntx0;
}

#define R_InsideView(a, b, tz) (((a) | (b) | ((tz) - 1)) >= 0)

//
// Checks BSP node/subtree bounding box. Returns true if some part of the bbox
// might be visible.
//
static boolean R_CheckBBox(rbspWork_t *rbsp, int16_t bspcoord_[4])
{
   int boxx;
   int boxy;
   int boxpos;

   int tz1, tx1, tz2, tx2, a1, b1, a2, b2;
   const int8_t *cc;

   cliprange_t *start;

   int sx1, sx2;

   fixed_t bspcoord[4];

   bspcoord[0] = bspcoord_[0] << FRACBITS;
   bspcoord[1] = bspcoord_[1] << FRACBITS;
   bspcoord[2] = bspcoord_[2] << FRACBITS;
   bspcoord[3] = bspcoord_[3] << FRACBITS;

   // find the corners of the box that define the edges from current viewpoint;
   // the box edges are inclusive, so the viewer is never on the line through
   // the two corners and the span between them is front-facing
   boxx = 2;
   boxx -= (vd->viewx <= bspcoord[BOXRIGHT]);
   boxx -= (vd->viewx < bspcoord[BOXLEFT]);

   boxy = 2;
   boxy -= (vd->viewy >= bspcoord[BOXBOTTOM]);
   boxy -= (vd->viewy > bspcoord[BOXTOP]);

   boxpos = (boxy << 2) + boxx;
   if(boxpos == 5)
      return true;

   cc = checkcoord[boxpos];

   R_ProjectPoint(rbsp->xf, bspcoord_[cc[2]], bspcoord_[cc[3]], &tz2, &tx2);
   a2 = tz2 - tx2, b2 = tz2 + tx2;

   R_ProjectPoint(rbsp->xf, bspcoord_[cc[0]], bspcoord_[cc[1]], &tz1, &tx1);
   a1 = tz1 - tx1, b1 = tz1 + tx1;

   // clip the front-facing span between the corners to the 90 degree view
   // frustum |tx| <= tz: with a = tz - tx and b = tz + tx, a corner is inside
   // if a >= 0 && b >= 0 (and tz > 0); the span can only enter through the
   // left edge (a1 <= 0 <= a2) and leave through the right one (b2 <= 0 <= b1)
   if (R_InsideView(a2, b2, tz2))
      sx2 = viewportWidth - R_PointToColumn(rbsp, b2, tz2);
   else if (b1 < 0 || b2 > 0)
      return false;
   else
      sx2 = viewportWidth;
   sx2 = sx2 - 1;

   if (!R_InsideView(a1, b1, tz1) && (a1 > 0 || a2 < 0))
      return false;

   // check clip list for an open space
   start = rbsp->solidsegs - 1;
   do {
      ++start;
   } while (start->last < sx2);

   sx1 = R_InsideView(a1, b1, tz1) ? viewportWidth - R_PointToColumn(rbsp, b1, tz1) : 0;
   if (sx1 > sx2)
      return false;

   // does the clippost contain the new span?
   if(sx1 >= start->first && sx2 <= start->last)
      return false;

   return true;
}

//
// Store information about the clipped seg range into the viswall array.
//
static void R_StoreWallRange(rbspWork_t *rbsp, int start, int stop)
{
   viswall_t *rw = vd->lastwallcmd;

   if (start > stop)
      return;
   if (rw == vd->viswalls + MAXWALLCMDS)
      return;

   // One viswall, however long: another piece would only repeat its set-up
   // (some 6500 cycles).
   rw->seg = rbsp->curline;
   rw->start = start;
   rw->stop = stop;
   rw->actionbits = 0;
   rw->li = rbsp->curldef;
   rw->si = rbsp->curside;
   rw->front_sector = rbsp->curfsector;
   rw->back_sector = rbsp->curbsector;
   vd->lastwallcmd = rw + 1;
}

//
// Clips the given range of columns, but does not include it in the clip list.
// Does handle windows, e.g., linedefs with upper and lower textures.
//
static void R_ClipWallSegment(rbspWork_t *rbsp, fixed_t first, fixed_t last, boolean solid)
{
    fixed_t      scratch;
    cliprange_t* start, * next;

    // find the first range that touches the range (adjacent pixels are touching)
    scratch = first - 1;
    start = rbsp->solidsegs - 1;
    do {
        ++start;
    } while (start->last < scratch);

    // add visible pieces and close up holes
    if (first < start->first)
    {
        if (last < start->first - 1)
        {
            // post is entirely visible (above start)
            R_StoreWallRange(rbsp, first, last);

            if (solid)
            {
                next = rbsp->newend;
                ++rbsp->newend;

               // start is never past the right sentinel, so next != start
               {
                  int_alias_t *s = (int_alias_t *)start;
                  int n = *s++;
                  int cnt = next - start;

                  next = start;
                  do {
                     int nn = *s;
                     *s++ = n, n = nn;
                  } while (--cnt);
               }

                next->first = first;
                next->last = last;
            }

            return;
        }

        // there is a fragment above *start
        R_StoreWallRange(rbsp, first, start->first - 1);

        // now adjust the clip size
        if (solid)
        {
            start->first = first;
        }
    }

    // bottom contained in start?
    if (last <= start->last)
        return;

    next = start;
    while (last >= (next + 1)->first - 1)
    {
        // there is a fragment between two posts
        R_StoreWallRange(rbsp, next->last + 1, (next + 1)->first - 1);
        ++next;

        if (last <= next->last)
        {
            // bottom is contained in next
            last = next->last;
            goto crunch;
        }
    }

    // there is a fragment after *next
    R_StoreWallRange(rbsp, next->last + 1, last);
crunch:
    if (solid)
    {
        // adjust the clip size
        start->last = last;

        // remove start+1 to next from the clip list, because start now covers
        // their area
        if (next == start) // post just extended past the bottom of one post
            return;

        // move next+1..newend-1 down to start+1
        if (++next != rbsp->newend)
        {
            int cnt = rbsp->newend - next;
            next--;
            do
            {
               start++, next++;
               *((int_alias_t*)start) = *((int_alias_t*)next);
            } while (--cnt);
        }

        rbsp->newend = start + 1;
    }
}

//
// Clips the given segment and adds any visible pieces to the line list.
//
static void R_AddLine(rbspWork_t *rbsp, seg_t *line)
{
   int tz1, tx1, tz2, tx2, a1, b1, a2, b2;
   fixed_t x1, x2;
   sector_t *frontsector;
   sector_t *backsector;
   int side;
   line_t *ldef;
   side_t *sidedef;
   boolean solid;

   R_ProjectVertex(rbsp->xf, &vertexes[SEG_UNPACK_V1(line)], &tz1, &tx1);
   a1 = tz1 - tx1, b1 = tz1 + tx1;

   R_ProjectVertex(rbsp->xf, &vertexes[SEG_UNPACK_V2(line)], &tz2, &tx2);
   a2 = tz2 - tx2, b2 = tz2 + tx2;

   // both vertices beyond the same frustum edge?
   if ((a1 & a2) < 0 || (b1 & b2) < 0)
      return;
   
   // facing away (v1 not left of v2 as seen from the viewer)?
   if (Mul64LessEq(tx1, tz2, tz1, tx2))
      return;

   // clip the front-facing span to the 90 degree view frustum |tx| <= tz:
   // with a = tz - tx and b = tz + tx, a vertex is inside if a >= 0 && b >= 0
   // (and tz > 0); the span can only enter through the left edge
   // (a1 <= 0 <= a2) and leave through the right one (b2 <= 0 <= b1)
   if (R_InsideView(a1, b1, tz1))
      x1 = viewportWidth - R_PointToColumn(rbsp, b1, tz1);
   else if (a1 > 0 || a2 < 0)
      return;
   else
      x1 = 0;

   if (!R_InsideView(a2, b2, tz2) && (b1 < 0 || b2 > 0))
      return;

   // decide which clip routine to use
   side = SEG_UNPACK_SIDE(line);
   ldef = &lines[SEG_UNPACK_LINEDEF(line)];
   frontsector = rbsp->curfsector;
   backsector = ldef->sidenum[1] >= 0 ? LD_SIDESECTOR(ldef, side^1) : NULL;
   sidedef = &sides[ldef->sidenum[side]];
   solid = false;

   if (!backsector)
   {
       solid = true;
   }
   else if (*(int8_t *)&backsector->ceilingpic == -1 && *(int8_t *)&frontsector->ceilingpic == -1)
   {
       // when both ceilings are skies, consider them always "open" to prevent HOM
       solid = false;
   }
   else if (backsector->ceilingheight <= frontsector->floorheight ||
       backsector->floorheight >= frontsector->ceilingheight)
   {
       solid = true;
   }
   else if (backsector->ceilingheight == frontsector->ceilingheight &&
       backsector->floorheight == frontsector->floorheight)
   {
       // reject empty lines used for triggers and special events
       if (sidedef->midtexture == 0 &&
           *(int16_alias_t *)&backsector->floorpic == *(int16_alias_t *)&frontsector->floorpic && // compares both floorpic and ceilingpic
           *(int8_t *)&backsector->lightlevel == *(int8_t *)&frontsector->lightlevel) // int8_t: ld.b sign-extends, no masking
           return;
   }

   rbsp->curline    = line;
   rbsp->curside    = sidedef;
   rbsp->curldef    = ldef;
   rbsp->curbsector = backsector;

   x2 = R_InsideView(a2, b2, tz2) ? viewportWidth - R_PointToColumn(rbsp, b2, tz2) : viewportWidth;
   if (x1 >= x2)
      return;
   x2 = x2 - 1;

   R_ClipWallSegment(rbsp, x1, x2, solid);
}

//
// Determine floor/ceiling planes, add sprites of things in sector,
// draw one or more segments.
//
static void R_Subsector(rbspWork_t *rbsp, int num)
{
   subsector_t *sub = &subsectors[num];
   seg_t       *line;
   int          count;
   int         secnum = sub->sector;
   sector_t    *frontsector = &sectors[secnum];
      
   if (frontsector->thinglist)
   {
      if(validcount[secnum+1] != validcount[0]) // not already processed?
      {
         validcount[secnum+1] = validcount[0];  // mark it as processed
         if (vd->lastvissector < vd->vissectors + MAXVISSSEC)
         {
           *vd->lastvissector++ = frontsector;
         }
      }
   }

   line     = &segs[sub->firstline];
   count    = SSEC_NUMLINES(sub);

   rbsp->curfsector = frontsector;
   while(--count >= 0)
      R_AddLine(rbsp, line++);
}

//
// A node's two boxes are encoded within its own (see P_EncodeBBox); the
// result may be that same array.
//
static ATTR_FORCE_INLINE
void R_DecodeBBox(int16_t *bbox, const int16_t *outerbbox, uint16_t encbbox)
{
   uint16_t l;

   l = outerbbox[BOXTOP] - outerbbox[BOXBOTTOM];
   bbox[BOXBOTTOM] = outerbbox[BOXBOTTOM] + ((l * (encbbox & 0x0f)) >> 4);
   encbbox >>= 4;
   bbox[BOXTOP] = outerbbox[BOXTOP] - ((l * (encbbox & 0x0f)) >> 4);
   encbbox >>= 4;

   l = outerbbox[BOXRIGHT] - outerbbox[BOXLEFT];
   bbox[BOXLEFT] = outerbbox[BOXLEFT] + ((l * (encbbox & 0x0f)) >> 4);
   encbbox >>= 4;
   bbox[BOXRIGHT] = outerbbox[BOXRIGHT] - ((l * (encbbox & 0xf)) >> 4);
}

// A back side that waits while the front side of its node is walked, with
// its box: at most one per level of the tree. mk32xvbwad.py refuses a
// deeper tree (Resurrection's deepest has 40 levels, TNT's 92).
#define MAXBSPDEPTH 128

typedef struct
{
   int16_t  bbox[4];
   uint16_t child;
} bspback_t;

//
// Walk the BSP from a node (its box is outerbbox), classifying nodes
// according to the player's point of view, and render the subsectors in
// view, front to back. The walk keeps the back sides on a stack of its own
// rather than calling itself (a call per node saved and restored eleven
// registers).
//
static void R_RenderBSPNode(rbspWork_t *rbsp, int bspnum, const int16_t *outerbbox)
{
   bspback_t stack[MAXBSPDEPTH], *sp = stack;
   int16_t   bbox[4];     // the current node's

   bbox[0] = outerbbox[0], bbox[1] = outerbbox[1], bbox[2] = outerbbox[2], bbox[3] = outerbbox[3];

   for (;;)
   {
      // down the front sides to a subsector
      while ((int16_t)bspnum >= 0)
      {
         node_t *bsp = &nodes[bspnum];
         // decide which side the view point is on
         int side = R_PointOnSide(vd->viewx, vd->viewy, bsp);

         R_DecodeBBox(sp->bbox, bbox, bsp->encbbox[side ^ 1]);
         sp->child = bsp->children[side ^ 1];
         sp++;

         bspnum = bsp->children[side];
         // a subsector has no use for its box
         if ((int16_t)bspnum >= 0)
            R_DecodeBBox(bbox, bbox, bsp->encbbox[side]);
      }

      // -1: a map without nodes
      R_Subsector(rbsp, bspnum == -1 ? 0 : bspnum & ~NF_SUBSECTOR);

      // solid walls cover every column: nothing further back shows
      if (rbsp->solidsegs[0].last > viewportWidth)
         return;

      // the nearest back side that waits and may be seen
      do {
         if (sp == stack)
            return;
         sp--;
      } while (!R_CheckBBox(rbsp, sp->bbox));

      bspnum = sp->child;
      bbox[0] = sp->bbox[0], bbox[1] = sp->bbox[1], bbox[2] = sp->bbox[2], bbox[3] = sp->bbox[3];
   }
}

//
// Kick off the rendering process by initializing the solidsegs array and then
// starting the BSP traversal.
//
void R_BSP(void)
{
   rbspWork_t rbsp;
   cliprange_t solidsegs[MAXSEGS];

   solidsegs[0].first = -2;
   solidsegs[0].last  = -1;
   solidsegs[1].first = viewportWidth;
   solidsegs[1].last  = viewportWidth+1;
   rbsp.solidsegs = solidsegs;
   rbsp.newend = &solidsegs[2];

   rbsp.xf = &vd->xf;
   rbsp.colmul = centerX;

   R_RenderBSPNode(&rbsp, numnodes-1, worldbbox);
}

// EOF

