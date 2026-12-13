/* am_main.c -- automap */

#include "doomdef.h"
#include "p_local.h"
#include "mars.h"

#define	STEPVALUE		0x800000

#define SCALESTEP		0x7ff8
#define MAXSCALE		18 * FRACUNIT
#define MINSCALE		2 * FRACUNIT
#define DEFAULTSCALE	6 * FRACUNIT


#define CRY_RED 	191
#define CRY_BLUE 	207
#define CRY_GREEN 	127
#define CRY_BROWN 	79
#define CRY_YELLOW 	167
#define CRY_GREY 	94
#define CRY_AQUA 	250
#define CRY_THINGS 	223


static	VINT	blink = 0;
static	VINT	pause;
static	uint16_t linesdrawn = 0;
static fixed_t  scale;

static	VINT	amcurmap = -1;
#define NOSELENGTH	0x200000		/* PLAYER'S TRIANGLE */
#define MOBJLENGTH	0x100000
		
static	fixed_t	oldplayerx;
static	fixed_t oldplayery;
static	fixed_t oldscale;


VINT showAllThings = 0;		/* CHEAT VARS */
VINT showAllLines = 0;

static void DrawLine(uint8_t *fb,pixel_t color, fixed_t x1, fixed_t y1, fixed_t x2, fixed_t y2, fixed_t miny, fixed_t maxy);

/*================================================================= */
/* */
/* Start up Automap */
/* */
/*================================================================= */
void AM_Start(void)
{
	linesdrawn = 0;
	if (amcurmap != gamemapinfo->mapNumber)
	{
		scale = DEFAULTSCALE;
		oldscale = DEFAULTSCALE;
		amcurmap = gamemapinfo->mapNumber;
	}

	players[consoleplayer].automapflags &= ~AF_ACTIVE;
}

/*================================================================= */
/* */
/* Check for cheat codes for automap fun stuff! */
/* */
/*================================================================= */


void vb_am_line(int x0, int y0, int x1, int y1, int miny, int maxy, int color);
static void DrawLine(uint8_t *fb, pixel_t color, fixed_t x0, fixed_t y0, fixed_t x1, fixed_t y1, fixed_t miny, fixed_t maxy)
{
	(void)fb;
	vb_am_line(x0, y0, x1, y1, miny, maxy, color);
}


/*
==================
=
= AM_Control
=
= Called by P_PlayerThink before any other player processing
=
= Button bits can be eaten by clearing them in ticbuttons[playernum]
==================
*/

void AM_Control (player_t *player)
{
	int		buttons, oldbuttons;
	fixed_t	step;
	int actionbtns = BT_ATTACK | BT_STRAFE | BT_USE;

	buttons = player->ticbuttons;
	oldbuttons = player->oldticbuttons;

	if ( (buttons & BT_AUTOMAP) && !(oldbuttons & BT_AUTOMAP) )
	{
		player->automapflags ^= AF_ACTIVE;
		player->automapx = oldplayerx = player->mo->x;
		player->automapy = oldplayery = player->mo->y;
		linesdrawn = UINT16_MAX;
	}

	/* IF <5 LINES DRAWN, MOVE TO LAST POSITION! */
	if (linesdrawn < 5)
	{
		player->automapx = oldplayerx;
		player->automapy = oldplayery;
		scale = oldscale;
	}
	else
	{
		oldplayerx = player->automapx;
		oldplayery = player->automapy;
		oldscale = scale;
	}

	if ( !(player->automapflags & AF_ACTIVE) )
		return;
	
	blink = blink&7;	/* BLINK PLAYER'S BOX */
	blink++;
	pause++;				/* PAUSE BETWEEN SCALINGS */

	step = scale * 16;
	if (buttons & BT_A)
		step *= 2;


	player->ticbuttons &= ~actionbtns;
	player->oldticbuttons &= ~actionbtns;

	if (buttons & BT_C)		/* IF 'C' IS HELD DOWN, MOVE AROUND */
	{
		player->automapx = player->mo->x;
		player->automapy = player->mo->y;

		player->ticbuttons &= ~(BT_C | BT_STRAFELEFT | BT_STRAFERIGHT);
		player->oldticbuttons &= ~(BT_C | BT_STRAFELEFT | BT_STRAFERIGHT);
		return;
	}

	if (buttons & BT_MOVERIGHT)
	{
		player->automapx+=step;
	}
	if (buttons & BT_MOVELEFT)
	{
		player->automapx-=step;
	}
	if (buttons & BT_MOVEUP)
	{
		if (buttons & BT_B)
		{
			scale -= SCALESTEP;
			if (scale < MINSCALE)
				scale = MINSCALE;
		}
		else
			player->automapy+=step;
	}
	if (buttons & BT_MOVEDOWN)
	{
		if (buttons & BT_B)
		{
			scale += SCALESTEP;
			if (scale > MAXSCALE)
				scale = MAXSCALE;
		}
		else
			player->automapy-=step;
	}
	
	player->ticbuttons &= ~(BT_B | BT_MOVELEFT | BT_MOVERIGHT | BT_MOVEUP | BT_MOVEDOWN);
}

