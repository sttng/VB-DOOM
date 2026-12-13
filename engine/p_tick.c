#include "doomdef.h"
#include "p_local.h"
#include "mars.h"

VINT playertics, thinkertics, sighttics, basetics, latetics;
VINT tictics, drawtics;

boolean		gamepaused;
jagobj_t	*pausepic;
char		clearscreen = 0;

/*
===============================================================================

								THINKERS

All thinkers should be allocated by Z_Malloc so they can be operated on uniformly.  The actual
structures will vary in size, but the first element must be thinker_t.

Mobjs are similar to thinkers, but kept seperate for more optimal list
processing
===============================================================================
*/

thinker_t	thinkercap;	/* both the head and tail of the thinker list */

//int			activethinkers;	/* debug count */
//int			activemobjs;	/* debug count */

/*
===============
=
= P_InitThinkers
=
===============
*/

void P_InitThinkers (void)
{
	thinkercap.prev = thinkercap.next  = &thinkercap;
	mobjhead.next = mobjhead.prev = LPTR_TO_NNSPTR((void *)&mobjhead);
	freemobjhead.next = freemobjhead.prev = LPTR_TO_NNSPTR((void *)&freemobjhead);
	freestaticmobjhead.next = freestaticmobjhead.prev = LPTR_TO_NNSPTR((void *)&freestaticmobjhead);
	limbomobjhead.next = limbomobjhead.prev = LPTR_TO_NNSPTR((void*)&limbomobjhead);
}

/*
===============
=
= P_SpawnThinker_
=
===============
*/

void *P_SpawnThinker_ (int size, int thinker_offset)
{
	void *p = Z_Malloc(size, PU_LEVSPEC);
	D_memset(p, 0, size);
	P_AddThinker((void *)((char *)p + thinker_offset));
	return p;
}

/*
===============
=
= P_AddThinker
=
= Adds a new thinker at the end of the list
=
===============
*/

void P_AddThinker (thinker_t *thinker)
{
	thinkercap.prev->next = thinker;
	thinker->next = &thinkercap;
	thinker->prev = thinkercap.prev;
	thinkercap.prev = thinker;
}


/*
===============
=
= P_RemoveThinker
=
= Deallocation is lazy -- it will not actually be freed until its
= thinking turn comes up
=
===============
*/

void P_RemoveThinker (thinker_t *thinker)
{
	thinker->function = (think_t)-1;
}

/*
===============
=
= P_RunThinkers
=
===============
*/

void P_RunThinkers (void)
{
	thinker_t	*currentthinker;
	
	//activethinkers = 0;
	
	currentthinker = thinkercap.next;
	while (currentthinker != &thinkercap)
	{
		if (currentthinker->function == (think_t)-1)
		{	/* time to remove it */
			currentthinker->next->prev = currentthinker->prev;
			currentthinker->prev->next = currentthinker->next;
			Z_Free (currentthinker);
		}
		else
		{
			if (currentthinker->function)
			{
				currentthinker->function (currentthinker);
			}
			//activethinkers++;
		}
		currentthinker = currentthinker->next;
	}
}

/*============================================================================= */

/* 
=================== 
= 
= P_RunMobjBase  
=
= Run stuff that doesn't happen every tick
=================== 
*/ 

void	P_RunMobjBase (void)
{
	P_RunMobjBase2 ();
}

/*============================================================================= */

/*
==============
=
= P_CheckCheats
=
==============
*/
 
void P_CheckCheats (void)
{
	int i;
	int buttons;
	int oldbuttons;
	const int stuff_combo = BT_A | BT_B | BT_C | BT_UP;
	const int godmode_combo = BT_X | BT_Y | BT_Z | BT_UP;
	player_t* p;
	boolean automap = (players[consoleplayer].automapflags & AF_ACTIVE) != 0;
	extern VINT showAllThings;
	extern VINT showAllLines;

	if (netgame)
		return;
	if (!gamepaused)
		return;

	buttons = ticrealbuttons;
	oldbuttons = oldticrealbuttons;

	if ((buttons & stuff_combo) == stuff_combo 
		&& (oldbuttons & stuff_combo) != stuff_combo)
	{
		if (automap)
		{
			showAllThings ^= 1;
			return;
		}
		/* free stuff */
		p = &players[0];
		for (i = 0; i < NUMCARDS; i++)
			p->cards[i] = true;
		p->armorpoints = 200;
		p->armortype = 2;
		for (i = 0; i < NUMWEAPONS; i++)
		{
			if (i == wp_supershotgun)
			{
				if (sprites[SPR_SGN2].numframes == 0)
					continue;
			}
			p->weaponowned[i] = true;
		}
		for (i = 0; i < NUMAMMO; i++)
		{
			p->ammo[i] = p->maxammo[i] = 500;
		}
	}

	if ((buttons & godmode_combo) == godmode_combo 
		&& (oldbuttons & godmode_combo) != godmode_combo)
	{
		if (automap)
		{
			showAllLines ^= 1;
			return;
		}
		/* godmode */
		players[0].cheats ^= CF_GODMODE;
	}
}
  
void G_DoReborn (int playernum); 
void G_DoLoadLevel (void);

/*
=================
=
= P_Ticker
=
=================
*/

int		ticphase;

#define frtc 0                         /* 32X timing stats: unused here */

