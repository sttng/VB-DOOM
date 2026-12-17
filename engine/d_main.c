/* D_main.c  */
 
#include "doomdef.h" 
#include <string.h>
#ifdef VB_BENCH
#include "p_local.h"
void P_Telefrag (mobj_t *thing, fixed_t x, fixed_t y);
#endif

VINT		alwaysrun = 0;
VINT 		handedness = 0;
VINT		rumble = 0;

int			gamevbls;		/* may not really be vbls in multiplayer */
VINT	vblsinframe;		/* range from ticrate to ticrate*2 */

VINT		ticsperframe = MINTICSPERFRAME;

int			maxlevel;			/* highest level selectable in menu (1-25) */
jagobj_t	*backgroundpic;

unsigned	*demo_p, *demobuffer;

boolean canwipe = false;

char 		cd_pwad_name[64] = { '\0' };

int 		ticstart;


/*============================================================================ */


#define WORDMASK	3

/*
====================
=
= D_memset
=
====================
*/

void D_memset (void *dest, int val, size_t count)
{
	memset(dest, val, count);
}

void fast_memcpy(void *dest, const void *src, int count);

void D_memcpy (void *dest, const void *src, size_t count)
{
	memcpy (dest, src, count);
}


void D_strncpy (char *dest, const char *src, int maxcount)
{
	byte	*p1;
	const byte *p2;

	p1 = (byte *)dest;
	p2 = (const byte *)src;
	while (maxcount--)
		if (! (*p1++ = *p2++) )
			return;
}

int D_strncasecmp (const char *s1, const char *s2, int len)
{
	while (*s1 && *s2)
	{
		int c1 = *s1, c2 = *s2;

		if (c1 >= 'A' && c1 <= 'Z') c1 += 'a' - 'A';
		if (c2 >= 'A' && c2 <= 'Z') c2 += 'a' - 'A';

		if (c1 != c2)
			return c1 - c2;

		s1++;
		s2++;

		if (!--len)
			return 0;
	}
	return *s1 - *s2;
}

// insertion sort
void D_isort(int* a, int len)
{
	int i;

	if (len <= 1) return;

    for (i = 1; i < len; i++)
    {
        int t = a[i];
        int* p = &a[i - 1];

        while (p >= a && *p > t)
        {
            *(p + 1) = *p;
            p--;
        }
        *(p + 1) = t;
    }
}


/*
===============
=
= M_Random
=
= Returns a 0-255 number
=
===============
*/

unsigned char rndtable[256] = {
	0,   8, 109, 220, 222, 241, 149, 107,  75, 248, 254, 140,  16,  66 ,
	74,  21, 211,  47,  80, 242, 154,  27, 205, 128, 161,  89,  77,  36 ,
	95, 110,  85,  48, 212, 140, 211, 249,  22,  79, 200,  50,  28, 188 ,
	52, 140, 202, 120,  68, 145,  62,  70, 184, 190,  91, 197, 152, 224 ,
	149, 104,  25, 178, 252, 182, 202, 182, 141, 197,   4,  81, 181, 242 ,
	145,  42,  39, 227, 156, 198, 225, 193, 219,  93, 122, 175, 249,   0 ,
	175, 143,  70, 239,  46, 246, 163,  53, 163, 109, 168, 135,   2, 235 ,
	25,  92,  20, 145, 138,  77,  69, 166,  78, 176, 173, 212, 166, 113 ,
	94, 161,  41,  50, 239,  49, 111, 164,  70,  60,   2,  37, 171,  75 ,
	136, 156,  11,  56,  42, 146, 138, 229,  73, 146,  77,  61,  98, 196 ,
	135, 106,  63, 197, 195,  86,  96, 203, 113, 101, 170, 247, 181, 113 ,
	80, 250, 108,   7, 255, 237, 129, 226,  79, 107, 112, 166, 103, 241 ,
	24, 223, 239, 120, 198,  58,  60,  82, 128,   3, 184,  66, 143, 224 ,
	145, 224,  81, 206, 163,  45,  63,  90, 168, 114,  59,  33, 159,  95 ,
	28, 139, 123,  98, 125, 196,  15,  70, 194, 253,  54,  14, 109, 226 ,
	71,  17, 161,  93, 186,  87, 244, 138,  20,  52, 123, 251,  26,  36 ,
	17,  46,  52, 231, 232,  76,  31, 221,  84,  37, 216, 165, 212, 106 ,
	197, 242,  98,  43,  39, 175, 254, 145, 190,  84, 118, 222, 187, 136 ,
	120, 163, 236, 249 
};
VINT rndindex = 0;
VINT prndindex = 0;

