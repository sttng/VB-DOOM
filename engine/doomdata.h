/* DoomData.h */

/* all external data is defined here */
/* most of the data is loaded into different structures at run time */

#ifndef __DOOMDATA__
#define __DOOMDATA__

#ifndef __BYTEBOOL__
#define __BYTEBOOL__
typedef enum {false, true} boolean;
typedef unsigned char byte;
#endif

/*
===============================================================================

						map level types

===============================================================================
*/

/* lump order in a map wad */
enum {ML_LABEL, ML_THINGS, ML_LINEDEFS, ML_SIDEDEFS, ML_VERTEXES, ML_SEGS,
ML_SSECTORS, ML_NODES, ML_SECTORS , ML_REJECT, ML_BLOCKMAP};


typedef struct
{
	short		x,y;
} mapvertex_t;

typedef struct
{
	short		textureoffset;
	short		rowoffset;
	short		sector;				/* on viewer's side */
	uint8_t		toptexture, bottomtexture, midtexture;	/* texture numbers */
	uint8_t		pad;
} mapsidedef_t;

typedef struct
{
	short		v1, v2;
	short		sidenum[2];			/* sidenum[1] will be -1 if one sided */
	uint8_t		flags, special, tag;
	uint8_t		pad;
} maplinedef_t;

#define	ML_BLOCKING			1
#define	ML_BLOCKMONSTERS	2
#define	ML_TWOSIDED			4		/* backside will not be present at all  */
									/* if not two sided ???:obsolete */
									/* only used during the setup */
									
#define ML_MAPPED           4       /* set if already seen, thus drawn in automap */

/* if a texture is pegged, the texture will have the end exposed to air held */
/* constant at the top or bottom of the texture (stairs or pulled down things) */
/* and will move with a height change of one of the neighbor sectors */
/* Unpegged textures allways have the first row of the texture at the top */
/* pixel of the line for both top and bottom textures (windows) */
#define	ML_DONTPEGTOP		8
#define	ML_DONTPEGBOTTOM	16

#define ML_SECRET			32	/* don't map as two sided: IT'S A SECRET! */
#define ML_SOUNDBLOCK		64	/* don't let sound cross two of these */
#define	ML_DONTDRAW			128	/* don't draw on the automap */


typedef	struct
{
	short		floorheight, ceilingheight;
	short		tag;
	uint8_t		floorpic, ceilingpic;	/* flat numbers; ceilingpic 255: sky */
	uint8_t		lightlevel, special;
} mapsector_t;

typedef struct
{
	short		numsegs;
	short		firstseg;			/* segs are stored sequentially */
} mapsubsector_t;

typedef struct
{
	short		v1, v2;
	short		angle;			/* ???: make this a sidedef? */
	short		linedef, side;
	short		offset;
} mapseg_t;

enum {BOXTOP,BOXBOTTOM,BOXLEFT,BOXRIGHT};	/* bbox coordinates */

#define	NF_SUBSECTOR	0x8000
typedef struct
{
	short		x,y,dx,dy;			/* partition line */
	short		bbox[2][4];			/* bounding box for each child */
	unsigned short	children[2];		/* if NF_SUBSECTOR its a subsector */
} mapnode_t;

typedef struct
{
	short		x,y;
	short		angle;
	short		type;
	short		options;
} mapthing_t;

#define	MTF_EASY		1
#define	MTF_NORMAL		2
#define	MTF_HARD		4
#define	MTF_AMBUSH		8

/*
===============================================================================

						texture definition

===============================================================================
*/

typedef struct
{
	short	originx;
	short	originy;
	short	patch;
	short	stepdir;
	short	colormap;
} mappatch_t;

typedef struct
{
	char		name[8];
	int			masked;	
	short		width;
	short		height;
	int			nibble;		/* was columndirectory; 1: the texels are the high nibbles */
	short		patchcount;
	mappatch_t	patches[1];
} maptexture_t;


/*
===============================================================================

							graphics

===============================================================================
*/

/* shorts are stored BIG ENDIAN */


/* a column of a patch (tools/mk32xvbwad.py's sprite_lumps): its posts are
   runs of non masked source pixels, stored one after the other.
   post: the first post's top delta (low byte; 0xff: the column is empty)
   and length - 1 (high byte, bit 7: the column's only post).
   ofs: that post's pixels, from the start of the pixel lump; or, for a
   column of several posts, where the rest is, from the start of the patch:
   the pixels' offset, then a post (as above, bit 7 on the last) for each
   further one. Little endian, the patch at an even address */
typedef struct
{
	unsigned short	post;
	unsigned short	ofs;
} column_t;

#define COLUMN_EMPTY(p)	(((p) & 0xff) == 0xff)
#define COLUMN_LAST		0x8000

/* a patch holds one or more columns */
/* patches are used for sprites and all masked pictures */
typedef struct 
{ 
	short		width;				/* bounding box size  */
	short		leftoffset;			/* pixels to the left of origin  */
	short		topoffset;			/* pixels below the origin  */
	column_t	columns[8];			/* only [width] used */
} patch_t; 


/*
===============================================================================

							status

===============================================================================
*/




#endif			/* __DOOMDATA__ */

