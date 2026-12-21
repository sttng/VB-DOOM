/* hostmain.c - run the VB build of the engine on the PC (32-bit) for testing:
   simulated VIP memory, scripted input, PGM dumps of displayed frames */
#include "doomdef.h"
#include "vbport.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t vb_vram_sim[0x40000] __attribute__((aligned(16)));
uint8_t *vb_wadbase;
volatile unsigned vb_vblank_count;
static int front = 0;
static int frame = 0;
static int maxframes = 100;
static int dumpevery = 10;
static const char *script = "";
static int brt[3];


void vb_hal_init(void) { }
void vb_hal_pad_start(void) { }

unsigned vb_hal_read_pad(void)
{
	/* script: comma separated "frames:keys" with keys from u d l r U D L R a b s t T m */
	const char *p = script;
	int f = 0;
	while (*p) {
		int n = atoi(p);
		const char *c = strchr(p, ':');
		unsigned k = 0;
		if (!c) break;
		c++;
		while (*c && *c != ',') {
			switch (*c) {
			case 'u': k |= K_LU; break; case 'd': k |= K_LD; break;
			case 'l': k |= K_LL; break; case 'r': k |= K_LR; break;
			case 'U': k |= K_RU; break; case 'D': k |= K_RD; break;
			case 'L': k |= K_RL; break; case 'R': k |= K_RR; break;
			case 'a': k |= K_A; break; case 'b': k |= K_B; break;
			case 's': k |= K_STA; break; case 't': k |= K_RT; break;
			case 'm': k |= K_SEL; break; case 'T': k |= K_LT; break;
			}
			c++;
		}
		if (frame >= f && frame < f + n)
			return k;
		f += n;
		p = *c ? c + 1 : c;
	}
	return 0;
}

int vb_hal_frt(void) { static int t; return t += 100; }
void vb_hal_error(const char *msg) { fprintf(stderr, "I_Error: %s (frame %d)\n", msg, frame); exit(1); }
int vb_hal_front(void) { return front; }
/* the melt asks once per step: with MELTDUMP set, each step's displayed
   picture goes to out/m####.pgm (left eye); the flip after a melt reports
   whether the melted picture ended up equal to the new frame */
static int melt_steps;
static void dump_melt(void);
unsigned vb_hal_frames(void)
{
	static unsigned n;
	if (melt_steps++ && getenv("MELTDUMP"))
		dump_melt();
	return n++;
}
int vb_hal_flip_busy(void) { return 0; }
static int bright = 32;
void vb_hal_set_brightness(int level) { bright = level; brt[0] = level; brt[1] = 2 * level; brt[2] = level; }
void vb_hal_fade(int to, int frames, int atflip) { (void)frames; (void)atflip; brt[0] = bright * to >> 8; brt[1] = 2 * bright * to >> 8; brt[2] = bright * to >> 8; }
int vb_hal_fading(void) { return 0; }

/* the status bar world (31) as the VIP draws it over the framebuffer:
   GX, GY, MY, W, H from the world, its map in BGMap 0, palette 0xE4 */
static void sbar_world(uint8_t *img, int eye)
{
	static const unsigned chrbase[4] = { 0x06000, 0x0E000, 0x16000, 0x1E000 };
	const uint16_t *w = (const uint16_t *)(vb_vram_sim + VB_WORLD + 31 * 32);
	const uint16_t *map = (const uint16_t *)(vb_vram_sim + VB_BGMAP);
	int gx, gy, my, ww, hh, x, y;
	if (!(w[0] & (eye ? 0x4000 : 0x8000)))
		return;
	gx = (int16_t)w[1]; gy = (int16_t)w[3]; my = (int16_t)w[6]; ww = w[7] + 1; hh = w[8] + 1;
	for (y = 0; y < hh; y++)
		for (x = 0; x < ww; x++) {
			const int sx = gx + x, sy = gy + y, my_ = my + y;
			const uint16_t e = map[(my_ >> 3) * 64 + (x >> 3)];
			const unsigned c = e & 0x7ff;
			const int cx = (e & 0x2000) ? 7 - (x & 7) : (x & 7), cy = (e & 0x1000) ? 7 - (my_ & 7) : (my_ & 7);
			const uint16_t row = *(const uint16_t *)(vb_vram_sim + chrbase[c >> 9] + (c & 511) * 16 + cy * 2);
			const int p = (row >> (cx * 2)) & 3;
			if (p && sx >= 0 && sx < 384 && sy >= 0 && sy < 224)
				img[sy * 384 + sx] = p;
		}
}