int P_Random (void)
{
	prndindex = (prndindex+1)&0xff;
	return rndtable[prndindex];
}

int M_Random (void)
{
	rndindex = (rndindex+1)&0xff;
	return rndtable[rndindex];
}

void M_ClearRandom (void)
{
	rndindex = prndindex = 0;
}

void P_RandomSeed(int seed)
{
	prndindex = seed & 0xff;
}


void M_ClearBox (fixed_t *box)
{
	box[BOXTOP] = box[BOXRIGHT] = D_MININT;
	box[BOXBOTTOM] = box[BOXLEFT] = D_MAXINT;
}

void M_AddToBox (fixed_t *box, fixed_t x, fixed_t y)
{
	if (x<box[BOXLEFT])
		box[BOXLEFT] = x;
	else if (x>box[BOXRIGHT])
		box[BOXRIGHT] = x;
	if (y<box[BOXBOTTOM])
		box[BOXBOTTOM] = y;
	else if (y>box[BOXTOP])
		box[BOXTOP] = y;
}

  
/*=============================================================================  */
 
static inline unsigned LocalToNet (unsigned cmd)
{
	return cmd;
}

static inline unsigned NetToLocal (unsigned cmd)
{
	return cmd;
}

 
/*=============================================================================  */

VINT	ticrate = 4;
VINT	ticsinframe;	/* how many tics since last drawer */
int		ticon;

#ifdef VB_BENCH
/* benchmark build: one tic per frame and a fixed input script, so every
   build draws the same frames. vb_bench[0] is the time of frames
   BENCH_FIRST..BENCH_FIRST+BENCH_FRAMES-1 (20 us units); R_RenderPlayerView
   adds the phase times to vb_bench[1..5] */
int		vb_bench[8];
volatile int vb_bench_done;

/* its setup: Low detail, the map (0: startmap), and a place to stand at
   instead of the level's start (x, y in map units, angle in degrees).
   In ROM and volatile, so that a test script can run one build with
   several setups by patching these words in the image (they end with
   BENCH_CFG_MAGIC) */
#ifndef BENCH_LOW
#define BENCH_LOW 0
#endif
#ifdef BENCH_AT
#define BENCH_PLACE 1, BENCH_AT
#else
#define BENCH_PLACE 0, 0, 0, 0
#endif
const volatile int vb_bench_cfg[8] __attribute__((section(".rodata.vb_bench_cfg"))) =
	{ BENCH_LOW, 0, BENCH_PLACE, BENCH_CFG_MAGIC };

static void bench_place(void)
{
	pmovework_t tm;
	mobj_t *mo = players[consoleplayer].mo;
	const fixed_t x = vb_bench_cfg[3] << FRACBITS, y = vb_bench_cfg[4] << FRACBITS;

	P_Telefrag(mo, x, y);
	mo->flags |= MF_TELEPORT;
	P_TryMove2(&tm, mo, x, y, R_PointInSubsector(x, y));
	mo->flags &= ~MF_TELEPORT;
	mo->z = mo->floorz;
	mo->angle = (angle_t)vb_bench_cfg[5] * (ANG90 / 90);
	mo->momx = mo->momy = mo->momz = 0;
	players[consoleplayer].viewz = mo->z + VIEWHEIGHT;
}

/* the result on screen once the walk is over, for a run on hardware: the
   time of the BENCH_FRAMES frames and their average rate */
static ATTR_LATE_CODE void bench_show(void)
{
	char buf[64];	/* D_vsnprintf ignores its size argument */
	const int t = vb_bench[0] > 0 ? vb_bench[0] : 1, ms = t / 50;
	const int fps100 = (BENCH_FRAMES * 100 * 5000) / (t / 10);

	I_Print8(0, 1, vb_bench_cfg[0] ? "BENCHMARK, LOW DETAIL" : "BENCHMARK, FULL DETAIL");
	D_snprintf(buf, sizeof(buf), "%d FRAMES IN %d.%d%d%d S", BENCH_FRAMES, ms / 1000, ms / 100 % 10, ms / 10 % 10, ms % 10);
	I_Print8(0, 2, buf);
	D_snprintf(buf, sizeof(buf), "%d.%d%d FRAMES A SECOND", fps100 / 100, fps100 / 10 % 10, fps100 % 10);
	I_Print8(0, 3, buf);
}

