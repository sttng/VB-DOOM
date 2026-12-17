/* W_wad.c */

#include "doomdef.h"
#include "zx0.h"
#include <stdio.h>

/* include "r_local.h" */

/*============= */
/* GLOBALS */
/*============= */

typedef struct
{
	char		identification[4];		/* should be IWAD */
	int			numlumps;
	int			infotableofs;
} wadinfo_t;

static VINT cd_pwad_cache_size = -1;
static VINT cd_pwad_cache_num_lumps = 0;

wadfile_t wadfile[MAXWADS];
static VINT wadnum = 0;

void strupr (char *s)
{
	char	c;
	
    while ( (c = *s) != 0)
	{
		if (c >= 'a' && c <= 'z')
			c -= 'a'-'A';
		*s++ = c;
	}
}


/* unpacks a ZX0-packed lump (zx0.h) */
void decode(unsigned char* input, unsigned char* output)
{
	zx0_t z = ZX0_INIT(input);
	unsigned n;
	while ((n = zx0_next(&z)) != 0) {
		const unsigned char *src = output - z.offset;
		if (z.state == ZX0_LITERALS) {
			src = z.in;
			z.in += n;
		}
		do *output++ = *src++; while (--n);
	}
}

/*
============================================================================

						LUMP BASED ROUTINES

============================================================================
*/

/*
====================
=
= W_InitCDPWAD
=
====================
*/

void W_InitCDPWAD (int wadnum, const char *name)
{
	int 			l;
	char 			*ptr;
	wadfile_t 		*wad;

	if (wadnum <= PWAD_NONE || wadnum >= MAXWADS)
	{
		I_Error ("wadnum %d", wadnum);
		return;
	}

	if (wadnum == PWAD_CD)
		cd_pwad_cache_size = -1;

	if (name[0] == '\0')
		return;

	wad = &wadfile[wadnum];
	wad->firstlump = wadfile[wadnum-1].numlumps;

	wad = &wadfile[wadnum];
	wad->firstlump = wadfile[wadnum-1].numlumps;
	wad->fileptr = wadfile[0].fileptr;
	return;
	wad->cdlength = I_OpenCDFileByName(name, &wad->cdoffset);
	if (wad->cdlength <= 0)
		return;

	l = sizeof(wadinfo_t);
	if (I_ReadCDFile(l) < 0)
		I_Error("Reading %d bytes failed", l);

	ptr = I_GetCDFileBuffer();

	if (D_strncasecmp(((wadinfo_t*)ptr)->identification,"PWAD",4))
		I_Error ("Wad file doesn't have PWAD id\n");
	wad->numlumps = LITTLELONG(((wadinfo_t*)ptr)->numlumps);
	wad->infotableofs = LITTLELONG(((wadinfo_t*)ptr)->infotableofs);
}

/*
====================
=
= W_Init
=
====================
*/

void W_Init (void)
{
	int				infotableofs;
	wadfile_t 		*wad;

	wadnum = 0;
	D_memset(wadfile, 0, sizeof(wadfile));

	wad = &wadfile[0];
	wad->fileptr = I_WadBase ();

	if (D_strncasecmp(((wadinfo_t*)wad->fileptr)->identification,"IWAD",4))
		I_Error ("Wad file doesn't have IWAD id\n");
	
	wad->numlumps = BIGLONG(((wadinfo_t*)wad->fileptr)->numlumps);

	infotableofs = BIGLONG(((wadinfo_t*)wad->fileptr)->infotableofs);
	wad->lumpinfo = (lumpinfo_t *) (wad->fileptr + infotableofs);

	W_InitCDPWAD(PWAD_CD, SOUNDS_PWAD_NAME);
}

/*
====================
=
= W_GetWadForLump
=
====================
*/
static wadfile_t *W_GetWadForLump (int lumpnum)
{
	int i;

	if (lumpnum < 0)
		return &wadfile[0];

	for (i = wadnum; i > 0; i--) {
		if (lumpnum >= wadfile[i].firstlump && lumpnum < wadfile[i].firstlump+wadfile[i].numlumps)
			break;
	}
	return &wadfile[i];
}

/*
====================
=
= W_CacheWADLumps
=
====================
*/
int W_CacheWADLumps (lumpinfo_t *li, int numlumps, VINT *lumps, boolean setpwad)
{
	int n;
	wadfile_t *rwad = NULL;
	wadfile_t *wad;

	D_memset(li, 0, numlumps*sizeof(*li));

	n = 0;
	if (numlumps > 0)
	{
		int i, l;
		for (i = 0; i < numlumps; i++) {
			l = lumps[i];
			if (l < 0)
				continue;
			wad = W_GetWadForLump(lumps[i]);
			if (setpwad)
			{
				if (rwad == NULL)
					rwad = wad;
				else if (wad != rwad)
					break; // only allow lumps from the same WAD
			}
			D_memcpy(&li[n], &wad->lumpinfo[l - wad->firstlump], sizeof(lumpinfo_t));
			n++;
		}
	}

	if (!setpwad)
		return n;

	wad = &wadfile[wadnum];
	wad->numlumps = n;
	wad->lumpinfo = li;
	return n;
}

