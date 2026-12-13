/*
  Virtual Boy replacement for marshw.h.

  d32xr is written for two SH-2 CPUs talking through the 32X COMM
  registers and using the SH-2 hardware divider. The Virtual Boy has one
  V810, so:
   - COMM registers are plain variables, "secondary CPU" jobs are run
     synchronously by the primary (see mars.h)
   - the SH-2 divide unit is emulated by vb_divu_*() accessors so the
     engine code that writes DVSR/DVDNTH/DVDNTL and reads the quotient
     later keeps working unchanged
*/
#ifndef _MARSHW_H
#define _MARSHW_H

#include <stdint.h>
#include <stddef.h>

#define MARS_ATTR_DATA_CACHE_ALIGN
#define MARS_MAX_CONTROLLERS 1

extern volatile uint32_t vb_comm4;
extern volatile uint32_t vb_comm6;
#define MARS_SYS_COMM4 (*(volatile uint16_t *)&vb_comm4)
#define MARS_SYS_COMM6 (*(volatile uint16_t *)&vb_comm6)

/* ---- SH-2 DIVU emulation ---- */
typedef struct {
	int32_t dvsr;
	int32_t hi;
	int32_t lo;
	int32_t dvdnt;
	uint8_t state;
} vb_divu_t;
extern vb_divu_t vb_divu;
int32_t vb_div64(int32_t hi, uint32_t lo, int32_t d);
extern const uint8_t vb_bitlen8[256];
enum { VB_DIVU_IDLE, VB_DIVU_WANT32, VB_DIVU_WANT64, VB_DIVU_HAVE64, VB_DIVU_HAVE32 };

/* The unit's 64/32 divide, (hi:lo) / dvsr with its saturation. The
   renderer's dividends are below 2^40, which the V810's 32-bit divide
   handles in one or two steps; anything else takes the long divide (some
   400 cycles). Code that doesn't need the registers calls this directly. */
static inline int32_t vb_divu64(int32_t hi, uint32_t lo, int32_t dvsr)
{
	const uint32_t h = hi, d = dvsr;
	if (dvsr > 0) {
		if (h == 0) {
			const uint32_t q = lo / d;
			return q > 0x7fffffffu ? 0x7fffffff : q;
		}
		if (h < 256 && h < (d >> 17)) {
			/* 40/32 bit divide in one hardware divide: drop the low s bits
			   of dividend and divisor (divisor keeps >= 16 significant bits,
			   so the quotient is good to ~1/65536). Deterministic, so shared
			   vertices still project to the same column. */
			const int sh = vb_bitlen8[h];
			const uint32_t q = ((h << (32 - sh)) | (lo >> sh)) / (d >> sh);
			return q > 0x7fffffffu ? 0x7fffffff : q;
		}
		if (h < 128) {
			/* a small divisor (below 2^24 here): exact, by long division
			   with the dividend's top 32 bits first and its last 7 after */
			const uint32_t n = (h << 25) | (lo >> 7);
			const uint32_t q = n / d, r = n - q * d;
			if (q >= (1u << 24))
				return 0x7fffffff;
			return (q << 7) | (((r << 7) | (lo & 127)) / d);
		}
	}
	return vb_div64(hi, lo, dvsr);
}

/* inline so that the compiler can fold the state machine away at each
   call site; the common (hi == 0) case is a single 32-bit divide */
static inline int32_t *vb_divu_sr(void) { vb_divu.state = VB_DIVU_WANT32; return &vb_divu.dvsr; }
static inline int32_t *vb_divu_hi(void) { vb_divu.state = VB_DIVU_WANT64; return &vb_divu.hi; }
static inline int32_t *vb_divu_lo(void)
{
	if (vb_divu.state == VB_DIVU_WANT64) {
		vb_divu.state = VB_DIVU_HAVE64;
	} else if (vb_divu.state == VB_DIVU_HAVE64) {
		vb_divu.lo = vb_divu64(vb_divu.hi, vb_divu.lo, vb_divu.dvsr);
		vb_divu.state = VB_DIVU_IDLE;
	}
	return &vb_divu.lo;
}
static inline int32_t *vb_divu_32(void)
{
	if (vb_divu.state == VB_DIVU_WANT32) {
		vb_divu.state = VB_DIVU_HAVE32;
	} else if (vb_divu.state == VB_DIVU_HAVE32) {
		vb_divu.dvdnt = vb_divu.dvsr ? vb_divu.dvdnt / vb_divu.dvsr : (vb_divu.dvdnt < 0 ? (int32_t)0x80000000 : 0x7fffffff);
		vb_divu.state = VB_DIVU_IDLE;
	}
	return &vb_divu.dvdnt;
}
#define SH2_DIVU_DVSR   (*vb_divu_sr())
#define SH2_DIVU_DVDNTH (*vb_divu_hi())
#define SH2_DIVU_DVDNTL (*vb_divu_lo())
#define SH2_DIVU_DVDNT  (*vb_divu_32())

void vb_run_secondary(void);
#define SH2_Delay64()  vb_run_secondary()
#define SH2_Delay512() vb_run_secondary()

#define Mars_ClearCacheLine(addr) do { } while (0)
#define Mars_ClearCache() do { } while (0)
#define Mars_ClearCacheLines(paddr,nl) do { } while (0)

extern volatile unsigned mars_vblank_count;
extern uint16_t mars_framebuffer_height;
extern uint16_t mars_refresh_hz;
extern uint16_t mars_cd_ok;
#define Mars_GetTicCount() mars_vblank_count
#define Mars_IsPAL() 0
#define Mars_RefreshHZ() 50

void Mars_ReadSRAM(uint8_t * buffer, int offset, int len);
void Mars_WriteSRAM(const uint8_t * buffer, int offset, int len);

#endif