static int bench_buttons(int t)
{
	int b;
	if (t < 40 || t >= BENCH_FIRST + BENCH_FRAMES)
		return 0;                       /* stand */
	if (t < 100)
		b = BT_LEFT | BT_MOVELEFT;      /* turn */
	else if (t >= 130 && t < 140)
		b = BT_UP | BT_MOVEUP | BT_RIGHT | BT_MOVERIGHT;
	else
		b = BT_UP | BT_MOVEUP;          /* walk */
	if (t % 24 < 2)
		b |= BT_A | BT_ATTACK;          /* shoot now and then: sound effects */
	return b;
}
#endif
int		frameon;
int		ticrealbuttons, oldticrealbuttons;
boolean	mousepresent;

extern	VINT	lasttics;

degenmobj_t	emptymobj;
 
/*
===============
=
= MiniLoop
=
===============
*/
int (*mltick)(void);	/* the ticker of the running MiniLoop */

ATTR_LATE_CODE int MiniLoop ( void (*start)(void),  void (*stop)(void)
		,  int (*ticker)(void), void (*drawer)(void)
		,  void (*update)(void) )
{
	int		i;
	int		exit;
	int		buttons;
	int		mx, my;
	boolean wipe = canwipe;
	boolean firstdraw = true;

#ifdef VB_BENCH
	wipe = false;	/* the benchmark starts counting at a fixed frame either way */
#endif
	HUD_Init();
	I_LoadFonts();
	if (wipe)
		I_MeltStart();

/* */
/* setup (cache graphics, etc) */
/* */
	start ();
	I_ClearBackBuffer();	/* level set-up leaves its scratch data there */
	exit = 0;
	mltick = ticker;
	
	if (netgame)
		I_NetReady();

	ticon = 0;
	frameon = 0;
	
	gametic = 0;
	prevgametic = 0;

	gameaction = ga_nothing;
	gamevbls = 0;
	vblsinframe = 0;
	lasttics = 0;

	for (i = 0; i < MAXPLAYERS; i++)
	{
		players[i].ticbuttons = players[i].oldticbuttons = 0;
		players[i].ticmousex = players[i].ticmousey = 0;
	}

	do
	{

/* */
/* adaptive timing based on previous frame */
/* */
		if (demoplayback || demorecording)
			vblsinframe = TICVBLS;
		else
		{
			vblsinframe = lasttics;
			if (vblsinframe > TICVBLS*2)
				vblsinframe = TICVBLS*2;
#if 0
			else if (vblsinframe < TICVBLS)
				vblsinframe = TICVBLS;
#endif
		}
#ifdef VB_BENCH
		vblsinframe = TICVBLS;
#endif

/* */
/* get buttons for next tic */
/* */
		for (i = 0; i < MAXPLAYERS; i++)
		{
			players[i].oldticbuttons = players[i].ticbuttons;
		}
		oldticrealbuttons = ticrealbuttons;

		buttons = I_ReadControls();
		buttons |= I_ReadMouse(&mx, &my);
#ifdef VB_BENCH
		buttons = bench_buttons(ticon);
#endif
		if (demoplayback)
		{
			players[consoleplayer].ticmousex = 0;
			players[consoleplayer].ticmousey = 0;
		}
		else
		{
			players[consoleplayer].ticmousex = mx;
			players[consoleplayer].ticmousey = my;
		}

		players[consoleplayer].ticbuttons = buttons;
		ticrealbuttons = buttons;

		if (demoplayback)
		{
			players[consoleplayer].ticbuttons = buttons = *demo_p++;
		}

		if (netgame)	/* may also change vblsinframe */
			players[consoleplayer ^ 1].ticbuttons
				= NetToLocal(I_NetTransfer(LocalToNet(players[consoleplayer].ticbuttons)));

		gamevbls += vblsinframe;

		if (demorecording)
		{
#ifdef MARS_USE_SRAM_DEMO
			I_WriteU32SRAM((intptr_t)demo_p, buttons);
#else
			*demo_p = buttons;
#endif
			demo_p++;
		}
		
		if ((demorecording || demoplayback) && (buttons & BT_PAUSE) )
		{
			exit = ga_exitdemo; // Demo finished by choice, not by death
			break;
		}

		if (gameaction == ga_warped || gameaction == ga_startnew)
		{
			exit = gameaction;	/* hack for NeXT level reloading and net error */
			break;
		}

		if (!firstdraw)
		{
			if (update)
				update();
		}
		firstdraw = false;

		S_PreUpdateSounds();

		ticon++;
		if (gamevbls / TICVBLS > gametic)
			gametic++;
#ifdef VB_BENCH
		if (ticon == BENCH_FIRST / 2 && vb_bench_cfg[2])
			bench_place();
		{
			static int t0;
			if (ticon == BENCH_FIRST)
				t0 = I_GetFRTCounter();
			if (ticon == BENCH_FIRST + BENCH_FRAMES)
				vb_bench[0] = I_GetFRTCounter() - t0, vb_bench_done = 1;
		}
#endif
		{
			int t0 = I_GetFRTCounter();
			exit = ticker();
			vb_prof[0] = I_GetFRTCounter() - t0;
		}

		S_UpdateSounds();

		/* */
		/* sync up with the refresh */
		/* */
		while (!I_RefreshCompleted())
			;

		drawer();
#ifdef VB_BENCH
		if (vb_bench_done)
			bench_show();
#endif

		if (!exit && wipe)
		{
			/* the new screen's first frame is drawn, the old screen is
			   still shown. Not in link play: the two consoles' melts
			   don't take the same time */
			if (!netgame)
				I_Melt();
			wipe = false;
		}

		prevgametic = gametic;

#if 0
while (!I_RefreshCompleted ())
;	/* DEBUG */
#endif

	} while (!exit);

	stop ();

	for (i = 0; i < MAXPLAYERS; i++)
		players[i].mo = (mobj_t *)&emptymobj;	/* for net consistency checks */

	return exit;
} 
 


