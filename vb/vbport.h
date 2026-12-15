/* Virtual Boy port: shared definitions between the VB and the host test build */
#ifndef VBPORT_H
#define VBPORT_H

#include <stdint.h>
#include "vbhw.h"

/* the timer period while sounds play, in us (20us ticks): one sample of a
   sound effect each, 4167 Hz (tools/vbwad.py's SFX_US) */
#define VB_SFX_US     240

#ifdef VBHOST
extern uint8_t vb_vram_sim[0x40000];
#define VB_VRAM_PTR   (vb_vram_sim)
#else
#define VB_VRAM_PTR   ((uint8_t *)0)
#endif

/* zone: BGMap segments 1..13 of VIP memory (segment 0 is kept for HUD
   use), up to the renderer's VRAM scratch at the end */
#define VB_ZONE_BASE  (VB_VRAM_PTR + 0x22000)
#define VB_ZONE_SIZE  (0x3D800 - 0x22000 - VB_SCRATCH_SIZE)

/* renderer scratch in VIP memory, below the world attributes: the visplane
   open arrays and the segs' clip bounds (R_Setup). WRAM holds the 3D view
   itself and its disparity map: loads from VIP memory take twice as long. */
#define VB_SCRATCH_SIZE 0x4C00
#define VB_SCRATCH    (VB_VRAM_PTR + 0x3D800 - VB_SCRATCH_SIZE)

/* globals that must be SPTR-addressable: start of BGMap segment 0 */
#define VB_SPTR_GLOBALS (VB_VRAM_PTR + 0x20000)

/* renderer work buffer in WRAM */
#define VB_WORKBUF_SIZE (17*1024 + 128)

/* level-setup scratch: the left back framebuffer and the CHR block after it */
extern uint8_t *vb_back_l, *vb_back_r;
#define VB_TEMP_BASE  (vb_back_l)
#define VB_TEMP_SIZE  0x8000

/* screen layout */
#define VB_SCREEN_W   384

#define VB_SCREEN_H   224
#define VB_UI_XOFS    32      /* 320-wide 32X screen coordinates -> centered on 384 */

/* the 3D view's image in WRAM (vbdraw.c); idle on the title screen, which
   keeps its fire there (engine/m_fire.c) */
extern uint32_t vb_img_[];
#define VB_IMG_SIZE   (VB_SCREEN_W * 48)

extern uint8_t *vb_wadbase;
extern volatile unsigned mars_vblank_count;

/* HAL (vbhal.c on the VB, host/hostmain.c on the PC) */
void vb_hal_init(void);
unsigned vb_hal_read_pad(void);
void vb_hal_pad_start(void);
int vb_hal_frt(void);
void vb_hal_error(const char *msg);
void vb_hal_flip_request(void);
int vb_hal_flip_busy(void);
int vb_hal_front(void);
unsigned vb_hal_frames(void);      /* display frames (50 a second) so far */
void vb_hal_set_brightness(int a, int b, int c);

/* vbdraw.c */
void vb_init_shades(const uint8_t *palette);
void vb_flip(void);
void vb_wait_back(void);

#endif