/*
====================
=
= W_LoadPWAD
=
====================
*/
void W_LoadPWAD (int wadnum_)
{
	int i, l;
	wadfile_t *wad;
	lumpinfo_t *li;

	if (wadnum_ == PWAD_NONE) {
		wadnum = PWAD_NONE;
		return;
	}

	wadnum = wadnum_;
	wad = &wadfile[wadnum];

	wad->numlumps = 0;
	wad->cdlength = 0;
	return;

	I_OpenCDFileByOffset(wad->cdlength, wad->cdoffset);

	if (wadnum == PWAD_CD && cd_pwad_cache_size != -1) {
		wad->numlumps = cd_pwad_cache_num_lumps;
		wad->lumpinfo = I_GetCDFileCache(cd_pwad_cache_size);
		return;
	}

	I_SeekCDFile(wad->infotableofs, SEEK_SET);

	l = wad->numlumps*sizeof(lumpinfo_t);
	if (I_ReadCDFile(l) < 0)
		I_Error("Reading %d bytes failed", l);

	li = I_GetCDFileBuffer();
	wad->lumpinfo = li;

	for (i = 0; i < wad->numlumps; i++) {
		li[i].filepos = LITTLELONG(li[i].filepos);
		li[i].size = LITTLELONG(li[i].size);
	}

	if (wadnum == PWAD_CD)
	{
		cd_pwad_cache_size = l;
		cd_pwad_cache_num_lumps = wad->numlumps;
		I_SetCDFileCache(l);
	}
}

/*
====================
=
= W_CheckWadForName
=
= Returns -1 if name not found
=
====================
*/

static int	W_CheckWadForName (wadfile_t *wad, const char *name, int start, int end)
{
	char	name8[12];
	int		v1,v2;
	lumpinfo_t	*lump_p;

/* make the name into two integers for easy compares */
	D_memset (name8,0,sizeof(name8));
	D_strncpy (name8,name,8);
	name8[8] = 0;			/* in case the name was a full 8 chars */
	strupr (name8);			/* case insensitive */

	v1 = *(int *)name8;
	v2 = *(int *)&name8[4];


/* scan backwards so patch lump files take precedence */
	lump_p = wad->lumpinfo + end;

	/* used for stripping out the hi bit of the first character of the */
	/* name of the lump */

#if defined(i386) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__	/* the V810 too */
#define HIBIT (1<<7)
#else
#define HIBIT (1<<31)
#endif

	while (lump_p-- != wad->lumpinfo + start)
		if (*(int *)&lump_p->name[4] == v2
		&&  (*(int *)lump_p->name & ~HIBIT) == v1)
			return lump_p - wad->lumpinfo;


	return -1;
}

int	W_CheckRangeForName (const char *name, int start, int end)
{
	int l;
	wadfile_t *wad;

	wad = W_GetWadForLump(start);
	if (start < 0 || end < 0)
		return -1;
	if (end > wad->numlumps + wad->firstlump)
		end = wad->numlumps + wad->firstlump;

	l = W_CheckWadForName(wad, name, start - wad->firstlump, end - wad->firstlump);
	if (l < 0)
		return l;
	return wad->firstlump + l;
}

int	W_CheckNumForName (const char *name)
{
	int i;
	for (i = wadnum; i >= 0; i--) {
		int l = W_CheckWadForName(&wadfile[i], name, 0, wadfile[i].numlumps);
		if (l >= 0) {
			return wadfile[i].firstlump + l;
		}
	}
	return -1;
}


/*
====================
=
= W_GetNumForName
=
= Calls W_CheckNumForName, but bombs out if not found
=
====================
*/

int	W_GetNumForName_ (const char *name, const char *func)
{
	int	i;

	i = W_CheckNumForName (name);
	if (i != -1)
		return i;

	I_Error ("%s: %s not found!", func, name);
	return -1;
}


/*
====================
=
= W_LumpLength
=
= Returns the buffer size needed to load the given lump
=
====================
*/

int W_LumpLength (int lump)
{
	wadfile_t *wad;

	if (lump < 0)
		I_Error("W_LumpLength: %i < 0", lump);

	wad = W_GetWadForLump(lump);
	if (lump >= wad->firstlump+wad->numlumps)
		I_Error ("W_LumpLength: %i >= numlumps",lump);
	return BIGLONG(wad->lumpinfo[lump-wad->firstlump].size);
}


/*
====================
=
= W_ReadLump
=
= Loads the lump into the given buffer, which must be >= W_LumpLength()
=
====================
*/