/*=============================================================================  */

void ClearEEProm (void);
void DrawSinglePlaque (jagobj_t *pl);

jagobj_t	*titlepic;

static char* credits[2];
static short creditspage;

int TIC_Abortable (void)
{
	int buttons = players[consoleplayer].ticbuttons;
	int oldbuttons = players[consoleplayer].oldticbuttons;

	if (titlepic == NULL)
		return 1;
	if (ticon < TICVBLS)
		return 0;
	if (ticon >= (gameinfo.titleTime + gameinfo.creditsTime))
		return 1;		/* go on to next demo */
	if (ticon >= gameinfo.titleTime && creditspage != 0 && !credits[creditspage-1])
		return 1;


	if ( (buttons & BT_A) && !(oldbuttons & BT_A) )
		return ga_exitdemo;
	if ( (buttons & BT_B) && !(oldbuttons & BT_B) )
		return ga_exitdemo;
	if ( (buttons & BT_C) && !(oldbuttons & BT_C) )
		return ga_exitdemo;
	if ( (buttons & BT_START) && !(oldbuttons & BT_START) )
		return ga_exitdemo;

	return 0;
}


/*============================================================================= */

/* The start-up screens of Virtual Boy games, once at power-on, before the
   title: the precaution warning, then the alignment screen (as VUEngine's
   recreation of Nintendo's lays it out: the logo on its panel, VBALIGN,
   at screen depth, for the focus; corner marks, VBMARK, that both eyes
   together show in all four corners, for the eyepieces' spacing). Each
   fades in and waits for Start, as Nintendo's games do: the warning from
   2.7 s, held or pressed; the alignment screen from 1.4 s, a new press.
   Times in 1/60 s (I_GetTime) */
#define STARTUP_FADE	30
#define WARN_WAIT		162
#define ALIGN_WAIT		84

static int startup_t0, startup_out;
static jagobj_t *alignpic, *markpic;

static ATTR_LATE_CODE void START_Startup(void)
{
	int i;
	I_SetFade(0, 1);
	for (i = 0; i < 2; i++)
	{
		I_ClearFrameBuffer();
		UpdateBuffer();
	}
	startup_t0 = I_GetTime();
	startup_out = 0;
}

static ATTR_LATE_CODE void STOP_Startup(void)
{
	int i;
	/* faded out: blank both buffers before the brightness is back */
	for (i = 0; i < 2; i++)
	{
		I_ClearFrameBuffer();
		UpdateBuffer();
	}
	I_SetFade(1, 1);
}

