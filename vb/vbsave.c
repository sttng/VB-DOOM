/*
  Victor Luchits

  The MIT License (MIT)

  Copyright (c) 2021 Victor Luchits

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
*/

#include "doomdef.h"
#include "vbport.h"
#include "r_local.h"

#define SRAM_MAGIC1		0xDE
#define SRAM_MAGIC2		0xAD

#define SRAM_VERSION	4
#define SRAM_OPTVERSION	5
#define SRAM_MAXSLOTS	10
#define SRAM_SLOTSIZE	200

typedef struct __attribute((packed))
{
	uint8_t version;
	uint8_t skill;
	uint8_t netgame;
	uint8_t mapnumber;
	char unused[32];       /* was a WAD name: kept for older saves */
	char mapname[32];

	playerresp_t resp[MAXPLAYERS];
} savegame_t;

typedef struct __attribute((packed))
{
	int8_t version;
	int8_t detailmode;
	int8_t norumble;       /* 1: Rumble off (older saves hold 0: on) */
	int8_t viewport;
	int8_t sfxvolume;
	int8_t musicvolume;
	int8_t musictype;
	uint8_t magic1;
	int8_t alwaysrun;
	uint8_t magic2;
	int8_t lowres;
	uint8_t ticsperframe;
	int8_t handedness;
} saveopts_t;

static char saveslotguard[SRAM_SLOTSIZE - sizeof(savegame_t)] __attribute__((unused));
static char optslotguard[SRAM_SLOTSIZE - sizeof(saveopts_t)] __attribute__((unused));

#define optslotnumber (SRAM_MAXSLOTS - 1)
#define optslotoffset (optslotnumber * SRAM_SLOTSIZE)


void ReadGame(int slotnumber)
{
	savegame_t sg;
	const int offset = slotnumber * SRAM_SLOTSIZE;

	if (slotnumber >= optslotnumber)
		return;

	D_memset(&sg, 0, sizeof(savegame_t));

	I_ReadSRAM((void*)&sg, offset, sizeof(savegame_t));

	if (sg.version != SRAM_VERSION)
		return;

	startskill = sg.skill;
	starttype = sg.netgame;
	startmap = sg.mapnumber;
	starttype = sg.netgame;
	D_memcpy(playersresp, sg.resp, sizeof(playerresp_t)*MAXPLAYERS);
}

static void SaveGameExt(int slotnumber, int mapnum, const char *mapname)
{
	savegame_t sg;
	const int offset = slotnumber * SRAM_SLOTSIZE;

	if (slotnumber >= optslotnumber)
		return;

	D_memset(&sg, 0, sizeof(sg));
	sg.version = SRAM_VERSION;
	sg.skill = gameskill;
	sg.netgame = netgame;
	sg.mapnumber = mapnum & 0xFF;
	D_snprintf(sg.mapname, sizeof(sg.mapname), "%s", mapname);
	D_memcpy(sg.resp, playersresp, sizeof(playerresp_t)*MAXPLAYERS);

	I_WriteSRAM((void*)&sg, offset, sizeof(savegame_t));
}

void SaveGame(int slotnumber)
{
	SaveGameExt(slotnumber, gamemapinfo->mapNumber, DMAPINFO_STRFIELD(gamemapinfo, name));
}

void QuickSave(int nextmap, const char *mapname)
{
	SaveGameExt(0, nextmap, mapname);
}

boolean GetSaveInfo(int slotnumber, VINT* mapnum, VINT* skill, VINT *mode, char *mapname)
{
	savegame_t sg;
	const int offset = slotnumber * SRAM_SLOTSIZE;

	if (slotnumber >= optslotnumber)
		return false;

	D_memset(&sg, 0, sizeof(savegame_t));

	I_ReadSRAM((void*)&sg, offset, sizeof(savegame_t));

	if (sg.version != SRAM_VERSION)
		return false;
	if (sg.netgame >= gt_deathmatch)
		sg.netgame = gt_single;
	/* the name may lack its 0 if the SRAM was damaged */
	sg.mapname[sizeof(sg.mapname) - 1] = '\0';

	*mapnum = sg.mapnumber;
	*skill = sg.skill;
	*mode = sg.netgame;

	D_snprintf(mapname, sizeof(sg.mapname), "%s", sg.mapname);

	return true;
}

int SaveCount(void)
{
	int i;
	uint8_t temp;
	int offset = 0;

	// the last slot is used for storing game options
	for (i = 0; i < optslotnumber; i++) {
		I_ReadSRAM(&temp, offset, 1);
		if (temp != SRAM_VERSION)
			break;
		offset += SRAM_SLOTSIZE;
	}

	return i;
}

int MaxSaveCount(void)
{
	return optslotnumber;
}

static void SaveOptions(void)
{
	saveopts_t so;

	D_memset(&so, 0, sizeof(saveopts_t));

	so.version = SRAM_OPTVERSION;
	so.detailmode = detailmode;
	so.viewport = viewportNum;
	so.sfxvolume = sfxvolume;
	so.musicvolume = musicvolume;
	so.musictype = musictype;
	so.ticsperframe = ticsperframe;
	so.alwaysrun = alwaysrun;
	so.handedness = handedness;
	so.norumble = !rumble;
	so.magic1 = SRAM_MAGIC1;
	so.magic2 = SRAM_MAGIC2;
	so.lowres = lowres;

	I_WriteSRAM((void*)&so, optslotoffset, sizeof(saveopts_t));
}

