/* vbnet.c - two players over the Virtual Boy communication (link) port
 *
 * The protocol is the 32X version's: a handshake that hands the host's map,
 * skill and game mode to the joining player, then every tic a 6-byte packet
 * each way (buttons, a consistency byte, the host's tic length).
 *
 * The port moves one byte each way per transfer, clocked by one side: the
 * host (player 0) uses the internal clock, the joining side (player 1) the
 * external one. Player 1 loads its byte and arms the port before player 0
 * may clock it; it says so on the COMCNT line, which both read as the AND
 * of their outputs (player 0 keeps its own output high). The level that
 * means "armed" alternates with each byte, so the host never mistakes the
 * last byte's signal for the next one's.
 */
#include "doomdef.h"
#include "vbport.h"

#ifdef VBHOST
void I_NetSetup(void) { }
unsigned I_NetTransfer(unsigned buttons) { return 0; }
void I_NetStop(void) { }
void I_NetReady(void) { }
#else

#define CCR_INH    0x80   /* no COM interrupt */
#define CCR_EXT    0x10   /* external clock */
#define CCR_START  0x04
#define CCR_STAT   0x02   /* transfer under way */
#define CCSR_BASE  0x88   /* no COMCNT interrupt, CC-Sig 1 */
#define CCSR_WR    0x02   /* our COMCNT output */
#define CCSR_RD    0x01   /* the line: AND of both outputs */

#define HELLO0     0xA5   /* host */
#define HELLO1     0x5A   /* joining player */
#define GO         0x1D

extern volatile unsigned vb_ms;
void G_PlayerReborn(int player);

static unsigned link_k;   /* bytes exchanged since the reset */
static int link_armed;    /* player 1: armed, waiting for the host's clock */

static void link_reset(void)
{
	HW_CCR = CCR_INH;                /* internal clock, idle */
	HW_CCSR = CCSR_BASE | CCSR_WR;   /* line released */
	link_k = 0;
	link_armed = 0;
}

/* one byte each way; -1 if the other side did not take part within ms */
static int link_xchg(int out, unsigned ms)
{
	const unsigned t0 = vb_ms;
	const int armed_level = link_k & 1;

	if (consoleplayer) {
		if (!link_armed) {
			HW_CDTR = out;
			HW_CCR = CCR_INH | CCR_EXT | CCR_START;
			HW_CCSR = CCSR_BASE | (armed_level ? CCSR_WR : 0);
			link_armed = 1;
		}
		while (HW_CCR & CCR_STAT)
			if (vb_ms - t0 >= ms)
				return -1;     /* stays armed: the next call goes on waiting */
		link_armed = 0;
	} else {
		while ((HW_CCSR & CCSR_RD) != armed_level)
			if (vb_ms - t0 >= ms)
				return -1;
		HW_CDTR = out;
		HW_CCR = CCR_INH | CCR_START;
		while (HW_CCR & CCR_STAT)
			if (vb_ms - t0 >= ms + 2)
				return -1;
	}
	link_k++;
	return HW_CDRR;
}

static void net_message(const char *a, const char *b)
{
	int i;
	/* on both buffers, so it stays up while we wait */
	for (i = 0; i < 2; i++) {
		I_Print8(8, 12, "                        ");
		I_Print8(8, 12, a);
		I_Print8(8, 14, "                        ");
		I_Print8(8, 14, b);
		UpdateBuffer();
	}
}

static int start_pressed(void)
{
	return (I_ReadControls() & BT_START) != 0;
}

/* returns 0 when connected, -1 when the player gave up (START) */
static int net_connect(void)
{
	uint8_t id[3];
	int i, r;

	link_reset();
	/* the START that chose this may still be held */
	while (start_pressed())
		;

	for (;;) {
		/* both sides send hello until they see the other's */
		do {
			if (start_pressed())
				return -1;
			r = link_xchg(consoleplayer ? HELLO1 : HELLO0, 50);
		} while (r != (consoleplayer ? HELLO0 : HELLO1));

		/* the host's settings */
		id[0] = 0xFF;
		id[1] = startmap;
		id[2] = startskill + 8 * starttype;
		for (i = 0; i < 3; i++) {
			r = link_xchg(consoleplayer ? HELLO1 : id[i], 1000);
			if (r < 0)
				break;
			if (consoleplayer)
				id[i] = r;
			else if (r != HELLO1)
				break;
		}
		if (i == 3 && id[0] == 0xFF)
			break;
		/* lost in the middle: start over */
		link_reset();
	}

	if (consoleplayer) {
		startmap = id[1];
		starttype = id[2] / 8;
		startskill = id[2] & 7;
	}
	return 0;
}

void I_NetSetup(void)
{
	net_message(consoleplayer ? "JOINING GAME..." : "WAITING FOR PLAYER 2...",
		"START: CANCEL");
	if (net_connect() < 0) {
		starttype = gt_single;
		I_NetStop();
	}
}

void I_NetReady(void)
{
	int i;
	for (i = 0; i < 30; i++)
		if (link_xchg(GO, 2000) == GO)
			break;
}

void I_NetStop(void)
{
	link_reset();
	consoleplayer = 0;
}

#define PACKET_SIZE 6

unsigned I_NetTransfer(unsigned buttons)
{
	int i, r;
	unsigned in[PACKET_SIZE], out[PACKET_SIZE], consistency;

	consistency = players[0].mo->x ^ players[0].mo->y ^ players[0].mo->z ^
		players[1].mo->x ^ players[1].mo->y ^ players[1].mo->z;
	consistency = (consistency >> 8) ^ consistency ^ (consistency >> 16);

	out[0] = (buttons >> 24) & 0xff;
	out[1] = (buttons >> 16) & 0xff;
	out[2] = (buttons >> 8) & 0xff;
	out[3] = buttons & 0xff;
	out[4] = consistency & 0xff;
	out[5] = vblsinframe;

	for (i = 0; i < PACKET_SIZE; i++) {
		r = link_xchg(out[i], 3000);
		if (r < 0)
			goto reconnect;
		in[i] = r;
	}
	if (consoleplayer)
		vblsinframe = in[5];       /* the host's tic length, for both */

	if (in[4] != out[4]) {
		/* the games went apart */
		net_message("OUT OF SYNC", "RECONNECTING...");
		goto reconnect;
	}
	return (in[0] << 24) | (in[1] << 16) | (in[2] << 8) | in[3];

reconnect:
	I_NetSetup();
	G_PlayerReborn(0);
	G_PlayerReborn(1);
	gameaction = starttype == gt_single ? ga_startnew : ga_warped;
	for (i = 0; i < MAXPLAYERS; i++) {
		players[i].ticbuttons = players[i].oldticbuttons = 0;
		players[i].ticmousex = players[i].ticmousey = 0;
	}
	return 0;
}
#endif