static ATTR_LATE_CODE int TIC_Startup(int wait, boolean newpress)
{
	int buttons = players[consoleplayer].ticbuttons;
	int oldbuttons = players[consoleplayer].oldticbuttons;
	int t = I_GetTime() - startup_t0;

	if (startup_out)
		return t - startup_out >= STARTUP_FADE;
	if (t >= wait && (buttons & BT_START) && !(newpress && (oldbuttons & BT_START)))
		startup_out = t;
	return 0;
}

static ATTR_LATE_CODE void startup_fade(void)
{
	int t = I_GetTime() - startup_t0;
	if (startup_out)
		t = STARTUP_FADE - (t - startup_out);
	I_SetFade(t < 0 ? 0 : t > STARTUP_FADE ? STARTUP_FADE : t, STARTUP_FADE);
}

static ATTR_LATE_CODE int TIC_Warning(void) { return TIC_Startup(WARN_WAIT, false); }
static ATTR_LATE_CODE int TIC_Align(void) { return TIC_Startup(ALIGN_WAIT, true); }

void print(int x, int y, const char *string);
int print_width(const char *string);

static ATTR_LATE_CODE void DRAW_Warning(void)
{
	/* every flip clears the buffer, so each frame draws it */
	static const char *const lines[] = {
		"Important", "", "read instruction and", "precaution booklets", "before operating"
	};
	int i;
	for (i = 0; i < 5; i++)		/* the menu font's small capitals (in_main.c), centred */
		print((320 - print_width(lines[i])) / 2, 70 + 16 * i, lines[i]);
	startup_fade();
}

static ATTR_LATE_CODE void DRAW_Align(void)
{
	/* 320-wide coordinates: the screen's 384 start at -32 */
	I_DrawPicEyes(alignpic, (320 - BIGSHORT(alignpic->width)) / 2, 64, 3);
	I_DrawPicEyes(markpic, -32, 0, 1);
	I_DrawPicEyes(markpic, 336, 208, 1);
	I_DrawPicEyes(markpic, 336, 0, 2);
	I_DrawPicEyes(markpic, -32, 208, 2);
	startup_fade();
}

/* from START_Title, which MiniLoop calls before it sets itself up */
static ATTR_LATE_CODE void RunStartup(void)
{
	static boolean done;
	boolean wipe = canwipe;
	int a, m;

	if (done)
		return;
	done = true;
	canwipe = false;
	MiniLoop(START_Startup, STOP_Startup, TIC_Warning, DRAW_Warning, UpdateBuffer);
	a = W_CheckNumForName("VBALIGN");
	m = W_CheckNumForName("VBMARK");
	if (a >= 0 && m >= 0)
	{
		/* stored packed: in the zone while shown */
		alignpic = W_CacheLumpNum(a, PU_STATIC);
		markpic = W_CacheLumpNum(m, PU_STATIC);
		MiniLoop(START_Startup, STOP_Startup, TIC_Align, DRAW_Align, UpdateBuffer);
		Z_Free(markpic);
		Z_Free(alignpic);
		alignpic = markpic = NULL;
	}
	canwipe = wipe;
}


ATTR_LATE_CODE void START_Title(void)
{
	int		i;

	RunStartup();

	for (i = 0; i < 2; i++)
	{
		I_ClearFrameBuffer();
		UpdateBuffer();
	}

	titlepic = NULL;
	credits[0] = credits[1] = NULL;
	creditspage = 0;

	if (!(gameinfo.titleTime + gameinfo.creditsTime))
		return;

	if (*gameinfo.titlePage || *gameinfo.creditsPage) {
		VINT lumps[3], titlelump = -1;
		char lumpname[3][9];
		lumpinfo_t li[3];

		W_LoadPWAD(PWAD_CD);

		if (*gameinfo.titlePage)
		{
			D_strncpy(lumpname[0], gameinfo.titlePage, 8);
			lumpname[0][8] = '\0';
			lumps[0] = W_CheckNumForName(gameinfo.titlePage);
		}
		else
		{
			lumps[0] = -1;
		}
		titlelump = lumps[0];	/* its number in the IWAD; the numbers below are the temporary PWAD's */

		if (*gameinfo.creditsPage)
		{
			/* build a temp in-memory PWAD */
			for (i = 0; i < 2; i++)
			{
				char name[9];
				D_strncpy(name, gameinfo.creditsPage, 8);
				name[7] += i;
				name[8] = '\0';
				memcpy(lumpname[1+i], name, 9);
				lumps[1+i] = W_CheckNumForName(name);
			}
		}
		else
		{
			lumps[1] = lumps[2] = -1;
		}

		W_CacheWADLumps(li, 3, lumps, true);

		for (i = 0; i < 3; i++)
		{
			if (lumps[i] < 0)
				continue;
			lumps[i] = W_GetNumForName(lumpname[i]);
		}

		if (lumps[0] < 0)
			titlelump = -1;

		for (i = 0; i < 2; i++)
		{
			if (lumps[1+i] < 0)
				break;
			credits[i] = W_CacheLumpNum(lumps[1+i], PU_STATIC);
		}

		W_LoadPWAD(PWAD_NONE);

		if (titlelump >= 0)
			titlepic = W_CacheLumpNum(titlelump, PU_STATIC);	/* stored packed */
	}

	S_StartSongByName(gameinfo.titleMus, 0, gameinfo.titleCdTrack);

	I_InitMenuFire(titlepic);
}

