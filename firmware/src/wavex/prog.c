/* WaveX Mini / wavexradio.com: programming over the cable in normal mode, the stock protocol (what CHIRP's UV-5R Mini
 * driver and the WaveX installer's backup and restore speak). Our own code; the protocol is the stock firmware's, as
 * Open UV-5R Mini (src/app/program.c) and CHIRP document it, and the cable set-up (UART1's fixed pins off, the external
 * flash checked after it, as their PROGRAM_Init does) follows their radio findings.
 *
 *   115200 8N1. "PROGRAMCOLORPROU" -> 06. "F" -> 16 bytes (band limits from 0xF230). "M" -> 15 bytes ("5RMINI  +L" and
 *   0xF251-0xF255). "SEND!" + 20 -> 06. "R" a_hi a_lo n -> "R" a_hi a_lo n + n bytes. "W" a_hi a_lo n + n bytes -> 06 or
 *   15. "E", or 3 s of quiet, ends it. Data below 0xF000 is scrambled with "CO 7" (not 00, FF, the key byte or its
 *   inverse; a space in the key means no change); the calibration block is sent plain, as stock does.
 *
 * Addresses are the external flash's. Read: channels 0x0000-0x7FFF and the DTMF block 0xA000-0xAFFF as stored; 0x8000
 * the VFOs and 0x9000 the settings as they are now (from the stock logs); 0xF000-0xF27F the radio's calibration, read
 * only; everything else 0xFF. Write: only channels, the DTMF block, the VFO pair and the settings (the stock logs). The
 * calibration is never written: writes at 0xE000 and up are refused, and the external flash driver fences it too.
 *
 * 0.2.0: the same session over Bluetooth's serial link (phone.c PHONE_Hello: the hello came from a paired phone or PC;
 * then the bytes go through s_io, and 15 s of quiet or the link gone ends it), and the WaveX commands ('X': proglink.c,
 * docs/CPS-LINK.md), which stock and CHIRP never send. A session that only looks (the screen, the status) leaves the
 * screen as it was: "PC link" shows with the first command that reads or writes. */
#include "wavex/wx.h"
#include "wavex/ext.h"
#include "wavex/fup.h"
#include "wavex/proglink.h"
#include "driver/extflash.h"
#include "driver/st7735s.h"
#include "driver/system.h"
#include "driver/uart.h"
#include "store/settings.h"

#define BAUD       115200u
#define IDLE_MS    3000u
#define IDLE_BT_MS 15000u
#define SECTOR     0x1000u
#define CAL_LO     0xF000u
#define CAL_HI     0xF280u
#define WRITE_TOP  0xE000u

static const uint8_t HELLO[16] = { 'P', 'R', 'O', 'G', 'R', 'A', 'M', 'C', 'O', 'L', 'O', 'R', 'P', 'R', 'O', 'U' };
static const uint8_t KEY[4] = { 'C', 'O', ' ', '7' };

static bool     s_ready;
static uint32_t s_last_ms = 0x80000000u;
static uint32_t s_traffic_ms = 0x80000000u;   /* (0.1.1) the programming hello's first 4 bytes, or a session */
static uint8_t  s_win[16];
static uint8_t  s_in[PL_IN];
static uint32_t s_in_n;
static uint8_t  s_sec[SECTOR];
static int32_t  s_sec_addr = -1;
static bool     s_dirty, s_failed, s_written, s_bt, s_shown;

uint32_t PROG_LastByteMs(void) { return s_last_ms; }
uint32_t PROG_LastTrafficMs(void) { return s_traffic_ms; }

/* (0.1.1, a test radio) PTT-B shares the K1 jack's lines: pressing it puts a stray byte on the cable's RX, so any
 * byte can't mean "a PC is programming". Every programming tool (CHIRP's UV-5R Mini driver, the WaveX installer and
 * channel manager) starts with the hello, so the cable is busy from its first 4 bytes ("PROG") and through a session;
 * a byte from a PTT-B press only makes PTT wait for a steadier press (app.c). The window is shifted here. */
static void hello_track(uint8_t c)
{
	int k;

	for (int j = 0; j < 15; j++)
		s_win[j] = s_win[j + 1];
	s_win[15] = c;
	for (k = 16; k >= 4; k--) {               /* the longest tail of the window that starts the hello */
		int j = 0;
		while (j < k && s_win[16 - k + j] == HELLO[j])
			j++;
		if (j == k)
			break;
	}
	if (k >= 4)
		s_traffic_ms = SYSTEM_Ms();
}

