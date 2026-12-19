/* W_wad.c */

#include "doomdef.h"
#include "zx0.h"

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

wadfile_t wadfile;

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
= W_Init
=
====================
*/

void W_Init (void)
{
	int				infotableofs;

	wadfile.fileptr = I_WadBase ();

	if (D_strncasecmp(((wadinfo_t*)wadfile.fileptr)->identification,"IWAD",4))
		I_Error ("Wad file doesn't have IWAD id\n");
	
	/* the directory is little-endian, the V810's order (tools/vbwad.py) */
	wadfile.numlumps = LITTLELONG(((wadinfo_t*)wadfile.fileptr)->numlumps);
	if ((unsigned)wadfile.numlumps > 0xffff)
		I_Error ("WAD from an older tools/: build it again");

	infotableofs = LITTLELONG(((wadinfo_t*)wadfile.fileptr)->infotableofs);
	wadfile.lumpinfo = (lumpinfo_t *) (wadfile.fileptr + infotableofs);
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

static int	W_CheckWadForName (const char *name, int start, int end)
{
	char	name8[12];
	int		v1,v2;
	lumpinfo_t	*lump_p;

/* make the name into two integers for easy compares */
	D_memset (name8,0,sizeof(name8));
	D_strncpy (name8,name,8);
	name8[8] = 0;			/* in case the name was a full 8 chars */
	strupr (name8);			/* case insensitive */

	v1 = *(int_alias_t *)name8;
	v2 = *(int_alias_t *)&name8[4];


/* scan backwards so patch lump files take precedence */
	lump_p = wadfile.lumpinfo + end;

	/* used for stripping out the hi bit of the first character of the */
	/* name of the lump */

#if defined(i386) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__	/* the V810 too */
#define HIBIT (1<<7)
#else
#define HIBIT (1<<31)
#endif

	while (lump_p-- != wadfile.lumpinfo + start)
		if (*(int_alias_t *)&lump_p->name[4] == v2
		&&  (*(int_alias_t *)lump_p->name & ~HIBIT) == v1)
			return lump_p - wadfile.lumpinfo;


	return -1;
}

int	W_CheckRangeForName (const char *name, int start, int end)
{
	if (start < 0 || end < 0)
		return -1;
	if (end > wadfile.numlumps)
		end = wadfile.numlumps;
	return W_CheckWadForName(name, start, end);
}

int	W_CheckNumForName (const char *name)
{
	return W_CheckWadForName(name, 0, wadfile.numlumps);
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

	if (lump < 0)
		I_Error("W_LumpLength: %i < 0", lump);

	if (lump >= wadfile.numlumps)
		I_Error ("W_LumpLength: %i >= numlumps",lump);
	return LITTLELONG(wadfile.lumpinfo[lump].size);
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
	volatile boolean compressed;

	if (lump < 0)
		I_Error("W_ReadLump: %i < 0", lump);
	if (lump >= wadfile.numlumps)
		I_Error ("W_ReadLump: %i >= numlumps",lump);

	l = &wadfile.lumpinfo[lump];
	// cache the file size because W_GetLumpData can overwrite 
	// the memory region that stores the lump info - the l pointer
	size = LITTLELONG(l->size);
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
	lumpinfo_t	*l;

	if (lump < 0)
		I_Error("W_CacheLumpNum: %i < 0", lump);
	if (lump >= wadfile.numlumps)
		I_Error ("W_CacheLumpNum: %i >= numlumps",lump);
	if (tag != PU_STATIC)
		I_Error("W_CacheLumpNum: %i tag != PU_STATIC", lump);

	l = &wadfile.lumpinfo[lump];
	// cache the file size because W_GetLumpData can overwrite 
	// the memory region that stores the lump info - the l pointer
	len = LITTLELONG(l->size);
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

	if (lump < 0)
		I_Error("W_GetNameForNum: %i < 0", lump);
	if (lump >= wadfile.numlumps)
		I_Error ("W_GetNameForNum: %i >= numlumps",lump);

	return wadfile.lumpinfo[lump].name;
}

/*
====================
=
= W_GetRawLumpData
====================
*/

void * W_GetRawLumpData_(int lump, const char *func)
{
	lumpinfo_t* l;

	if (lump < 0)
		I_Error("%s: %i < 0", func, lump);

	if (lump >= wadfile.numlumps)
		I_Error ("%s: %i >= numlumps", func, lump);

	l = &wadfile.lumpinfo[lump];
	return (void*)(wadfile.fileptr + LITTLELONG(l->filepos));
}

/*
====================
=
= W_GetLumpData
====================
*/

void * W_GetLumpData_(int lump, const char *func)
{
	lumpinfo_t* l;
	volatile int pos;

	if (lump < 0)
		I_Error("%s: %i < 0", func, lump);

	if (lump >= wadfile.numlumps)
		I_Error ("%s: %i >= numlumps", func, lump);

	l = &wadfile.lumpinfo[lump];
	pos = LITTLELONG(l->filepos);
	if (l->name[0] & 0x80)
	{
		// compressed
		volatile int len = LITTLELONG(l->size);

		byte *src = (void*)(wadfile.fileptr + pos);
		byte *dest = I_TempBuffer(len);

		decode(src, dest);

		return dest;
	}
	else 
	{
		return (void*)(wadfile.fileptr + pos);
	}
}

void * W_ReadLumpData_(int lump, const char *func, void *dest, boolean compressed)
{
	lumpinfo_t* l;
	void *src;

	if (lump < 0)
		I_Error("%s: %i < 0", func, lump);

	if (lump >= wadfile.numlumps)
		I_Error ("%s: %i >= numlumps", func, lump);

	l = &wadfile.lumpinfo[lump];
	src = (void*)(wadfile.fileptr + LITTLELONG(l->filepos));
	if (compressed)
		decode(src, dest);
	else
		D_memcpy(dest, src, LITTLELONG(l->size));
	return dest;
}

boolean W_IsCompressed_(int lump, const char *func)
{
	lumpinfo_t* l;

	if (lump < 0)
		I_Error("%s: %i < 0", func, lump);

	if (lump >= wadfile.numlumps)
		I_Error ("%s: %i >= numlumps", func, lump);

	l = &wadfile.lumpinfo[lump];
	return ( l->name[0] & 0x80 ) != 0;
}