ATTR_LATE_CODE void STOP_Title (void)
{
	int i;

	/* the loop leaves its last frame drawn but not shown. Show it: the
	   next screen then starts on a cleared buffer, where it would have
	   the picture's rows below its own first frame */
	if (titlepic)
		UpdateBuffer();
	for (i = 0; i < 2; i++)
	{
		if (credits[i])
			Z_Free(credits[i]);
		credits[i] = NULL;
	}

	I_StopMenuFire();
	if (titlepic)
		Z_Free(titlepic);
	titlepic = NULL;

	if (!gameinfo.titleTime)
		return;

	S_StopSong();
}

static void DRAW_RightString(int x, int y, const char* str)
{
	int len = I_Print8Len(str);
	I_Print8(x - len * 8, y, str);
}

static void DRAW_CenterString(int y, const char* str)
{
	int len = I_Print8Len(str);
	I_Print8((320 - len * 8) / 2, y, str);
}

static void DRAW_LineCmds(char *lines)
{
	int y;
	static const char* dots = "...";
	int dots_len = mystrlen(dots);
	int x_right = (320 - dots_len*8) / 2 - 2;
	int x_left = (320 + dots_len*8) / 2;
	char* p = lines;

	y = 0;
	while (1) {
		char *end = D_strchr(p, '\n');
		char* str = p, *nextl;
		char cmd = str[0];
		char inc = str[1];
		char bak = 0;

		if (!cmd || !inc)
			break;

		str += 3;
		if (end)
		{
			nextl = end + 1;
			if (*(end - 1) == '\r')
				--end;
			bak = *end;
			*end = '\0';
		}
		else
		{
			nextl = NULL;
		}

		switch (cmd) {
		case 'c':
			DRAW_CenterString(y, str);
			break;
		case 'r':
			DRAW_RightString(x_right, y, str);
			break;
		case 'l':
			I_Print8(x_left, y, str);
			break;
		}

		if (inc == 'i')
		{
			y++;
		}

		if (nextl)
			*end = bak;
		else
			break;
		p = nextl;
	}
}

#define TITLE_PROMPT_Y 208

ATTR_LATE_CODE void DRAW_Title (void)
{
	int tic = ticon;
	int page;

	if (gameinfo.titleTime && tic < gameinfo.titleTime)
	{
		/* the title picture and the fire (m_fire.c), a blinking prompt */
		I_DrawMenuFire();
		if ((tic / 24) & 1)
			I_Print8Outline((320 - 11 * 8) / 2, TITLE_PROMPT_Y, "PRESS START");
		return;
	}

	tic -= gameinfo.titleTime;
	page = tic >= gameinfo.creditsTime/2 ? 2 : 1;
	if (page != creditspage)
	{
		creditspage = page;
		if (credits[page-1])
			DoubleBufferSetup();
	}

	if (credits[creditspage-1])
		DRAW_LineCmds(credits[creditspage-1]);
}

void RunMenu (void);

void RunTitle (void)
{
	startskill = sk_medium;
	startmap = 1;
	starttype = gt_single;
	consoleplayer = 0;
	startsave = -1;
	canwipe = false;
	MiniLoop (START_Title, STOP_Title, TIC_Abortable, DRAW_Title, UpdateBuffer);
	canwipe = true;
}