static bool xf_ok(void) { return EXTFLASH_IdOk(EXTFLASH_ReadId()); }

/* If the UART's pin routing broke the external flash (it shares PB0/PB1 with it and the screen), leave the routing's
 * bits as they were one at a time until the flash reads right again (Open UV-5R Mini's pin-clash check). */
static void clash_fix(void)
{
	for (int r = 0; r < UART_ROUTE_REGS; r++)
		for (int b = 0; b < 32; b++) {
			uint32_t m = 1u << b;
			if (!(UART_RouteBits(r) & m))
				continue;
			UART_RouteSkip(r, m);
			if (xf_ok())
				return;
			UART_RouteSkip(r, 0);
		}
	for (int r = 0; r < UART_ROUTE_REGS; r++)
		UART_RouteSkip(r, 0xFFFFFFFFu);
	s_ready = xf_ok();                 /* nothing helped: no programming, the screen and memory keep working */
}

void PROG_Init(void)
{
	s_ready = true;
	UART_Init(BAUD);
	UART_FixedPinsOff();
	ST7735S_Init();
	if (!xf_ok())
		clash_fix();
}

static void scramble(uint8_t *p, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		uint8_t k = KEY[i & 3u];
		if (k != ' ' && p[i] != 0 && p[i] != 0xFF && p[i] != k && p[i] != (uint8_t)~k)
			p[i] ^= k;
	}
}

/* the session's bytes: the cable, or Bluetooth (s_bt) */
static void send(const uint8_t *p, uint32_t n)
{
	if (s_bt)
		PHONE_ProgSend(p, n);
	else
		UART_Send(p, n);
}

static int receive(uint8_t *b, int max, uint32_t ms) { return s_bt ? PHONE_ProgReceive(b, max, ms) : UART_Receive(b, max, ms); }

static void show(const char *line)
{
	if (!s_shown)
		UI_Busy(s_bt ? "Phone link" : "PC link", line);
	s_shown = true;
}

static void ack(bool ok) { uint8_t b = ok ? 0x06 : 0x15; send(&b, 1); }

/* ------------------------------------------------------------------------------------------- the sector buffer */
static int flush(void)
{
	int r = 0;
	if (s_sec_addr >= 0 && s_dirty && BATT_Empty()) {
		s_dirty = false;                     /* the W that made it dirty was acked; nothing written now */
		s_failed = true;
		return -1;
	}
	if (s_sec_addr >= 0 && s_dirty) {
		r = EXTFLASH_Erase4K((uint32_t)s_sec_addr);
		if (!r)
			r = EXTFLASH_Program((uint32_t)s_sec_addr, s_sec, SECTOR);
		s_written = true;
	}
	s_dirty = false;
	if (r)
		s_failed = true;
	return r;
}

static int load_sector(uint32_t a)
{
	a &= ~(SECTOR - 1u);
	if (s_sec_addr == (int32_t)a)
		return 0;
	if (flush())
		return -1;
	EXTFLASH_Read(a, s_sec, SECTOR);
	s_sec_addr = (int32_t)a;
	return 0;
}

static bool in_place(uint32_t a, uint32_t n)
{
	return a + n <= 0x8000u || (a >= 0xA000u && a + n <= 0xB000u);
}

static void read_block(uint32_t a, uint8_t *d, uint32_t n)
{
	if (in_place(a, n)) {
		uint32_t s = a & ~(SECTOR - 1u);
		if (s_sec_addr == (int32_t)s && ((a + n - 1u) & ~(SECTOR - 1u)) == s)
			for (uint32_t i = 0; i < n; i++)
				d[i] = s_sec[(a & (SECTOR - 1u)) + i];
		else
			EXTFLASH_Read(a, d, n);
		return;
	}
	for (uint32_t i = 0; i < n; i++)
		d[i] = 0xFF;
	if (a >= CAL_LO && a + n <= CAL_HI) {
		EXTFLASH_Read(a, d, n);              /* the calibration, read only */
	} else if (a == 0x8000u && n <= 64u) {
		uint8_t rec[64];
		for (int i = 0; i < 64; i++)
			rec[i] = gStock.vfo_raw[i];
		if (gStock.have_vfo) {
			SETTINGS_EncodeVfo(rec, &gStock.vfo[0]);
			SETTINGS_EncodeVfo(rec + 32, &gStock.vfo[1]);
		}
		for (uint32_t i = 0; i < n; i++)
			d[i] = rec[i];
	} else if (a == 0x9000u && n <= sizeof gStock.raw) {
		for (uint32_t i = 0; i < n; i++)
			d[i] = gStock.raw[i];
	}
}