static void dump(int n)
{
	char fn[64];
	FILE *f;
	int x, y;
	const uint8_t *fb = vb_vram_sim + (front ? VB_FB_L1 : VB_FB_L0);
	const uint8_t *fr = vb_vram_sim + (front ? VB_FB_R1 : VB_FB_R0);
	static const uint8_t lv[4] = { 0, 85, 170, 255 };
	static uint8_t img[384 * 224];
	int eye;
	for (eye = 0; eye < (getenv("DUMPR") ? 2 : 1); eye++) {
		const uint8_t *b = eye ? fr : fb;
		for (y = 0; y < 224; y++)
			for (x = 0; x < 384; x++)
				img[y * 384 + x] = (b[x * 64 + (y >> 2)] >> ((y & 3) * 2)) & 3;
		sbar_world(img, eye);
		snprintf(fn, sizeof(fn), eye ? "out/r%04d.pgm" : "out/f%04d.pgm", n);
		f = fopen(fn, "wb");
		fprintf(f, "P5\n384 224\n255\n");
		for (y = 0; y < 224 * 384; y++)
			fputc(lv[img[y]], f);
		fclose(f);
	}
}

static void dump_melt(void)
{
	static int n;
	char fn[64];
	FILE *f;
	int x, y;
	const uint8_t *fb = vb_vram_sim + (front ? VB_FB_L1 : VB_FB_L0);
	static const uint8_t lv[4] = { 0, 85, 170, 255 };
	snprintf(fn, sizeof(fn), "out/m%04d.pgm", n++);
	f = fopen(fn, "wb");
	fprintf(f, "P5\n384 224\n255\n");
	for (y = 0; y < 224; y++)
		for (x = 0; x < 384; x++)
			fputc(lv[(fb[x * 64 + (y >> 2)] >> ((y & 3) * 2)) & 3], f);
	fclose(f);
}

static void check_melt(void)
{
	int eye, x, bad = 0;
	for (eye = 0; eye < 2; eye++) {
		const uint8_t *a = vb_vram_sim + (front ? (eye ? VB_FB_R1 : VB_FB_L1) : (eye ? VB_FB_R0 : VB_FB_L0));
		const uint8_t *b = vb_vram_sim + (front ? (eye ? VB_FB_R0 : VB_FB_L0) : (eye ? VB_FB_R1 : VB_FB_L1));
		for (x = 0; x < 384; x++)
			bad += memcmp(a + x * 64, b + x * 64, 56) != 0;
	}
	printf("melt: %d steps, columns that differ from the new frame: %d (flip %d)\n", melt_steps - 1, bad, frame);
	melt_steps = 0;
}

void vb_hal_flip_request(void)
{
	if (melt_steps)
		check_melt();
	front ^= 1;
	vb_vblank_count += 4;
	if (frame % dumpevery == 0)
		dump(frame);
	frame++;
	/* the VIP clears the new back buffer pair */
	memset(vb_vram_sim + (front ? VB_FB_L0 : VB_FB_L1), 0, VB_FB_SIZE);
	memset(vb_vram_sim + (front ? VB_FB_R0 : VB_FB_R1), 0, VB_FB_SIZE);
	if (frame == 2) {
		extern memzone_t *mainzone;
		printf("zone free %d largest %d\n", Z_FreeMemory(mainzone), Z_LargestFreeBlock(mainzone));
	}
	if (frame >= maxframes) {
		printf("done %d frames\n", frame);
		exit(0);
	}
}

int I_GetTime(void);

int main(int argc, char **argv)
{
	FILE *f;
	long n;
	if (argc < 2) { fprintf(stderr, "usage: %s vbdoom.wad [frames] [dumpevery] [script]\n", argv[0]); return 1; }
	f = fopen(argv[1], "rb");
	fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
	vb_wadbase = malloc(n);
	fread(vb_wadbase, 1, n, f); fclose(f);
	if (argc > 2) maxframes = atoi(argv[2]);
	if (argc > 3) dumpevery = atoi(argv[3]);
	if (argc > 4) script = argv[4];
	if (getenv("MAP")) { extern VINT startmap; startmap = atoi(getenv("MAP")); }
	if (getenv("NOCLAMP")) { extern VINT vb_depthclamp; vb_depthclamp = 0; }
	D_DoomMain();
	return 0;
}

static uint8_t sram[8192];
void I_ReadSRAM(uint8_t *buffer, int offset, int len) { memcpy(buffer, sram + offset, len); }
void I_WriteSRAM(const uint8_t *buffer, int offset, int len) { memcpy(sram + offset, buffer, len); }