#define MAX_ATTRACT_DEMOS 10

__attribute((noinline))
static unsigned *LoadDemoNum(const char *demoname)
{
	int l;
	unsigned *demo;

	// loading demo from CD is going to write some data into
	// the framebuffer, so store a copy of the framebuffer,
	// and blit the stored copy after we finished loading the demo
	I_StoreScreenCopy();

	// avoid zone memory fragmentation which is due to happen
	// if the demo lump cache is tucked after the level zone.
	// this will cause shrinking of the zone area available
	// for the level data after each demo playback and eventual
	// Z_Malloc failure
	Z_FreeTags(mainzone);

	W_LoadPWAD(PWAD_CD);

	demo = NULL;

	l = W_CheckNumForName(demoname);
	if (l >= 0)
		demo = W_CacheLumpNum(l, PU_STATIC);

	W_LoadPWAD(PWAD_NONE);

	I_RestoreScreenCopy();

	return demo;
}

static void RunAttractDemos (void)
{
	int i;
	int exit = ga_exitdemo;
	boolean first = true;

	if (gameinfo.noAttractDemo)
		return;

	do {
		for (i = 0; i < MAX_ATTRACT_DEMOS; i++)
		{
			unsigned *demo;
			char demoname[9];

			D_snprintf(demoname, sizeof(demoname), "DEMO%1d", i+1);

			demo = LoadDemoNum(demoname);

			if (!demo && first)
				return;
			if (!demo)
				break;

			first = false;
			exit = G_PlayDemoPtr (demo);
			Z_Free(demo);

			if (exit == ga_exitdemo)
				break;
		}
	} while (exit != ga_exitdemo);
}

__attribute((noinline))
static void PrepMenu (void)
{
	I_StoreScreenCopy();

	M_Start();

	I_RestoreScreenCopy();

}

void RunMenu (void)
{
	PrepMenu();

	RunAttractDemos();

	M_Stop();

	if (consoleplayer == 0)
	{
		if (starttype != gt_single)
		{
			I_NetSetup();
		}
	}

	if (startsave != -1)
		G_LoadGame(startsave);
	else
		G_InitNew(startskill, startmap, starttype);

	G_RunGame ();
}

/*============================================================================ */


 
/* 
============= 
= 
= D_DoomMain 
= 
============= 
*/ 
 
VINT		startskill = sk_medium;
#ifdef VB_STARTMAP
VINT		startmap = VB_STARTMAP;
#else
VINT		startmap = 1;
#endif
VINT		starttype = gt_single;
VINT		startsave = -1;

void D_DoomMain (void)
{
	byte	*mem;
	int		size;
	int     cin_allowpause = 0;


start:
	mem = I_ZoneBase (&size);

	if (cd_pwad_name[0] != '\0') {
		gameaction = ga_cinematic;
		I_PlayCinematic(cd_pwad_name, mem, size, cin_allowpause);
		cd_pwad_name[0] = '\0';
		gameaction = ga_nothing;
	}

D_printf ("C_Init\n");
	C_Init ();		/* set up object list / etc	  */
D_printf ("Z_Init\n");
	Z_Init (); 
D_printf ("W_Init\n");
	W_Init ();
D_printf ("I_Init\n");
	I_Init (); 
D_printf ("S_Init\n");
	S_Init ();
D_printf ("R_Init\n");
	R_Init (); 
D_printf ("P_Init\n");
	P_Init (); 
D_printf("ST_Init\n");
	ST_Init ();
D_printf("O_Init\n");
	O_Init ();

gameselect:
	G_DeInit();

	S_DeInitMusic();



D_printf ("S_InitMusic\n");
	S_InitMusic();
D_printf("G_Init\n");
	G_Init();

/*========================================================================== */

D_printf ("DM_Main\n");

/*	while (1)	RunDemo ("DEMO1"); */

/*	MiniLoop (F_Start, F_Stop, F_Ticker, F_Drawer, UpdateBuffer); */

/*G_InitNew (startskill, startmap, gt_deathmatch); */
/*G_RunGame (); */


#ifdef VB_AUTOSTART
#ifdef VB_BENCH
	if (vb_bench_cfg[1])
		startmap = vb_bench_cfg[1];
#endif
	G_InitNew (startskill, startmap, gt_single);
	G_RunGame ();
#endif

	RunTitle();

	RunMenu();

	gameaction = 0;
	goto gameselect;
}