static bool write_block(uint32_t a, const uint8_t *d, uint32_t n)
{
	if (a >= WRITE_TOP || a + n > WRITE_TOP)
		return false;                        /* the calibration and everything near it: never */
	if (in_place(a, n)) {
		for (uint32_t i = 0; i < n; i++) {
			if (load_sector(a + i))
				return false;
			uint8_t *p = &s_sec[(a + i) & (SECTOR - 1u)];
			if (*p != d[i]) {
				*p = d[i];
				s_dirty = true;
			}
		}
		return true;
	}
	if (a == 0x8000u && n == 64u) {
		s_written = true;
		return SETTINGS_SaveVfoRaw(d) == 0;
	}
	if (a == 0x9000u && n == sizeof gStock.raw) {
		for (uint32_t i = 0; i < n; i++)
			gStock.raw[i] = d[i];
		gStock.have_settings = true;
		s_written = true;
		return SETTINGS_SaveSettings() == 0;
	}
	return false;
}

/* "F": as stock, the bytes at 0xF231 on, leaving out the 5th, 10th and 15th of them, 16 in all: 0xF230's 1-4, 6-9,
 * 11-14 and 16-19. A stock V0.05 radio answers exactly so, its 4th "pair" one byte early (01 03 50 03: a flag byte
 * and half of 350-355; Open UV-5R Mini's loop sends the same). Kept: the installer's restore checks this reply
 * against the one in the backup, so a backup made on stock restores onto WaveX only while it is the same. radio.c
 * reads the calibration's own 4th pair at 17-20. (0.1.1: checked for the review's N4; tests/prog_cross.mjs) */
static void reply_bands(void)
{
	uint8_t in[21], out[16];
	unsigned r = 1, o = 0;

	EXTFLASH_Read(0xF230u, in, sizeof in);
	while (o < sizeof out && r < sizeof in) {
		if (r == 5 || r == 10 || r == 15) {
			r++;
			continue;
		}
		out[o++] = in[r++];
	}
	while (o < sizeof out)
		out[o++] = 0xFF;
	send(out, sizeof out);
}

static uint32_t needed(void)
{
	switch (s_in[0]) {
	case 'F': case 'M': case 'E': return 1;
	case 'S': return 25;                     /* "SEND!" and 20 more */
	case 'R': return 4;
	case 'W': return s_in_n >= 4 ? 4u + s_in[3] : 4u;
	case 'P': return 16;                     /* the hello again, inside a session */
	case 'X': return PL_Need(s_in, s_in_n);
	default:  return 0;
	}
}

static bool command(void)
{
	uint8_t out[4 + 0x80];
	uint32_t a = (uint32_t)s_in[1] << 8 | s_in[2], n = s_in[3];

	if (s_in[0] == 'X') {
		if (s_in[2] == 12 && s_in[1] >= 2) {      /* a new WaveX comes: its own screen, a step of the bar every 4 KB */
			uint32_t at = s_in[3] | (uint32_t)s_in[4] << 8 | (uint32_t)s_in[5] << 16;
			s_shown = true;
			if (!(at & 0xFFFu))
				UI_Update((uint8_t)(at < FUP_MAX ? at * 95u / FUP_MAX : 95u));
		} else if (!PL_Peeks(s_in))
			show(s_in[1] == 1 ? "Reading" : "Writing");
		if (PL_Uses(s_in)) {                 /* proglink.c uses the sector buffer: ours into the flash first */
			flush();
			s_sec_addr = -1;
		}
		PL_Command(s_in);
		return true;
	}
	if (s_in[0] != 'E')
		show("Reading");
	switch (s_in[0]) {
	case 'F':
		reply_bands();
		break;
	case 'M': {
		uint8_t m[15] = { '5', 'R', 'M', 'I', 'N', 'I', ' ', ' ', '+', 'L' };
		EXTFLASH_Read(0xF251u, m + 10, 5);
		send(m, sizeof m);
		break;
	}
	case 'S':
		ack(true);
		break;
	case 'P': {
		bool same = true;
		for (int i = 0; i < 16; i++)
			if (s_in[i] != HELLO[i])
				same = false;
		if (same)
			ack(true);
		break;
	}
	case 'R':
		if (n > 0x80u)
			n = 0x80u;
		out[0] = 'R';
		out[1] = s_in[1];
		out[2] = s_in[2];
		out[3] = (uint8_t)n;
		read_block(a, out + 4, n);
		if (a < CAL_LO)
			scramble(out + 4, n);
		send(out, 4 + n);
		break;
	case 'W':
		if (a < CAL_LO)
			scramble(s_in + 4, n);
		PL_Abort();                          /* (a WaveX write begun: its buffer is used now) */
		if (!s_written && !s_dirty) {
			s_shown = false;
			show("Writing");
		}
		ack(!s_failed && !BATT_Empty() && write_block(a, s_in + 4, n));   /* no flash writes on an empty battery */
		break;
	case 'E':
		return false;
	}
	return true;
}