static void AM_DrawMapStats(void)
{
	int i;
	char buf[128];
	int kc, sc, ic;
	int kcol, scol, icol;

	switch (netgame)
	{
	default:
		kc = sc = ic = 0;
		kcol = scol = icol = COLOR_WHITE;
		for (i = 0; i < MAXPLAYERS; i++)
		{
			if (!playeringame[i])
				continue;
			kc += players[i].killcount;
			sc += players[i].secretcount;
			ic += players[i].itemcount;
		}

		if (kc == totalkills)
			kcol = CRY_AQUA;
		if (sc == totalsecret)
			scol = CRY_AQUA;
		if (ic == totalitems)
			icol = CRY_AQUA;

		D_snprintf(buf, sizeof(buf), "^%02xK:%d/%d ^%02xI:%d/%d ^%02xS:%d/%d",
			kcol, kc, totalkills,
			icol, ic, totalitems,
			scol, sc, totalsecret);
		I_Print8(12, 20, buf);
		break;
	case gt_coop:
		for (i = 0; i < MAXPLAYERS; i++)
		{
			if (!playeringame[i])
				continue;
			D_snprintf(buf, sizeof(buf), "P%d K:%d/%d I:%d/%d S:%d/%d", i + 1, 
				players[i].killcount, totalkills, 
				players[i].itemcount, totalitems,
				players[i].secretcount, totalsecret);
			I_Print8(12, 20 - MAXPLAYERS + 1 + i, buf);
		}
		break;
	case gt_deathmatch:
		for (i = 0; i < MAXPLAYERS; i++)
		{
			if (!playeringame[i])
				continue;
			D_snprintf(buf, sizeof(buf), "P%d Frags: %d", i + 1, players[i].frags);
			I_Print8(12, 20 - MAXPLAYERS + 1 + i, buf);
		}
		break;
	}

	I_Print8(12, 21, DMAPINFO_STRFIELD(gamemapinfo, name));
}

/*
==================
=
= AM_Drawer
=
= Draws the current frame to workingscreen
==================
*/

extern	int	workpage;
extern	pixel_t	*screens[2];	/* [SCREENWIDTH*SCREENHEIGHT];  */