int P_Ticker (void)
{
	int		start;
	int		ticstart;
	player_t	*pl;
	int 	playernum;

	if (demoplayback)
	{
		if (M_Ticker())
			return ga_exitdemo;
	}


	while (!I_RefreshLatched () )
	;		/* wait for refresh to latch all needed data before */
			/* running the next tick */


    // bank-switch to the page with map data
	I_SetBankPage(segspage);

	gameaction = ga_nothing;

/* */
/* check for pause and cheats */
/* */
	P_CheckCheats ();
	
/* */
/* do option screen processing */
/* */

	for (playernum = 0, pl = players; playernum < MAXPLAYERS; playernum++, pl++)
		if (playeringame[playernum])
			O_Control(pl);

	if (gameaction != ga_nothing)
		return gameaction;

	/* */
	/* run player actions */
	/* */
	if (gamepaused)
		return 0;

	start = frtc;
	for (playernum = 0, pl = players; playernum < MAXPLAYERS; playernum++, pl++)
		if (playeringame[playernum])
		{
			if (pl->playerstate == PST_REBORN)
				G_DoReborn(playernum);
			AM_Control(pl);
			P_PlayerThink(pl);
		}
	playertics = frtc - start;

#ifdef THINKERS_30HZ
	start = frtc;
	P_RunThinkers();
	thinkertics = frtc - start;
#endif

	if (gametic != prevgametic)
	{
		ticstart = frtc;

#ifndef THINKERS_30HZ
		start = frtc;
		P_RunThinkers();
		thinkertics = frtc - start;
#endif

		start = frtc;
		P_CheckSights();
		sighttics = frtc - start;

		start = frtc;
		P_RunMobjBase();
		basetics = frtc - start;

		start = frtc;
		P_RunMobjLate();
		latetics = frtc - start;

		P_UpdateSpecials();

		P_RespawnSpecials();

		ST_Ticker();			/* update status bar */

		HUD_Ticker();

		tictics = frtc - ticstart;
	}

	return gameaction;		/* may have been set to ga_died, ga_completed, */
							/* or ga_secretexit */
}


/* 
============= 
= 
= DrawPlaque 
= 
============= 
*/ 
 
void DrawPlaque (jagobj_t *pl)
{
	clearscreen = 2;
}

/* 
============= 
= 
= DrawPlaque 
= 
============= 
*/ 


/* 
============= 
= 
= P_Drawer 
= 
= draw current display 
============= 
*/ 
 
 
void P_Drawer (void) 
{ 	
	boolean automapactive = (players[consoleplayer].automapflags & AF_ACTIVE) != 0;
	boolean optionsactive = (players[consoleplayer].automapflags & AF_OPTIONSACTIVE) != 0;
	static boolean o_wasactive, am_wasactive = false;
	viewdef_t vd_;

	vd = &vd_;

	extern	boolean	debugscreenactive;

	drawtics = frtc;

	if ((!optionsactive && o_wasactive) || (!automapactive && am_wasactive)) {
		clearscreen = 2;
	}
	clearscreen = 2; /* every flip clears the back buffer */

	if (clearscreen > 0) {
		int width = viewportWidth * (lowres ? 2 : 1);

		I_ResetLineTable();

		if (width == 320)
			I_ClearFrameBuffer();
		else
			DrawTiledBackground();

		I_DrawSbar();
		
		if (clearscreen == 2 || optionsactive)
			ST_ForceDraw();
		clearscreen--;
	}

	if (initmathtables)
	{
		R_InitMathTables();
		initmathtables--;
	}

	/* view the guy you are playing */
	{
		int t0 = I_GetFRTCounter();
		R_RenderPlayerView(consoleplayer);
		vb_prof[1] = I_GetFRTCounter() - t0;
	}
	ST_Drawer();

	Mars_R_SecWait();

	if (automapactive)
		AM_Drawer();

	if (demoplayback)
		M_Drawer();
	if (optionsactive)
		O_Drawer();

	o_wasactive = optionsactive;
	am_wasactive = automapactive;

	drawtics = frtc - drawtics;

	if (debugscreenactive)
		I_DebugScreen();

	if (players[consoleplayer].message != NULL)
	{
		HUD_AddMessage(players[consoleplayer].message);
		players[consoleplayer].message = NULL;
	}
	HUD_Drawer ();
}
 
 
extern	 VINT		ticremainder[MAXPLAYERS];

void P_Start (void)
{
	int i;
	extern boolean canwipe;

	/* load a level */
	G_DoLoadLevel();

	AM_Start ();
	for (i = 0; i < MAXPLAYERS; i++)
	{
		players[i].automapflags = 0;
		players[i].ticremainder = 0;
	}
	M_ClearRandom ();

#ifndef VB_BENCH	/* the benchmark plays the same whatever the start-up time */
	if (!demoplayback && !demorecording)
		if (!netgame)
			P_RandomSeed(I_GetTime());
#endif

	clearscreen = 2;
	canwipe = true;
}

void P_Stop (void)
{
	M_Stop();
	Z_FreeTags (mainzone);
	HUD_Init();
}

void P_Update (void)
{
	int ticratebak;

	ticratebak = ticsperframe;

	if (viewportWidth >= 320 && ticsperframe < 3)
		ticsperframe = 3;

	I_Update();

	ticsperframe = ticratebak;
}
