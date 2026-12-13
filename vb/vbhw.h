/* Virtual Boy hardware definitions */
#ifndef VBHW_H
#define VBHW_H

#include <stdint.h>

/* ---- memory map ---- */
#define VB_VRAM        ((volatile uint8_t *)0x00000000)
#define VB_FB_L0       0x00000
#define VB_FB_L1       0x08000
#define VB_FB_R0       0x10000
#define VB_FB_R1       0x18000
#define VB_FB_SIZE     0x6000      /* 384 columns * 64 bytes */
#define VB_CHR0        0x06000
#define VB_CHR1        0x0E000
#define VB_CHR2        0x16000
#define VB_CHR3        0x1E000
#define VB_BGMAP       0x20000     /* free RAM when worlds aren't used */
#define VB_BGMAP_END   0x3D800
#define VB_WORLD       0x3D800
#define VB_CLM_L       0x3DC00
#define VB_CLM_R       0x3DE00
#define VB_OAM         0x3E000

#define VB_WRAM        0x05000000
#define VB_SRAM        0x06000000
#define VB_ROM         0x07000000

/* ---- VIP registers (16-bit) ---- */
#define VIP_REG(o)     (*(volatile uint16_t *)(0x0005F800 + (o)))
#define VIP_INTPND     VIP_REG(0x00)
#define VIP_INTENB     VIP_REG(0x02)
#define VIP_INTCLR     VIP_REG(0x04)
#define VIP_DPSTTS     VIP_REG(0x20)
#define VIP_DPCTRL     VIP_REG(0x22)
#define VIP_BRTA       VIP_REG(0x24)
#define VIP_BRTB       VIP_REG(0x26)
#define VIP_BRTC       VIP_REG(0x28)
#define VIP_REST       VIP_REG(0x2A)
#define VIP_FRMCYC     VIP_REG(0x2E)
#define VIP_CTA        VIP_REG(0x30)
#define VIP_XPSTTS     VIP_REG(0x40)
#define VIP_XPCTRL     VIP_REG(0x42)
#define VIP_VER        VIP_REG(0x44)
#define VIP_GPLT(n)    VIP_REG(0x60 + 2*(n))
#define VIP_JPLT(n)    VIP_REG(0x68 + 2*(n))
#define VIP_BKCOL      VIP_REG(0x70)

/* interrupt bits */
#define VIP_SCANERR    0x0001
#define VIP_LFBEND     0x0002
#define VIP_RFBEND     0x0004
#define VIP_GAMESTART  0x0008
#define VIP_FRAMESTART 0x0010
#define VIP_SBHIT      0x2000
#define VIP_XPEND      0x4000
#define VIP_TIMEERR    0x8000

/* DPCTRL / DPSTTS */
#define DP_DPRST       0x0001
#define DP_DISP        0x0002
#define DP_L0BSY       0x0004
#define DP_R0BSY       0x0008
#define DP_L1BSY       0x0010
#define DP_R1BSY       0x0020
#define DP_SCANRDY     0x0040
#define DP_FCLK        0x0080
#define DP_RE          0x0100
#define DP_SYNCE       0x0200
#define DP_LOCK        0x0400

/* XPCTRL / XPSTTS */
#define XP_XPRST       0x0001
#define XP_XPEN        0x0002
#define XP_F0BSY       0x0004
#define XP_F1BSY       0x0008
#define XP_OVERTIME    0x0010
#define XP_SBOUT       0x8000

/* ---- hardware control registers (8-bit, 4 byte stride) ---- */
#define HW_REG(o)      (*(volatile uint8_t *)(0x02000000 + (o)))
#define HW_CCR         HW_REG(0x00)
#define HW_CCSR        HW_REG(0x04)
#define HW_CDTR        HW_REG(0x08)
#define HW_CDRR        HW_REG(0x0C)
#define HW_SDLR        HW_REG(0x10)
#define HW_SDHR        HW_REG(0x14)
#define HW_TLR         HW_REG(0x18)
#define HW_THR         HW_REG(0x1C)
#define HW_TCR         HW_REG(0x20)
#define HW_WCR         HW_REG(0x24)
#define HW_SCR         HW_REG(0x28)

#define T_ENB          0x01
#define T_ZSTAT        0x02
#define T_CLRZST       0x04
#define T_INTENB       0x08
#define T_CLKSEL       0x10

#define S_ABORT        0x01
#define S_STAT         0x02
#define S_HW           0x04
#define S_SW           0x20
#define S_INTDIS       0x80

/* keypad bits (SDHR<<8 | SDLR) */
#define K_PWR   0x0001
#define K_SGN   0x0002
#define K_A     0x0004
#define K_B     0x0008
#define K_RT    0x0010
#define K_LT    0x0020
#define K_RU    0x0040
#define K_RR    0x0080
#define K_LR    0x0100
#define K_LL    0x0200
#define K_LD    0x0400
#define K_LU    0x0800
#define K_STA   0x1000
#define K_SEL   0x2000
#define K_RL    0x4000
#define K_RD    0x8000

/* ---- VSU (sound) ---- */
#ifdef VBHOST
extern uint8_t vb_vsu_sim[0x600];
#define VSU_REG(o)     (vb_vsu_sim[(o)])
#else
#define VSU_REG(o)     (*(volatile uint8_t *)(0x01000000 + (o)))
#endif
#define VSU_SSTOP      VSU_REG(0x580)

#endif