static int session(bool bt)
{
	uint32_t idle = 0;
	bool skip = false;                   /* a WaveX command that can't be one: the rest of its bytes thrown away */

	s_bt = bt;
	s_shown = false;
	FM_Stop();                           /* the FM radio off for the session (its interrupt, its clock) */
	APP_SaveNow();                       /* what the radio shows now is what the PC reads */
	PL_Reset(s_sec, send);
	ack(true);
	s_failed = s_written = s_dirty = false;
	s_sec_addr = -1;
	s_in_n = 0;
	for (;;) {
		uint8_t b[64];
		int got = receive(b, sizeof b, 50);

		SYSTEM_WatchdogClear();
		if (got <= 0) {
			skip = false;
			if (s_in_n && s_in[0] == 'X') {   /* (0.2.7) the rest of it didn't come: what may still come isn't a command */
				s_in_n = 0;
				skip = true;
			}
			if (got < 0 || (idle += 50u) >= (bt ? IDLE_BT_MS : IDLE_MS))
				break;
			continue;
		}
		idle = 0;
		s_last_ms = s_traffic_ms = SYSTEM_Ms();
		for (int i = 0; i < got; i++) {
			uint32_t need;
			if (skip)
				break;
			s_in[s_in_n++] = b[i];
			need = PL_Only() && s_in[0] != 'X' && !(s_in[0] == 'E' && FUP_Ready()) ? 0 : needed();
			if (!need && s_in[0] == 'X') {
				s_in_n = 0;
				skip = true;
				ack(false);
				continue;
			}
			if (!need || (s_in[0] == 'W' && s_in_n >= 4 && s_in[3] > 0x80u)) {
				s_in_n = 0;
				continue;
			}
			if (s_in_n >= need) {
				s_in_n = 0;
				if (!command())
					goto end;
			}
		}
	}
end:
	flush();
	s_last_ms = s_traffic_ms = SYSTEM_Ms();
	s_bt = false;
	if (FUP_Ready()) {                   /* (0.2.7) a new WaveX waits: it goes in at the restart (fup.c) */
		UI_Update(100);
		FUP_Restart();
	}
	return s_written || PL_Wrote() ? 2 : s_shown ? 1 : 3;   /* 3: it only looked, nothing on the screen changed */
}

/* While transmitting: bytes from the cable are read and dropped, only so that their time is known (they can reach
 * PTT-B, and a transmission ends when the cable is busy: app.c). No session starts then. */
void PROG_Drain(void)
{
	uint8_t b[32];

	int got;

	if (!s_ready)
		return;
	got = UART_Receive(b, sizeof b, 0);
	if (got <= 0)
		return;
	s_last_ms = SYSTEM_Ms();
	for (int i = 0; i < got; i++)
		hello_track(b[i]);
}

int PROG_Poll(void)
{
	uint8_t b[32];
	int got;

	if (!s_ready)
		return 0;
	if (PHONE_Hello())                   /* (0.2.0) the hello came over Bluetooth */
		return session(true);
	got = UART_Receive(b, sizeof b, 0);
	if (got <= 0)
		return 0;
	s_last_ms = SYSTEM_Ms();
	for (int i = 0; i < got; i++) {
		bool match = true;
		hello_track(b[i]);
		for (int j = 0; j < 16; j++)
			if (s_win[j] != HELLO[j])
				match = false;
		if (match) {
			for (int j = 0; j < 16; j++)
				s_win[j] = 0;
			return session(false);
		}
	}
	return 0;
}