int W_ReadLump (int lump, void *dest)
{
	lumpinfo_t	*l;
	volatile int size;
	wadfile_t 	*wad;
	volatile boolean compressed;

	if (lump < 0)
		I_Error("W_ReadLump: %i < 0", lump);
	wad = W_GetWadForLump(lump);
	if (lump >= wad->firstlump+wad->numlumps)
		I_Error ("W_ReadLump: %i >= numlumps",lump);

	l = &wad->lumpinfo[lump-wad->firstlump];
	// cache the file size because W_GetLumpData can overwrite 
	// the memory region that stores the lump info - the l pointer
	size = BIGLONG(l->size);
	compressed = l->name[0] & 0x80;

	W_ReadLumpData(lump, dest, compressed);

	return size;
}



/*
====================
=
= W_CacheLumpNum
=
====================
*/

void	*W_CacheLumpNum (int lump, int tag)
{
	void* cache;
	volatile int len;
	volatile boolean compressed;
	wadfile_t *wad;
	lumpinfo_t	*l;

	if (lump < 0)
		I_Error("W_CacheLumpNum: %i < 0", lump);
	wad = W_GetWadForLump(lump);
	if (lump >= wad->firstlump+wad->numlumps)
		I_Error ("W_CacheLumpNum: %i >= numlumps",lump);
	if (tag != PU_STATIC)
		I_Error("W_CacheLumpNum: %i tag != PU_STATIC", lump);

	l = &wad->lumpinfo[lump-wad->firstlump];
	// cache the file size because W_GetLumpData can overwrite 
	// the memory region that stores the lump info - the l pointer
	len = BIGLONG(l->size);
	compressed = l->name[0] & 0x80;

	cache = Z_Malloc(len+1, tag);

	W_ReadLumpData(lump, cache, compressed);

	((char *)cache)[len] = '\0';

	return cache;
}


/*
====================
=
= W_CacheLumpName
=
====================
*/

void	*W_CacheLumpName (const char *name, int tag)
{
	return W_CacheLumpNum (W_GetNumForName(name), tag);
}

/*
====================
=
= W_GetNameForNum
=
====================
*/

const char *W_GetNameForNum (int lump)
{
	wadfile_t *wad;

	if (lump < 0)
		I_Error("W_GetNameForNum: %i < 0", lump);
	wad = W_GetWadForLump(lump);
	if (lump >= wad->firstlump+wad->numlumps)
		I_Error ("W_GetNameForNum: %i >= numlumps",lump);

	return wad->lumpinfo[lump-wad->firstlump].name;
}

/*
====================
=
= W_GetRawLumpData
====================
*/

void * W_GetRawLumpData_(int lump, const char *func)
{
	wadfile_t *wad;
	lumpinfo_t* l;

	if (lump < 0)
		I_Error("%s: %i < 0", func, lump);

	wad = W_GetWadForLump(lump);
	if (lump >= wad->firstlump+wad->numlumps)
		I_Error ("%s: %i >= numlumps", func, lump);

	l = &wad->lumpinfo[lump-wad->firstlump];
	return I_RemapPtr((void*)(wad->fileptr + BIGLONG(l->filepos)));
}

/*
====================
=
= W_GetLumpData
====================
*/

void * W_GetLumpData_(int lump, const char *func)
{
	wadfile_t *wad;
	lumpinfo_t* l;
	volatile int pos;

	if (lump < 0)
		I_Error("%s: %i < 0", func, lump);

	wad = W_GetWadForLump(lump);
	if (lump >= wad->firstlump+wad->numlumps)
		I_Error ("%s: %i >= numlumps", func, lump);

	l = &wad->lumpinfo[lump-wad->firstlump];
	pos = BIGLONG(l->filepos);
	if (l->name[0] & 0x80)
	{
		// compressed
		volatile int len = BIGLONG(l->size);

		byte *src = I_RemapPtr((void*)(wad->fileptr + pos));
		byte *dest = I_TempBuffer(len);

		decode(src, dest);

		return dest;
	}
	else 
	{
		return I_RemapPtr((void*)(wad->fileptr + pos));
	}
}

void * W_ReadLumpData_(int lump, const char *func, void *dest, boolean compressed)
{
	wadfile_t *wad;
	lumpinfo_t* l;
	void *src;

	if (lump < 0)
		I_Error("%s: %i < 0", func, lump);

	wad = W_GetWadForLump(lump);
	if (lump >= wad->firstlump+wad->numlumps)
		I_Error ("%s: %i >= numlumps", func, lump);

	l = &wad->lumpinfo[lump-wad->firstlump];
	src = I_RemapPtr((void*)(wad->fileptr + BIGLONG(l->filepos)));
	if (compressed)
		decode(src, dest);
	else
		D_memcpy(dest, src, BIGLONG(l->size));
	return dest;
}

boolean W_IsIWad(int lump)
{
	return true;
}

boolean W_IsCompressed_(int lump, const char *func)
{
	wadfile_t *wad;
	lumpinfo_t* l;

	if (lump < 0)
		I_Error("%s: %i < 0", func, lump);

	wad = W_GetWadForLump(lump);
	if (lump >= wad->firstlump+wad->numlumps)
		I_Error ("%s: %i >= numlumps", func, lump);

	l = &wad->lumpinfo[lump-wad->firstlump];
	return ( l->name[0] & 0x80 ) != 0;
}