static void AM_Drawer_ (int c)
{
	int		i;
	player_t	*p;
	line_t	*line;
	int		x1,y1;
	int		x2,y2;
	int		ox,oy;
	int		outcode;
	int		outcode2;
	int		color;
	int		drawn;		/* HOW MANY LINES DRAWN? */
	int		miny, maxy;
	extern VINT sbar_height;
	int		am_y;
	int		am_height;
	int		am_halfh;
	byte	*fb;

	am_y = 0;
	am_height = I_FrameBufferHeight() - sbar_height;
	am_halfh = am_height / 2;


	p = &players[consoleplayer];
	ox = p->automapx;
	oy = p->automapy;

	line = lines;
	drawn = 0;

	switch (c)
	{
		case 1:
			miny = 0;
			maxy = am_halfh;
			break;
		case 2:
			miny = am_halfh-1;
			maxy = am_height-1;
			break;
		case 0:
		default:
			miny = 0;
			maxy = am_height-1;
			break;
	}

	fb = (byte*)I_FrameBuffer();
	fb += am_y * 320;


	for (i=0 ; i<numlines ; i++,line++)
	{
		int flags;
		int mapped;
		mapvertex_t *v1, *v2;
		boolean twoSided = line->sidenum[1] >= 0;

		flags = line->flags;
		mapped = (line->flags & ML_MAPPED) != 0;
		if ((!mapped ||		/* IF NOT MAPPED OR DON'T DRAW */
			flags & ML_DONTDRAW) &&
			(!(p->powers[pw_allmap] + showAllLines)))
			continue;

		v1 = &vertexes[line->v1];
		v2 = &vertexes[line->v2];

		y1 = v1->y << FRACBITS;
		y2 = v2->y << FRACBITS;

		y1 -= oy;
		y2 -= oy;

		y1 = IDiv(y1, scale);
		y2 = IDiv(y2, scale);

		y1 = am_halfh-y1;
		y2 = am_halfh-y2;

		outcode = (y1 > maxy) << 1;
		outcode |= (y1 < miny) ;
		outcode2 = (y2 > maxy) << 1;
		outcode2 |= (y2 < miny) ;
		if (outcode & outcode2) continue;

		x1 = v1->x << FRACBITS;
		x2 = v2->x << FRACBITS;

		x1 -= ox;
		x2 -= ox;

		x1 = IDiv(x1, scale);
		x2 = IDiv(x2, scale);

		outcode = (x1 > 160) << 1;
		outcode |= (x1 < -160);
		outcode2 = (x2 > 160) << 1;
		outcode2 |= (x2 < -160);
		if (outcode & outcode2) continue;

		x1 += 160;
		x2 += 160;

		/* */
		/* Figure out color */
		/* */
		color = CRY_BROWN;
		if ((p->powers[pw_allmap] +
			showAllLines) &&			/* IF COMPMAP && !MAPPED YET */
			!mapped)
			color = CRY_GREY;
		else
		if (!twoSided)	/* ONE-SIDED LINE */
			color = CRY_RED;
		else
		if (line->special == 97 ||		/* TELEPORT LINE */
			line->special == 39)
			color = CRY_GREEN;
		else
		if (flags & ML_SECRET)
			color = CRY_RED;
		else
		if (line->special)
			color = CRY_BLUE;			/* SPECIAL LINE */
		else
		if (LD_BACKSECTOR(line) != NULL &&
			LD_FRONTSECTOR(line)->floorheight !=
			LD_BACKSECTOR(line)->floorheight)
			color = CRY_YELLOW;
		else
		if (LD_BACKSECTOR(line) != NULL &&
			LD_FRONTSECTOR(line)->ceilingheight !=
			LD_BACKSECTOR(line)->ceilingheight)
			color = CRY_BROWN;		
		
		DrawLine (fb,color,x1,y1,x2,y2,miny,maxy);
		drawn++;
	}

	if (c > 1)
		return;
	
	Mars_R_SecWait();

	linesdrawn = drawn;

	if (blink > 2)
	{
		fixed_t	c;
		fixed_t	s;
		fixed_t x1,y1;
		fixed_t	nx1,ny1;
		fixed_t	nx2,ny2;
		fixed_t nx3,ny3;
		angle_t	angle;
		player_t *pl;
		
		for (i=0;i<MAXPLAYERS;i++)
		{
			if ((i != consoleplayer) &&
				(netgame != gt_coop))
				continue;
			
			pl = &players[i];
			x1 = (pl->mo->x - players[consoleplayer].automapx);
			y1 = (pl->mo->y - players[consoleplayer].automapy);
			angle = pl->mo->angle;
			color = !i ? CRY_GREEN : CRY_YELLOW;
			if (pl->powers[pw_invisibility])
				color = 246; // close to black
			c = finecosine(angle >> ANGLETOFINESHIFT);
			s = finesine(angle >> ANGLETOFINESHIFT);		
			nx1 = FixedMul(c,NOSELENGTH) + x1;
			ny1 = FixedMul(s,NOSELENGTH) + y1;
			
			c = finecosine(((angle - ANG90) - ANG45) >> ANGLETOFINESHIFT);
			s = finesine(((angle - ANG90) - ANG45) >> ANGLETOFINESHIFT);
			nx2 = FixedMul(c, NOSELENGTH) + x1;
			ny2 = FixedMul(s, NOSELENGTH) + y1;
			
			c = finecosine(((angle + ANG90) + ANG45) >> ANGLETOFINESHIFT);
			s = finesine(((angle + ANG90) + ANG45) >> ANGLETOFINESHIFT);
			nx3 = FixedMul(c, NOSELENGTH) + x1;
			ny3 = FixedMul(s, NOSELENGTH) + y1;

			nx1 = IDiv(nx1, scale);
			nx2 = IDiv(nx2, scale);
			nx3 = IDiv(nx3, scale);
			ny1 = IDiv(ny1, scale);
			ny2 = IDiv(ny2, scale);
			ny3 = IDiv(ny3, scale);

			DrawLine(fb,color,160+nx1,am_halfh-ny1,160+nx2,am_halfh-ny2, 0, am_height-1);
			DrawLine(fb,color,160+nx2,am_halfh-ny2,160+nx3,am_halfh-ny3, 0, am_height-1);
			DrawLine(fb,color,160+nx1,am_halfh-ny1,160+nx3,am_halfh-ny3, 0, am_height-1);
		}
	}
	
	/* SHOW ALL MAP THINGS (CHEAT) */
	if (showAllThings)
	{
		fixed_t x1,y1;
		fixed_t	nx1,ny1;
		fixed_t	nx2,ny2;
		fixed_t nx3,ny3;
		mobj_t	*mo;
		mobj_t	*next;
		
		for (mo = SPTR_TO_NNLPTR(mobjhead.next); mo != (void *)&mobjhead; mo=next)
		{
			next = SPTR_TO_NNLPTR(mo->next);
			if (mo == p->mo)
				continue;
				
			x1 = mo->x - p->automapx;
			y1 = mo->y - p->automapy;
			
			nx1 = x1;
			ny1 = y1 - MOBJLENGTH;
			nx2 = x1 - MOBJLENGTH;
			ny2 = y1 + MOBJLENGTH;
			nx3 = x1 + MOBJLENGTH;

			nx1 = IDiv(nx1, scale);
			nx2 = IDiv(nx2, scale);
			nx3 = IDiv(nx3, scale);
			ny1 = IDiv(ny1, scale);
			ny2 = IDiv(ny2, scale);

			ny3 = ny2;

			DrawLine(fb,CRY_THINGS,160+nx1,am_halfh-ny1,160+nx2,am_halfh-ny2, 0, am_height-1);
			DrawLine(fb,CRY_THINGS,160+nx2,am_halfh-ny2,160+nx3,am_halfh-ny3, 0, am_height-1);
			DrawLine(fb,CRY_THINGS,160+nx1,am_halfh-ny1,160+nx3,am_halfh-ny3, 0, am_height-1);
		}
	}

	AM_DrawMapStats();
}


void Mars_Sec_AM_Drawer(void)
{
	Mars_ClearCache();
	AM_Drawer_(2);
}

void AM_Drawer(void)
{
	Mars_AM_BeginDrawer();

	AM_Drawer_(1);

	Mars_AM_EndDrawer();
}


