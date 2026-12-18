/* soundst.h */

typedef struct
{
	short lump;
} musicinfo_t;

/*============================================================================ */

enum
{
	mustype_none,
	mustype_fm
};

extern	VINT	sfxvolume;			/* range 0 - 64 */
extern	VINT 	musicvolume;		/* range 0 - 64 */
extern	VINT	musictype;

/*============================================================================ */

void S_Init(void);
void S_Clear (void);
void S_StartSound(mobj_t *mobj, int sound_id);
void S_StartFixedSound(int sound_id, fixed_t *origin);
int S_HasSound(int sound_id);	/* the WAD has it */
void S_UpdateSounds(void);
int S_PreUpdateSounds(void); // returns the number of sound channels currently playing
void S_SetMusicType(int t);
