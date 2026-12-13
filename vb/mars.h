/*
  Virtual Boy replacement for mars.h: the secondary-CPU commands are queued
  in vb_comm4 and executed synchronously by vb_run_secondary(), which
  the primary calls whenever d32xr would wait for the other CPU.
*/
#ifndef _MARS_H
#define _MARS_H

#include "marshw.h"

enum
{
	MARS_SECCMD_NONE,
	MARS_SECCMD_CLEAR_CACHE,
	MARS_SECCMD_BREAK,
	MARS_SECCMD_R_WALL_PREP_NODRAW,
	MARS_SECCMD_R_WALL_PREP,
	MARS_SECCMD_R_DRAW_PLANES,
	MARS_SECCMD_R_DRAW_SPRITES,
	MARS_SECCMD_M_ANIMATE_FIRE,
	MARS_SECCMD_S_INIT_DMA,
	MARS_SECCMD_AM_DRAW,
	MARS_SECCMD_P_SIGHT_CHECKS,
	MARS_SECCMD_MELT_DO_WIPE,
	MARS_SECCMD_S_INIT_ROQ_DMA,
	MARS_SECCMD_NUMCMDS
};

void Mars_Sec_R_Setup(void);
void Mars_Sec_R_WallPrep(void);
void Mars_Sec_R_SegCommands(void);
void Mars_Sec_R_DrawPlanes(void);
void Mars_Sec_R_PreDrawPlanes(void);
void Mars_Sec_R_SpritePrep(void);
void Mars_Sec_R_DrawSprites(void);
void Mars_Sec_P_CheckSights(void);
void Mars_Sec_M_AnimateFire(void);
void Mars_Sec_AM_Drawer(void);

static inline void vb_post(int cmd)
{
	MARS_SYS_COMM4 = cmd;
}

#define Mars_R_SecWait() vb_run_secondary()

static inline void Mars_CommSlaveClearCache(void) { }

/* r_phase2: the wall prep runs after R_BSP has produced every seg */
static inline void Mars_R_BeginWallPrep(int draw)
{
	vb_run_secondary();
	MARS_SYS_COMM6 = 0;
	if (!draw)
		return;
	vb_post(MARS_SECCMD_R_WALL_PREP);
}
static inline void Mars_R_WallNext(void) { }
static inline void Mars_R_EndWallPrep(void)
{
	*(volatile int8_t *)&MARS_SYS_COMM6 = -2;
}

static inline void Mars_R_BeginDrawPlanes(void)
{
	vb_run_secondary();
	MARS_SYS_COMM6 = 0;
	vb_post(MARS_SECCMD_R_DRAW_PLANES);
}
static inline void Mars_R_EndDrawPlanes(void) { vb_run_secondary(); }

static inline void Mars_R_BeginDrawSprites(void)
{
	vb_run_secondary();
	vb_post(MARS_SECCMD_R_DRAW_SPRITES);
}
static inline void Mars_R_EndDrawSprites(void) { vb_run_secondary(); }

static inline void Mars_M_BeginDrawFire(void) { vb_run_secondary(); vb_post(MARS_SECCMD_M_ANIMATE_FIRE); }
static inline void Mars_M_EndDrawFire(void) { vb_run_secondary(); }

static inline void Mars_AM_BeginDrawer(void) { vb_run_secondary(); vb_post(MARS_SECCMD_AM_DRAW); }
static inline void Mars_AM_EndDrawer(void) { vb_run_secondary(); }

static inline void Mars_P_BeginCheckSights(void) { vb_run_secondary(); MARS_SYS_COMM6 = 0; vb_post(MARS_SECCMD_P_SIGHT_CHECKS); }
static inline void Mars_P_EndCheckSights(void) { vb_run_secondary(); }


static inline void Mars_InitSoundDMA(int initfull) { (void)initfull; }
static inline void Mars_InitRoQSoundDMA(int init) { (void)init; }

#endif