static void ReadOptions(void)
{
	saveopts_t so;

	D_memset(&so, 0, sizeof(saveopts_t));

	I_ReadSRAM((void*)&so, optslotoffset, sizeof(saveopts_t));

	if (so.version != SRAM_OPTVERSION)
		return;

	if (so.detailmode < detmode_potato || so.detailmode >= MAXDETAILMODES)
		so.detailmode = DETAILMODE_DEFAULT;
	if (so.sfxvolume > 64)
		so.sfxvolume = 64;
	if (so.musicvolume > 64)
		so.musicvolume = 64;
	if (so.musictype < mustype_none || so.musictype > mustype_fm)
		so.musictype = mustype_fm;
	if (so.ticsperframe < MINTICSPERFRAME || so.ticsperframe > MAXTICSPERFRAME)
		so.ticsperframe = MINTICSPERFRAME;
	if (so.alwaysrun < 0 || so.alwaysrun > 1)
		so.alwaysrun = 0;
	if (so.viewport < 0 || so.viewport >= numViewports)
		so.viewport = R_DefaultViewportSize();
	if (so.handedness < 0 || so.handedness > 1)
		so.handedness = 0;
	if (so.norumble < 0 || so.norumble > 1)
		so.norumble = 0;

	detailmode = so.detailmode;
	sfxvolume = so.sfxvolume;
	musicvolume = so.musicvolume;
	viewportNum = so.viewport;
	musictype = so.musictype;
	ticsperframe = so.ticsperframe;
	alwaysrun = so.alwaysrun;
	lowres = so.lowres;
	handedness = so.handedness;
	rumble = !so.norumble;
}

void ClearEEProm(void)
{
	saveopts_t so;

	D_memset(&so, 0, sizeof(saveopts_t));

	I_WriteSRAM((void*)&so, optslotoffset, sizeof(saveopts_t));
}

void ReadEEProm(void)
{
	sfxvolume = 64;
	musicvolume = 64;
	viewportNum = R_DefaultViewportSize();
	musictype = mustype_fm;
	alwaysrun = 0;
	ticsperframe = MINTICSPERFRAME;
	detailmode = DETAILMODE_DEFAULT;
	lowres = false;
	handedness = 0;
	rumble = 1;

	ReadOptions();
}

void WriteEEProm(void)
{
	SaveOptions();
}

/* ------------------------------------------------------------------------ */
/* the secret demo recording (L + R held when a new game starts): SRAM after
   the save slots holds a header (DM, version, skill, map, number of runs),
   then runs of one tic's buttons (4 bytes, little-endian) and how many tics
   they last (1 byte). tools/mk32xvbwad.py makes a demo lump of it. */

#define DEMO_OFS		2048
#define DEMO_HDR		8
#define DEMO_VERSION	1
#define DEMO_MAXRUNS	((8192 - DEMO_OFS - DEMO_HDR) / 5)

_Static_assert(DEMO_OFS >= SRAM_MAXSLOTS * SRAM_SLOTSIZE, "demo area");

static unsigned demo_run, demo_runtics;
static int demo_runs, demo_skill, demo_map;
static boolean demo_full;

static void DemoPutRun(void)
{
	uint8_t r[5];

	if (!demo_runtics)
		return;
	if (demo_runs >= DEMO_MAXRUNS)
	{
		demo_full = true;
		return;
	}
	r[0] = demo_run; r[1] = demo_run >> 8; r[2] = demo_run >> 16; r[3] = demo_run >> 24;
	r[4] = demo_runtics;
	I_WriteSRAM(r, DEMO_OFS + DEMO_HDR + demo_runs * 5, 5);
	demo_runs++;
	demo_runtics = 0;
}

void I_DemoRecStart(int skill, int map)
{
	uint8_t h[DEMO_HDR] = { 0 };

	I_WriteSRAM(h, DEMO_OFS, DEMO_HDR);	/* no demo until it is done */
	demo_skill = skill;
	demo_map = map;
	demo_runs = 0;
	demo_runtics = 0;
	demo_full = false;
}

/* false once the SRAM is full: the recording ends */
boolean I_DemoRecTic(unsigned buttons)
{
	if (demo_runtics && (buttons != demo_run || demo_runtics == 255))
		DemoPutRun();
	if (demo_full)
		return false;
	if (!demo_runtics)
		demo_run = buttons;
	demo_runtics++;
	return true;
}

void I_DemoRecStop(void)
{
	uint8_t h[DEMO_HDR];

	DemoPutRun();
	h[0] = 'D'; h[1] = 'M'; h[2] = DEMO_VERSION;
	h[3] = demo_skill; h[4] = demo_map; h[5] = demo_runs; h[6] = demo_runs >> 8; h[7] = 0;
	I_WriteSRAM(h, DEMO_OFS, DEMO_HDR);
}
