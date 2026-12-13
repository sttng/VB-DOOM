/* vbstubs.c - sound/CD/save/misc stubs for the Virtual Boy build */
#include "doomdef.h"
#include "mars.h"
#include "vbport.h"

/* ---- music and sound effects: vbsound.c ---- */
int S_SongForName(const char *str) { return -1; }
void S_SetMusicType(int t) { }
void S_SetSoundDriver(int newdrv) { }
void S_SetSPCMDir(const char *dir) { }
int S_CDAvailable(void) { return 0; }
void S_InitMusic(void) { }
void S_DeInitMusic(void) { }

void Mars_PlayTrack(char usecd, int playtrack, const char *name, int offset, int length, char looping) { }
void Mars_StopTrack(void) { }
void Mars_SetMusicVolume(uint8_t volume) { }
int Mars_GetMusicStatus(void) { return 0; }
void Mars_UpdateCD(void) { }
void Mars_Finish(void) { }
void Mars_InitMDVDP(void) { }
void Mars_SetVDPPri(int sel) { }
void Mars_MCDOpenTray(void) { }
void Mars_LoadWordColumnFromMDVRAM(int c, const uint16_t *length_offsets, int count) { }

/* ---- CD ---- */
int I_OpenCDFileByName(const char *name, int *poffset) { return 0; }
void I_OpenCDFileByOffset(int length, int offset) { }
void *I_GetCDFileBuffer(void) { return NULL; }
int I_SeekCDFile(int offset, int whence) { return -1; }
int I_ReadCDFile(int length) { return -1; }
void I_SetCDFileCache(int length) { }
void *I_GetCDFileCache(int length) { return NULL; }
int I_ReadCDDirectory(const char *path, char **pbuf) { return 0; }
int I_PlayCinematic(const char *fn, void *mem, size_t size, int allowpause) { return 0; }

/* ---- network: vbnet.c ---- */

