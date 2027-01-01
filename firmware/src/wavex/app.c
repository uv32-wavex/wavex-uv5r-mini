/* WaveX Mini / wavexradio.com: the app. Two sides (A, B), each a VFO or a channel; keys, PTT-A and PTT-B, the power
 * switch, the backlight, saving, and the main loop's jobs. Our own code on Open UV-5R Mini's drivers and stores.
 *
 * Settings: the stock settings and VFO logs in the external flash, read and written with Open UV-5R Mini's store
 * (store/settings.c: the stock firmware's own layout, so CHIRP and going back to stock keep them). What stock has no
 * place for (each side's channel, the PTT mode, the squelch kind ...) sits in the settings slot's spare bytes
 * (gStock.ext, covered by the slot's CRC), marked with 'W' 'X' so another firmware's bytes there are not taken as ours. */
#include "wavex/ext.h"
#include "wavex/snd.h"
#include "wavex/wx.h"
#include "wavex/uniq.h"
#include "wavex/zone.h"
#include "wavex/zui.h"
#include "wavex/chrec.h"
#include "wavex/wxj.h"
#include "driver/uart.h"
#include "board.h"
#include "driver/adc.h"
#include "driver/backlight.h"
#include "driver/bk4819.h"
#include "driver/crash.h"
#include "driver/extflash.h"
#include "driver/gpio.h"
#include "driver/io.h"
#include "driver/irq.h"
#include "driver/keyboard.h"
#include "driver/st7735s.h"
#include "driver/system.h"
#include "app/scratch.h"
#include "radio/tones.h"
#include "store/calib.h"
#include "store/channels.h"
#include "store/settings.h"

bool wx_vfo_record(StockVfo_t *v, const WxSide *d, bool had, int s);   /* util.c (0.1.1, the review's S4) */

WxSide  gSide[2];
uint8_t gActive, gListen;
WxOwn   gOwn;
bool    gLocked;
bool    gWxReverse, gWxTalkaround;          /* Tools; off at every power-on */
char    gEntry[10];
uint8_t gEntryN;

static const uint16_t STEPS[] = { 250, 500, 625, 1000, 1250, 2000, 2500, 5000, 10000 };   /* the stock steps, 10 Hz */
#define STEP_N (sizeof STEPS / sizeof STEPS[0])

static bool     s_xf_ok, s_tx, s_ptt_block, s_light_on, s_wait_release, s_dirty;
static uint32_t s_xf_id;
static uint8_t  s_tx_side;
static uint32_t s_tx_ms, s_save_ms, s_light_ms, s_off_ms;
static uint8_t  s_key = KEY_INVALID;
static uint16_t s_key_ms;
static bool     s_key_long, s_key_fired, s_mon_key;
static bool     s_key_clicked;           /* this press has had its beep */
static uint16_t s_ptt_ms[2];
static bool     s_ptt[2];

/* ------------------------------------------------------------------------------------------- sides */
static bool airband(uint32_t f) { return f >= 10800000u && f < 13600000u; }

static uint8_t squelch_level(void)
{
	uint8_t s = gStock.raw[SET_SQUELCH];
	return s > 9 ? 3 : s;
}

/* 0.1.7 (0.1.4-0.1.6 sheets: "tones still not working"): Settings > Channel > CTCSS and DCS set the VFO's tones
 * even with a channel on the side, where they did nothing. Now they change that channel: heard and sent at once, and
 * saved in the channel (one journaled write, wxj.h) when the page has been left alone for 1.5 s, on leaving it, or at
 * power-off, so stepping through the tones doesn't write the memory at every step. */
static struct {
	bool     on;
	uint16_t ch, rx, tx;
	uint32_t ms;
} s_cht;

/* (0.2.8) # on a channel: High or Low until the side leaves it (another channel, the VFO, a scan) or the
 * radio is switched off; the channel itself stays as it is saved. low: the saved one then: saved anew, it counts again */
static struct {
	bool     on;
	uint8_t  power, low;
	uint16_t ch;
} s_chp[2];

/* Work out what side s tunes: its VFO, or its channel (a channel that is empty falls back to the VFO). */
static void side_tune(uint8_t s)
{
	WxSide *d = &gSide[s];
	Channel_t c;

	d->ch_ok = false;
	d->name[0] = 0;
	d->rx_only = false;
	if (d->mode == MODE_CH && s_xf_ok && CHANNEL_Load(d->ch, &c)) {
		d->ch_ok = true;
		d->t.rx = c.rx;
		d->t.tx = c.tx;
		d->t.rx_tone = c.rx_tone;
		d->t.tx_tone = c.tx_tone;
		if (s_cht.on && s_cht.ch == d->ch) {      /* (0.1.7) just set, not saved yet */
			d->t.rx_tone = s_cht.rx;
			d->t.tx_tone = s_cht.tx;
		}
		d->t.power = c.low_power ? 1 : 0;
		if (s_chp[s].on && s_chp[s].ch == d->ch && s_chp[s].low == d->t.power)
			d->t.power = s_chp[s].power;
		else
			s_chp[s].on = false;
		d->t.narrow = c.narrow;
		wx_strcpy(d->name, c.name, sizeof d->name);
		d->rx_only = c.tx == 0;
	} else {
		d->mode = MODE_VFO;
		s_chp[s].on = false;
		d->t.rx = d->freq;
		d->t.tx = d->shift > 0 ? d->freq + d->offset : d->shift < 0 ? d->freq - d->offset : d->freq;
		/* (0.1.1) an offset that would go below 0 Hz (it wrapped to 42,949 MHz) or above the chip's 1300 MHz: receive only */
		if ((d->shift < 0 && d->offset >= d->freq) || (d->shift > 0 && d->freq + d->offset > 130000000u))
			d->t.tx = 0;
		d->t.rx_tone = d->rx_tone;
		d->t.tx_tone = d->tx_tone;
		d->t.power = d->power;
		d->t.narrow = d->narrow;
	}
	d->t.am = airband(d->t.rx);
	if (d->t.am)                                     /* (0.2.4) no tones on the airband: one saved with a channel kept it shut */
		d->t.rx_tone = d->t.tx_tone = 0;
	if (d->mode == MODE_VFO && d->rxo_f) {           /* (0.1.2) a receive-only preset (LISTS): only receive there */
		if (d->rxo_f != d->freq)
			d->rxo_f = 0;                              /* moved off it: as any VFO frequency again */
		else {
			d->t.tx = 0;
			d->rx_only = true;
			if (d->rxo_am)
				d->t.am = true;                        /* CB: heard in AM (no transmit in AM either) */
		}
	}
	d->t.squelch = squelch_level();
	WR_TxMode(&d->t, gWxReverse, gWxTalkaround);   /* what is sent is checked by WR_TxRefusal all the same */
}

void APP_Retune(void)
{
	if (!s_tx)
		WR_Tune(&gSide[gListen].t);
}

void APP_SideChanged(uint8_t s)
{
	side_tune(s);
	if (s == gListen || s == gActive) {
		gListen = gActive;
		DW_Reset();
		APP_Retune();
	}
	APP_SaveSoon();
}

void APP_ChPowerDrop(uint8_t s) { s_chp[s].on = false; }

bool APP_ChPower(uint8_t s)
{
	WxSide *d = &gSide[s];

	if (d->mode != MODE_CH || !d->ch_ok || d->rx_only)
		return false;
	if (s_chp[s].on)
		s_chp[s].on = false;             /* back to the saved one */
	else {
		s_chp[s].low = d->t.power;
		s_chp[s].power = d->t.power ^ 1u;
		s_chp[s].ch = d->ch;
		s_chp[s].on = true;
	}
	side_tune(s);
	if (s == gListen || s == gActive) {
		gListen = gActive;
		DW_Reset();
		APP_Retune();
	}
	return true;
}

/* the channel's new tones into its record: the two tone fields, every other byte as it was */
void APP_ToneFlush(void)
{
	uint8_t raw[CR_SIZE], rec[CR_SIZE];
	ChFields was, now;
	int r;

	if (!s_cht.on || s_tx || !s_xf_ok)
		return;
	s_cht.on = false;
	EXTFLASH_Read((uint32_t)s_cht.ch * CR_SIZE, raw, CR_SIZE);
	if (!CR_Read(raw, &was))
		return;
	now = was;
	now.rx_tone = s_cht.rx;
	now.tx_tone = s_cht.tx;
	if (CR_Same(&was, &now))
		return;
	CR_Write(rec, raw, &was, &now, false);
	r = XJ_PutRecord(s_cht.ch, rec);
	if (r != XJ_OK) {
		UI_Note(XJ_Why(r), C_RED);
		for (uint8_t s = 0; s < 2; s++)     /* not saved: back to what the channel holds, not half of each */
			if (gSide[s].mode == MODE_CH && gSide[s].ch == s_cht.ch)
				APP_SideChanged(s);
	}
}

/* the tones of what the side is on: the channel's, or the VFO's */
void APP_Tones(uint8_t s, uint16_t *rx, uint16_t *tx)
{
	const WxSide *d = &gSide[s];

	if (d->mode == MODE_CH) {
		*rx = d->t.rx_tone;
		*tx = d->t.tx_tone;
	} else {
		*rx = d->rx_tone;
		*tx = d->tx_tone;
	}
}

void APP_SetTones(uint8_t s, uint16_t rx, uint16_t tx)
{
	WxSide *d = &gSide[s];

	if (d->mode == MODE_CH) {
		if (s_cht.on && s_cht.ch != d->ch)
			APP_ToneFlush();
		s_cht.ch = d->ch;
		s_cht.rx = rx;
		s_cht.tx = tx;
		s_cht.ms = SYSTEM_Ms();
		s_cht.on = true;
	} else {
		d->rx_tone = rx;
		d->tx_tone = tx;
	}
	APP_SideChanged(s);
}

void APP_SaveSoon(void)
{
	s_dirty = true;
	s_save_ms = SYSTEM_Ms();
}

/* ------------------------------------------------------------------------------------------- load and save */
#define EXT_MAGIC0 'W'
#define EXT_MAGIC1 'X'
#define EXT_LAYOUT 2           /* ext[16]: 2 since 0.1's second test build (the TX time-out in ext[17]) */
#define TOT_UNITS_MAX 40u      /* ours: up to 10 minutes in 15 s steps; stock's byte 0x05 only goes to 12 (3 minutes) */
#define STOCK_TOT_MAX 12u

/* (0.1.1 review S1) the TX range kept in the settings: these codes, each with its complement (load, save) */
#define RANGE_CODE_HAM    0x6u
#define RANGE_CODE_LISTEN 0x3u
#define RANGE_CODE_FULL   0xAu
static uint8_t range_code(uint8_t r)
{
	return r == TXRANGE_FULL ? RANGE_CODE_FULL : r == TXRANGE_LISTEN ? RANGE_CODE_LISTEN : RANGE_CODE_HAM;
}

static void defaults(void)
{
	for (int s = 0; s < 2; s++) {
		gSide[s].freq = WX_VFO_START[s];        /* 146.520 MHz, 446.00625 MHz (util.c, with the VFO record's fallback) */
		gSide[s].mode = MODE_VFO;
		gSide[s].ch = 0;
		gSide[s].offset = WX_VFO_START_OFS[s];
		gSide[s].shift = 0;
		gSide[s].rx_tone = gSide[s].tx_tone = 0;
		gSide[s].power = 1;          /* Low until changed */
		gSide[s].step = s ? 4 : 4;   /* 12.5 kHz */
		gSide[s].narrow = s == 1;
		gSide[s].rxo_f = 0;
		gSide[s].rxo_am = false;
	}
	gOwn.ptt_mode = 0;
	gOwn.swap_ptt = 0;
	gOwn.tot = STOCK_TOT_MAX;    /* 3 minutes */
	gOwn.bright = 0;
	gOwn.scan_resume = 1;
	gOwn.key_lock = 0;
	gOwn.slides = 0;            /* A/B and the app pages change at once (0.1.1: the panel is slow) */
	gOwn.tx_range = TXRANGE_HAM;  /* (0.1.1 review S1) Ham + GMRS, and not chosen: the first start's screen asks */
	gOwn.range_set = 0;
	gOwn.full_ack = 0;
	gOwn.mic = 3;
	gOwn.roger = 0;
	gOwn.fm_code = 0;            /* 100.0 MHz until tuned (fm.c) */
	gOwn.fm_vol = 10;
	for (int i = 0; i < FM_PRESETS; i++)
		gOwn.fm_preset[i] = 0;
	gActive = 0;
	gWxSqKind = SQ_FACTORY;
	gWxVolume = 10;
}

static void load(void)
{
	defaults();
	if (!s_xf_ok)
		return;
	SETTINGS_Load();
	if (gStock.have_vfo) {
		for (int s = 0; s < 2; s++) {
			const StockVfo_t *v = &gStock.vfo[s];
			if (v->freq >= 1800000u && v->freq <= 130000000u) {   /* (0.1.1: the chip's top, 1300 MHz) */
				gSide[s].freq = v->freq;
				gSide[s].offset = v->offset;
				gSide[s].shift = v->shift;
				gSide[s].rx_tone = TONE_Normalise(v->rx_tone);
				gSide[s].tx_tone = TONE_Normalise(v->tx_tone);
				gSide[s].power = v->power ? 1 : 0;
				gSide[s].narrow = v->narrow;
				gSide[s].step = v->step < STEP_N ? v->step : 4;
			}
		}
	}
	const uint8_t *e = gStock.ext;
	bool ours = e[0] == EXT_MAGIC0 && e[1] == EXT_MAGIC1;
	if (gStock.raw[SET_TOT] > STOCK_TOT_MAX)      /* never leave stock's byte out of its range (0.1's first build did) */
		gStock.raw[SET_TOT] = STOCK_TOT_MAX;
	if (ours) {
		gSide[0].mode = e[2] & 1;
		gSide[0].ch = (uint16_t)(e[3] | e[4] << 8);
		gSide[1].mode = e[5] & 1;
		gSide[1].ch = (uint16_t)(e[6] | e[7] << 8);
		gActive = e[8] & 1;
		gOwn.ptt_mode = e[9] & 1;
		/* (0.1.1 review S1) the TX range: a code in e[9] bits 4-7 and its complement in e[15] bits 4-7. Anything else
		 * (0.1's records: zeros; erased: 0xFF; a bad or foreign record) is "not chosen": Ham + GMRS, nothing
		 * transmits, and the first start's screen asks (Full is only ever its own explicit code) */
		{
			uint8_t c = (uint8_t)(e[9] >> 4), k = (uint8_t)(e[15] >> 4);
			if ((c ^ k) == 0xFu && (c == RANGE_CODE_HAM || c == RANGE_CODE_LISTEN || c == RANGE_CODE_FULL)) {
				gOwn.tx_range = c == RANGE_CODE_FULL ? TXRANGE_FULL : c == RANGE_CODE_LISTEN ? TXRANGE_LISTEN : TXRANGE_HAM;
				gOwn.range_set = 1;
				gOwn.full_ack = gOwn.tx_range == TXRANGE_FULL;   /* kept Full: its warning was taken (a public build) */
			}
		}
		gWxSqKind = e[10] & 1;
		gOwn.bright = e[14] >> 4 & 1u ? BRIGHT_75 : e[11] & 3u;   /* (0.2.4) 75 %: e[14] bit 4 (older versions: 100 %) */
		gOwn.mic = (uint8_t)(e[11] >> 2 & 7u) >= 1u && (e[11] >> 2 & 7u) <= 5u ? (uint8_t)(e[11] >> 2 & 7u) : 3u;   /* (0.1.1) */
		gOwn.roger = (uint8_t)(e[11] >> 5 & 1u);                  /* (0.1.1) */
		gWxVolume = e[12] <= 15 ? e[12] : 10;
		gOwn.scan_resume = e[13] <= 2 ? e[13] : 1;
		gOwn.key_lock = e[14] & 1;
		gOwn.slides = (uint8_t)(e[14] >> 1 & 1);   /* 0.1.1: bit 1 (0 in 0.1's records: off) */
		gOwn.swap_ptt = e[15] & 1;
		/* (0.1.2) a side's VFO on a receive-only preset (LISTS): e[11] bits 6 (A) and 7 (B), heard in AM: e[14] bits
		 * 2 and 3 (0 in older records: none) */
		for (int s = 0; s < 2; s++) {
			gSide[s].rxo_f = e[11] >> (6 + s) & 1u ? gSide[s].freq : 0u;
			gSide[s].rxo_am = (e[14] >> (2 + s) & 1u) != 0;
		}
		/* the FM radio (ext[18-29], zeros before this build: "not set"): its frequency in 50 kHz steps from 64 MHz plus one
		 * (10 bits) and its volume (4 bits), then five presets coded the same way */
		gOwn.fm_code = (uint16_t)(e[18] | (e[19] & 3u) << 8);
		if (!FM_CodeToKhz(gOwn.fm_code) || FM_CodeToKhz(gOwn.fm_code) > 108000u)
			gOwn.fm_code = 0;
		gOwn.fm_vol = (uint8_t)(e[19] >> 4) ? (uint8_t)(e[19] >> 4) : 10;
		for (int i = 0; i < FM_PRESETS; i++) {
			uint16_t c = (uint16_t)(e[20 + 2 * i] | e[21 + 2 * i] << 8);
			gOwn.fm_preset[i] = FM_CodeToKhz(c) && FM_CodeToKhz(c) <= 108000u ? c : 0;
		}
		for (int s = 0; s < 2; s++)
			if (gSide[s].ch >= CHANNEL_COUNT)
				gSide[s].ch = 0;
	}
	if (ours && e[16] == EXT_LAYOUT && e[17] >= 1 && e[17] <= TOT_UNITS_MAX)
		gOwn.tot = e[17];
	else if (gStock.raw[SET_TOT] >= 1)
		gOwn.tot = gStock.raw[SET_TOT];
	if (!ours || e[16] != EXT_LAYOUT || !gOwn.range_set) {
		/* The first start of this WaveX (after stock, or after an older WaveX build), and every start that asks for the
		 * TX range (an update from 0.1, a settings reset; the final review): the first transmission must be at Low.
		 * Stock's VFO log often says High, and a side left on a channel could be a High one: both sides start on their
		 * VFO, at Low. The user chooses from there (# in VFO mode, or Settings). */
		for (int s = 0; s < 2; s++) {
			gSide[s].power = 1;
			gSide[s].mode = MODE_VFO;
		}
	}
	ZN_Load(ours ? e : 0);           /* (0.1.2) a journaled write a power cut stopped is finished; the zones, each side's */
	gLocked = gOwn.key_lock;
}

static void save(void)
{
	uint8_t *e = gStock.ext;

	if (BATT_Empty())               /* no flash writes on an empty battery: they could be cut short; later, or never */
		return;
	s_dirty = false;
	if (!s_xf_ok)
		return;
	/* each VFO into its stock record; above 999.99999 MHz (the record's eight digits) the record keeps what it held, so
	 * the side never comes back 1000 MHz lower on a 2 m transmit frequency (0.1.1, the review's S4; util.c) */
	for (int s = 0; s < 2; s++)
		wx_vfo_record(&gStock.vfo[s], &gSide[s], gStock.have_vfo, s);
	gStock.have_vfo = true;
	e[0] = EXT_MAGIC0;
	e[1] = EXT_MAGIC1;
	e[2] = gSide[0].mode;
	e[3] = (uint8_t)gSide[0].ch;
	e[4] = (uint8_t)(gSide[0].ch >> 8);
	e[5] = gSide[1].mode;
	e[6] = (uint8_t)gSide[1].ch;
	e[7] = (uint8_t)(gSide[1].ch >> 8);
	e[8] = gActive;
	e[9] = (uint8_t)(gOwn.ptt_mode | (gOwn.range_set ? range_code(gOwn.tx_range) << 4 : 0u));   /* (S1, load) */
	e[10] = gWxSqKind;
	e[11] = (uint8_t)((gOwn.bright & 3u) | (gOwn.mic & 7u) << 2 | (gOwn.roger & 1u) << 5
	                  | (gSide[0].rxo_f && gSide[0].rxo_f == gSide[0].freq ? 0x40u : 0u)
	                  | (gSide[1].rxo_f && gSide[1].rxo_f == gSide[1].freq ? 0x80u : 0u));
	e[12] = gWxVolume;
	e[13] = gOwn.scan_resume;
	e[14] = (uint8_t)(gOwn.key_lock | gOwn.slides << 1 | (gSide[0].rxo_am ? 4u : 0u) | (gSide[1].rxo_am ? 8u : 0u) | (gOwn.bright == BRIGHT_75 ? 0x10u : 0u));
	e[15] = (uint8_t)(gOwn.swap_ptt | (gOwn.range_set ? (~range_code(gOwn.tx_range) & 0xFu) << 4 : 0u));
	e[16] = EXT_LAYOUT;
	e[17] = gOwn.tot;
	e[18] = (uint8_t)gOwn.fm_code;
	e[19] = (uint8_t)((gOwn.fm_code >> 8) & 3u) | (uint8_t)((gOwn.fm_vol & 15u) << 4);
	for (int i = 0; i < FM_PRESETS; i++) {
		e[20 + 2 * i] = (uint8_t)gOwn.fm_preset[i];
		e[21 + 2 * i] = (uint8_t)(gOwn.fm_preset[i] >> 8);
	}
	ZN_Save(e);                      /* (0.1.2) each side's zone, Show zone: spare bits of e[2], e[5], e[8] (zone.h) */
	/* stock's own byte keeps a value stock knows (0-12), the nearest to ours, for going back to stock */
	gStock.raw[SET_TOT] = (uint8_t)(gOwn.tot < STOCK_TOT_MAX ? gOwn.tot : STOCK_TOT_MAX);
	gStock.have_settings = true;
	if (SETTINGS_SaveVfos() || SETTINGS_SaveSettings())
		UI_Note("Save failed", C_RED);
}

/* ------------------------------------------------------------------------------------------- the backlight
 * As the stock setting 0x03: 0 always on, 1-4 = 5/10/15/20 s after the last key, PTT or signal. */
uint8_t APP_BrightPct(void)
{
	static const uint8_t P[5] = { 100, 50, 25, 10, 75 };   /* by gOwn.bright */
	return P[gOwn.bright < 5u ? gOwn.bright : 0u];
}

void APP_BrightStep(int dir)                 /* 10, 25, 50, 75, 100 %, round */
{
	static const uint8_t O[5] = { 3, 2, 1, BRIGHT_75, 0 };
	unsigned i = 0;
	while (i < 4u && O[i] != gOwn.bright)
		i++;
	gOwn.bright = O[(i + (dir > 0 ? 1u : 4u)) % 5u];
}

/* the level through the driver's "app" percentage: the driver itself stays as it is. (0.2.4) a tester: dimmed for the last
 * 3 s (2 of 5) before the light goes off; a key, PTT or a signal brings it back */
static void light_level(bool dim)
{
	uint8_t p = APP_BrightPct();
	BACKLIGHT_App(!dim ? p : p > 25u ? 10u : p > 10u ? 5u : 3u);
}

static void light_wake(void)
{
	s_light_ms = SYSTEM_Ms();
	if (!s_light_on) {
		s_light_on = true;
		light_level(false);
	}
}

uint8_t APP_LightStep(void)
{
	uint8_t bl = gStock.raw[SET_BACKLIGHT];
	return bl > 4u ? 0 : bl == 4u && gX.light_long ? (uint8_t)(4u + gX.light_long) : bl;
}

static void light_tick(void)
{
	static const uint8_t SEC[8] = { 0, 5, 10, 15, 20, 30, 60, 120 };
	uint32_t for_ms = SEC[APP_LightStep()] * 1000u, on = SYSTEM_Ms() - s_light_ms;

	if (!s_light_on) {
		BACKLIGHT_Refresh(WX_TICK_MS);           /* fading out */
		return;
	}
	if (!for_ms) {
		light_level(false);
		return;
	}
	if (gX.light_dim) {                          /* (0.2.6) dims and stays; the time doesn't run on, so it can't wrap round */
		light_level(on >= for_ms);
		if (on > 0x40000000u)
			s_light_ms = SYSTEM_Ms() - 0x20000000u;
		return;
	}
	light_level(on >= for_ms - (for_ms == 5000u ? 2000u : 3000u));
	if (on >= for_ms) {
		s_light_on = false;
		BACKLIGHT_FadeOut();
	}
}

void APP_Beep(void)
{
	/* No key tone in 0.1: a tone from the BK4819 was heard on the air on these radios (Open UV-5R Mini, app.c), and
	 * the MCU's DAC needs JieLi's audio library, which this build doesn't have. The light wakes instead. */
	light_wake();
}

/* ------------------------------------------------------------------------------------------- transmit */
/* The time-out: ours (gOwn.tot, 1-40 x 15 s, kept in our own record); never off in this build */
uint32_t APP_TotMs(void)
{
	uint8_t t = gOwn.tot;
	return t >= 1 && t <= TOT_UNITS_MAX ? t * 15000u : 180000u;
}

/* (0.1.2) the side's channel has its own busy lock (byte 15 bit 3, CHIRP's bcl; the channel editor sets it): as stock,
 * it counts as Settings > Transmit > Busy lock does, for that channel */
static bool channel_bcl(uint8_t side)
{
	uint8_t b = 0;

	if (gSide[side].mode != MODE_CH || !gSide[side].ch_ok || !s_xf_ok)
		return false;
	EXTFLASH_Read((uint32_t)gSide[side].ch * CHANNEL_SIZE + 15u, &b, 1);
	return (b & 0x08u) != 0;
}

static void tx_start(uint8_t side)
{
	const char *why;

	uint8_t was;

	if (ALERT_TxBegin())
		gListen = side ^ 1u;             /* (0.2.0) it was looking at the weather: this side is listened to first (busy lock) */
	was = gListen;
	SCAN_Stop();
	if (side != gActive) {
		gActive = side;
		APP_SaveSoon();
	}
	gListen = side;
	if (was != side)
		WR_Tune(&gSide[side].t);         /* the receive front end on the band about to send (dual watch looked away) */
	why = BATT_Empty() ? "Battery low: no TX" : WR_TxRefusal(&gSide[side].t);
	if (!why && (gStock.raw[SET_BCL] || channel_bcl(side))) {
		/* busy lock: the side about to send, its own channel. If the receiver was on the other side (or dual watch was
		 * looking there), it listens here first: 40 ms to settle, then 60 ms of the squelch's looks. */
		if (was != side || SCAN_On()) {
			for (int i = 0; i < 10; i++) {
				SYSTEM_DelayMs(WX_TICK_MS);
				WR_Tick();
			}
		}
		if (WR_Open() || WR_Carrier())
			why = "Channel busy";
	}
	if (why) {
		UI_Note(why, C_RED);
		s_ptt_block = true;          /* until PTT is let go */
		APP_Retune();
		return;
	}
	WR_Monitor(false);
	TXR_VoiceTx();                   /* TEXT's modem off first (txtradio.c), so nothing of it goes out with the voice */
	FM_TxBegin();                    /* the checks passed: the FM receiver closes before the radio sends (fm.c) */
	if (!WR_TxStart(&gSide[side].t)) {
		UI_Note("TX failed", C_RED);
		s_ptt_block = true;
		APP_Retune();
		return;
	}
	s_tx = true;
	s_tx_side = side;
	s_tx_ms = SYSTEM_Ms();
	UI_Draw(true);
}

static bool s_data;                  /* the transmission is TEXT's (txtradio.c, APP_DataTxBegin) */

/* Roger (0.1.1, Settings > Transmit; Off by default): when PTT is let go after a voice transmission a short beep goes
 * out at its end, inside it (1200 Hz then 1600 Hz, 100 ms each, the microphone out), then it unkeys. Not after the
 * time-out, the cable, an empty battery or the power switch: those end it at once (tx_end), and the time-out still
 * counts during the beep. PTT pressed during it doesn't hold it on; a PTT still held after it waits to be let go. */
#define ROGER_MS 200u
static uint32_t s_roger_ms;               /* when the roger began (| 1); 0: none */
static bool     s_roger2;
static bool     s_tag;                    /* (0.2.0) my name goes out after the voice (who.c, txtradio.c TXR_TagBegin) */

static void tx_end(void)
{
	s_roger_ms = 0;
	if (!s_tx)
		return;
	if (s_data) {                    /* TEXT puts its modem back, then APP_DataTxEnd */
		TXR_Abort();
		return;
	}
	if (s_tag)
		TXR_TagEnd();
	s_tag = false;
	WR_TxEnd();
	s_tx = false;
	gListen = gActive;
	DW_Reset();
	APP_Retune();
	UI_Draw(true);
}

bool APP_Transmitting(void) { return s_tx; }
bool APP_LightOn(void) { return s_light_on; }
uint8_t APP_TxSide(void) { return s_tx_side; }
void APP_SaveNow(void)
{
	if (!s_tx) {
		save();
		TXR_SaveNow();
	}
}

/* the voice is over: my name after it (true), or the end */
static bool tag_begin(void)
{
	WR_TxTone(0);
	s_tag = TXR_TagBegin(s_tx_side, SYSTEM_Ms() - s_tx_ms);
	if (s_tag)
		UI_Note("Sending name", C_TEAL);
	return s_tag;
}

/* PTT-A (PA4, the top button) and PTT-B (PA12, the bottom one), each needing 40 ms of steady contact.
 * Safety: neither counts until both have been released for a second after power-on (below); nothing starts to
 * transmit while the cable is busy or for a second after its last
 * byte (the K1 jack carries both, so a programming cable's data can reach PTT-B: Open UV-5R Mini RE-NOTES), and a
 * transmission ends if cable bytes come in. */
bool APP_PttRaw(uint8_t which)
{
	return which ? KEYBOARD_IsPtt2Pressed() : KEYBOARD_IsPttPressed();
}

/* Neither PTT counts until both have read released for PTT_ARM_MS in a row after start-up (any low reading starts the
 * count again): on a radio PTT-B (PA12) read low for a while as the board powered up and keyed short blips at every
 * start-up (Open UV-5R Mini, app.c PTT_ARM_MS). This also covers a PTT held at power-on. */
#define PTT_ARM_MS 1000u
static bool     s_ptt_armed;
static uint16_t s_ptt_arm_ms;
static bool     s_fn_b;                  /* PTT B, a function key, is down */
static void     fn_key(uint8_t fn, bool held);

static void ptt_tick(void)
{
	bool raw[2] = { KEYBOARD_IsPttPressed(), KEYBOARD_IsPtt2Pressed() };
	bool cable = SYSTEM_Ms() - PROG_LastTrafficMs() < 1000u;   /* a PC programming, not a stray byte (prog.c) */
	/* any byte within 500 ms (a PTT-B press puts one on the jack's line; cable glitches too): a PTT press must hold
	 * steady 150 ms instead of 40 (Open UV-5R Mini's filter), so a glitch never keys and a real press still does */
	uint32_t steady = SYSTEM_Ms() - PROG_LastByteMs() < 500u ? 150u : 40u;
	bool any;

	if (!s_ptt_armed) {
		if (raw[0] || raw[1])
			s_ptt_arm_ms = 0;
		else if ((s_ptt_arm_ms += WX_TICK_MS) >= PTT_ARM_MS)
			s_ptt_armed = true;
		raw[0] = raw[1] = false;
	}
	for (int i = 0; i < 2; i++) {
		if (raw[i] == s_ptt[i]) {
			s_ptt_ms[i] = 0;
			continue;
		}
		if ((s_ptt_ms[i] += WX_TICK_MS) >= steady) {
			s_ptt[i] = raw[i];
			s_ptt_ms[i] = 0;
		}
	}
	any = s_ptt[0] || s_ptt[1];
	/* (0.2.0) PTT B given another job (Settings > Keys): the button that would send on B never transmits then; a press
	 * does its job once (not while something is sent or the cable is busy) */
	if (KEYS_Fn(KEYF_PTTB) != KF_DEFAULT) {
		uint8_t b = gOwn.swap_ptt ? 0 : 1;
		bool press = s_ptt[b] && !s_fn_b;
		s_fn_b = s_ptt[b];
		any = s_ptt[b ^ 1u];
		if (press && !s_tx && !cable)
			fn_key(KEYS_Fn(KEYF_PTTB), false);
	}
	if (s_data) {                    /* TEXT is sending: PTT does nothing (txtradio.c stops on cable bytes, and times out) */
		if (any && TXR_Yields())
			tx_end();                /* (0.2.0) a relay's repeat, the ID on home: the user first, the voice starts at the next pass */
		else if (any)
			s_ptt_block = true;      /* until PTT is let go after the data */
		return;
	}
	if (s_tx && cable) {
		tx_end();
		UI_Note("Cable busy: no TX", C_ORANGE);
		s_ptt_block = true;
		return;
	}
	if (s_tag) {                     /* my name going out: PTT pressed again cuts it, and the voice starts at the next pass */
		if (any || SYSTEM_Ms() - s_tx_ms >= APP_TotMs() || !TXR_TagTick())
			tx_end();
		return;
	}
	if (s_roger_ms) {                /* the roger going out: it ends this transmission, whatever PTT does now */
		uint32_t now = SYSTEM_Ms();
		if (now - s_roger_ms >= ROGER_MS || now - s_tx_ms >= APP_TotMs()) {
			s_roger_ms = 0;
			if (!any && now - s_tx_ms < APP_TotMs() && tag_begin())
				return;
			tx_end();
			s_ptt_block = any;       /* a PTT still held sends again only once let go */
		} else if (!s_roger2 && now - s_roger_ms >= ROGER_MS / 2u) {
			WR_TxTone(1600);
			s_roger2 = true;
		}
		return;
	}
	if (!any) {
		s_ptt_block = false;
		if (s_tx && gOwn.roger && SYSTEM_Ms() - s_tx_ms < APP_TotMs()) {
			s_roger_ms = SYSTEM_Ms() | 1u;
			s_roger2 = false;
			WR_TxTone(1200);
		} else if (s_tx && !tag_begin())
			tx_end();
		return;
	}
	light_wake();
	if (s_tx) {
		if (SYSTEM_Ms() - s_tx_ms >= APP_TotMs()) {
			tx_end();
			UI_Note("TX time-out", C_ORANGE);
			s_ptt_block = true;
		}
		return;
	}
	/* PTT sends from home, and from the FM radio's screen as stock (the FM radio pauses for it: tx_start, fm.c);
	 * not from the menus and the other apps, but for SAT's pass page (uniq.h UQ_Ptt): there either PTT sends on the
	 * shown side, the satellite's uplink, through the same gate */
	if (s_ptt_block)
		return;
	if (SIMPLE_On() && UI_Now() != SCR_SIMPLE && UI_Now() != SCR_RANGE)
		UI_Go(SCR_SIMPLE);                       /* (0.2.0) the emergency card, (1.0.5) a game, the FM radio: PTT talks, on
		                                          * simple mode's screen */
	if (UI_Now() != SCR_MAIN && UI_Now() != SCR_FM && !UQ_Ptt() && !(SIMPLE_On() && UI_Now() == SCR_SIMPLE))
		return;
	if (UI_Now() == SCR_FM)
		UI_Go(SCR_MAIN);                         /* home, to show the transmission or why there is none */
	if (cable) {
		UI_Note("Cable busy: no TX", C_ORANGE);
		s_ptt_block = true;
		return;
	}
	if (gEntryN) {
		/* (0.1.1 review B2) digits typed on home and not entered yet: the card shows them, but the side is still on its
		 * old frequency. Nothing is sent (and PTT-B doesn't move the entry onto B) until # or MENU enters them, or EXIT
		 * takes them away; this PTT press waits to be let go. */
		UI_Note("Finish with # or MENU", C_ORANGE);   /* (the review asked for "Finish the frequency: # or MENU": 142 px, the note has 108) */
		s_ptt_block = true;
		return;
	}
	if (SIMPLE_On()) {                       /* either PTT, on the channel shown, if sending is allowed there */
		const char *why = SIMPLE_Ptt();
		if (why) {
			UI_Note(why, C_ORANGE);
			s_ptt_block = true;
		} else
			tx_start(gActive);
	} else if (UQ_Ptt() || KEYS_Fn(KEYF_PTTB) != KF_DEFAULT)
		tx_start(UQ_Ptt() || gOwn.ptt_mode ? gActive : SIDE_A);
	else if (gOwn.ptt_mode == 0) {
		bool a = s_ptt[gOwn.swap_ptt ? 1 : 0];   /* the button that sends on A */
		tx_start(a ? SIDE_A : SIDE_B);
	} else
		tx_start(gActive);
}

/* ------------------------------------------------------------------------------------------- data transmit (TEXT)
 * txtradio.c sends a text, a receipt or the call-sign ID through here: the transmitter PTT keys (WR_TxStart, which
 * refuses whatever the transmit plan refuses) with PTT's conditions (the start-up arming, the cable, a flat battery,
 * nothing else sending). The rules for data come before this (txp.c: on GMRS only with GMRS send on, Off by default,
 * and then its limits; a call sign on the ham bands; with busy lock on, never on a busy channel: txtradio.c). While
 * data goes out PTT does nothing; txtradio.c keeps it under the time-out (GMRS data: sent at once against its own
 * deadline, then APP_KeysLetGo). */
bool APP_PttArmed(void) { return s_ptt_armed; }
bool APP_CableBusy(void) { return SYSTEM_Ms() - PROG_LastTrafficMs() < 1000u; }
/* (0.1.1 review S3) the same, for code that runs without the main loop while sending (GMRS data): first the UART's
 * own flags ("received, then quiet", CON0 bit 11, or "buffer full", bit 14: bytes came in by DMA, read or not), then
 * what the main loop does while sending (PROG_Drain: the bytes noted and dropped). Never the programming protocol. */
bool APP_CableByte(void)
{
	if (UART_Reg(0) & 0x4800u)
		return true;
	PROG_Drain();
	return APP_CableBusy();
}
bool APP_DataTx(void) { return s_data; }

const char *APP_DataTxBegin(const WxTune *t)
{
	const char *why;

	if (s_tx)
		return "Already sending";
	if (!s_ptt_armed)
		return "Starting up";
	if (APP_CableBusy())
		return "Cable busy: no TX";
	if (BATT_Empty())
		return "Battery low: no TX";
	if (SIMPLE_On() && SIMPLE_Ptt())         /* (0.2.0) simple mode without transmitting: no data either */
		return "Simple mode: no TX";
	why = WR_TxRefusal(t);
	if (why)
		return why;
	(void)ALERT_TxBegin();
	WR_Monitor(false);
	FM_TxBegin();                    /* as for voice: the FM receiver closes first (fm.c) */
	if (!WR_TxStart(t))
		return "TX failed";
	s_tx = s_data = true;
	s_tx_side = gActive;
	s_tx_ms = SYSTEM_Ms();
	return 0;
}

/* (0.1.1 review S1) the first start's TX range screen answered (apps.c): kept, and the gate opened to it */
void APP_RangeChosen(uint8_t range)
{
	gOwn.tx_range = range <= TXRANGE_FULL ? range : TXRANGE_HAM;
	gOwn.range_set = 1;
	gOwn.full_ack = gOwn.tx_range == TXRANGE_FULL;
	WR_SetTxRange(gOwn.tx_range);
	WR_SetTxRangeChosen(true);
	s_ptt_block = true;          /* a PTT held while choosing sends only after it is let go and pressed again */
	APP_SaveSoon();
}

/* (0.1.1 review S3) after something that ran without the main loop (GMRS data, sent at once against its deadline):
 * a key or PTT held through it counts only once let go, never as a press when it ends */
void APP_KeysLetGo(void)
{
	s_key = KEY_INVALID;
	s_key_ms = 0;
	s_key_long = s_key_fired = false;
	s_wait_release = true;
	s_ptt_block = true;
}

void APP_DataTxEnd(void)
{
	if (!s_data)
		return;
	WR_TxEnd();
	s_tx = s_data = false;
	gListen = gActive;
	DW_Reset();
	APP_Retune();
}

/* ------------------------------------------------------------------------------------------- keys
 * KEYBOARD_Poll gives the key held now. Keys with a long-press job (#, A/B) act on release or at 0.7 s; UP and DOWN
 * repeat after 0.7 s; the others act when pressed. The side key below B (three lines; KEY_EQUALS): a short press turns
 * the FM radio on or off (as stock), held for half a second it is the monitor while held.
 * (0.2.0) What the side key, the flashlight key and, on home, * and # do is chosen in Settings > Keys (keys.c); V/M held
 * on home is the channel menu; in simple mode MENU held leaves it. */
#define MON_HOLD_MS 500u
static bool has_long(uint8_t k)
{
	return k == KEY_HASH || k == KEY_AB || k == KEY_STAR || k == KEY_EQUALS
	       || (k == KEY_LAMP && KEYS_Fn(KEYF_LAMP_HOLD) != KF_NONE && UI_Now() != SCR_KEYTEST && !SIMPLE_On())
	       || (k == KEY_VM && UI_Now() == SCR_MAIN) || (k == KEY_MENU && UI_Now() == SCR_SIMPLE && SIMPLE_On());
}

/* the function key k has now, pressed or held; KF_NONE: a key with no choice of its own */
static uint8_t fn_of(uint8_t k, bool lng)
{
	return k == KEY_EQUALS ? KEYS_Fn(lng ? KEYF_SIDE_HOLD : KEYF_SIDE) : k == KEY_LAMP ? KEYS_Fn(lng ? KEYF_LAMP_HOLD : KEYF_LAMP)
	       : k == KEY_STAR ? KEYS_Fn(lng ? KEYF_STAR_HOLD : KEYF_STAR) : k == KEY_HASH ? KEYS_Fn(lng ? KEYF_HASH_HOLD : KEYF_HASH)
	       : KF_NONE;
}

/* one of the functions, from a key: not over a screen that must be answered or would lose what is typed, nor in simple
 * mode; with the keys locked only the light and the lock itself */
static void fn_key(uint8_t fn, bool held)
{
	light_wake();
	if (SIMPLE_On() || UI_Now() == SCR_KEYTEST)
		return;
	if (gLocked && fn != KF_LAMP && fn != KF_LOCK) {
		if (fn != KF_NONE)
			UI_Note("Locked: hold *", C_ORANGE);
		return;
	}
	if (fn != KF_LAMP && (UI_Now() == SCR_RANGE || UI_Now() == SCR_EDIT || (UI_Now() == SCR_ZONES && ZUI_Busy())))
		return;                          /* the first start's TX range screen is answered with MENU, not left; (0.1.2) nor
		                                  * an edit in ZONES or the channel editor (it would be lost) */
	if (fn == KF_MONITOR && held) {
		if (UI_Now() == SCR_MAIN || UI_Now() == SCR_SMETER || UI_Now() == SCR_SIGNAL || UI_Now() == SCR_WEATHER) {
			s_mon_key = true;        /* open while it is held (keys_tick) */
			WR_Monitor(true);
		}
		return;
	}
	KEYS_Do(fn);
}

/* (1.0.4) the key beep, through the DAC like CLOCK's alarm: never the radio chip, so nothing is sent (snd.c). Not over a
 * station being heard, a word being said or another sound. (1.0.5, a tester: "sporadic") as the key goes down, on every key:
 * those with a second job beeped when let go; and a key pressed while the last one's beep still plays gets its own */
static void key_click(bool lng)
{
	static uint32_t until;
	uint32_t now = SYSTEM_Ms();

	if (!gX.key_beep || s_tx || WR_Open() || TALK_Speaking() || (SND_Playing() && (int32_t)(until - now) <= 0))
		return;
	if (SND_Play(gLocked ? 600 : lng ? 1500 : 1100, 35))
		until = now + 150u;
}

static void key_event(uint8_t k, bool lng, bool rpt)
{
	light_wake();
	if (UI_Now() == SCR_KEYTEST) {          /* the key test shows every key, locked or not */
		UI_Key(k, lng, rpt);
		return;
	}
	if (SIMPLE_On() && UI_Now() != SCR_RANGE) {  /* (0.2.0) the light and simple mode's own keys, nothing else; no key lock */
		if (k == KEY_LAMP)
			IO_Lamp(!IO_LampIsOn());
		else if (k != KEY_EQUALS)
			UI_Key(k, lng, rpt);
		return;
	}
	if (gLocked && k == KEY_STAR && lng) {  /* 0.1.9 (testers): unlocks on every screen. 0.2.0: * held, as stock,
	                                         * whatever * was given in Settings > Keys: one way that is always there */
		APP_SetLocked(false);
		UI_Note("Keys unlocked", C_ORANGE);
		return;
	}
	if (gLocked && fn_of(k, lng) != KF_LAMP && fn_of(k, lng) != KF_LOCK) {
		if (!rpt)
			UI_Note("Locked: hold *", C_ORANGE);
		return;
	}
	if (k == KEY_LAMP || k == KEY_EQUALS || gLocked || ((k == KEY_STAR || k == KEY_HASH) && UI_Now() == SCR_MAIN && !gEntryN)) {
		fn_key(fn_of(k, lng), lng);
		return;
	}
	UI_Key(k, lng, rpt);
}

static void keys_tick(void)
{
	uint8_t k = KEYBOARD_Poll();

	if (s_wait_release) {             /* keys held from power-on are not presses */
		if (k == KEY_INVALID)
			s_wait_release = false;
		return;
	}
	if (k != s_key) {
		if (s_key != KEY_INVALID) {
			if (s_mon_key) {                 /* the monitor, held: until let go */
				s_mon_key = false;
				WR_Monitor(false);
			} else if (has_long(s_key) && !s_key_long && !s_key_fired && s_key_ms >= 20u)
				key_event(s_key, false, false);
		}
		s_key = k;
		s_key_ms = 0;
		s_key_long = s_key_fired = s_key_clicked = false;
		return;
	}
	if (k == KEY_INVALID)
		return;
	s_key_ms = (uint16_t)(s_key_ms + WX_TICK_MS);
	if (s_key_ms < 20u)
		return;                       /* 20 ms debounce */
	if (!s_key_clicked) {
		s_key_clicked = true;
		key_click(false);
	}
	if (has_long(k)) {
		if (!s_key_long && s_key_ms >= (k == KEY_EQUALS && UI_Now() != SCR_KEYTEST ? MON_HOLD_MS : 700u)) {
			s_key_long = true;
			key_click(true);
			key_event(k, true, false);
		}
		return;
	}
	if (!s_key_fired) {
		s_key_fired = true;
		key_event(k, false, false);
	} else if ((k == KEY_UP || k == KEY_DOWN) && s_key_ms >= 700u && (s_key_ms - 700u) % 100u == 0)
		key_event(k, false, true);
}

/* ------------------------------------------------------------------------------------------- the power switch
 * PB11 high: the switch is off. Acted on after 0.2 s high in a row, as Open UV-5R Mini does on these radios (stock acts
 * after 25 ms; the longer wait keeps a short high on PB11, e.g. while the board powers up, from switching the radio
 * off, and the latch holds the power meanwhile). Save, then let the power latch go (BOARD_PowerOff), as stock. */
static void power_tick(void)
{
	if (!GPIO_CheckBit(PIN_POWER_SENSE)) {
		s_off_ms = 0;
		return;
	}
	if ((s_off_ms += WX_TICK_MS) < 200u)
		return;
	if (s_tx)
		tx_end();
	FM_Stop();
	IO_Lamp(false);
	TXR_Bye();                       /* (0.2.0) a Morse ID still owed from TEXT */
	APP_ToneFlush();
	if (s_dirty)
		save();
	TXR_SaveNow();
	EXT_SaveNow();
	PHONE_Off();
	UI_Busy("WaveX", "Bye");
	SYSTEM_DelayMs(200);
	BOARD_PowerOff();
}

/* ------------------------------------------------------------------------------------------- an empty battery
 * (battery.c). Everything off, nothing saved (no flash writes on an empty battery), the power latch let go. On these
 * radios the power switch holds the power as well (Open UV-5R Mini's finding), so the CPU then waits: the switch
 * turned off ends it, a key or PTT shows why the screen is dark, and a battery above 6.4 V for 10 s (the charger)
 * starts the radio again. Nothing can transmit from here. */
static void flat_show(void)
{
	char b[16];
	uint16_t cv = BATT_ReadNow();
	wx_dec(b, cv / 100u, 0);
	{
		int n = wx_strlen(b);
		b[n++] = '.';
		b[n++] = (char)('0' + cv / 10u % 10u);
		b[n++] = ' ';
		b[n++] = 'V';
		b[n] = 0;
	}
	UI_Busy("Battery empty", b);
}

static void flat_off(void) __attribute__((noreturn));
static void flat_off(void)
{
	uint32_t t, look, shown = 0;
	uint8_t good = 0, off = 0;
	bool on = true;

	if (s_tx)
		tx_end();
	SCAN_Stop();
	FM_Stop();                                       /* nothing is saved here: only the receiver closed */
	PHONE_Off();
	IO_Lamp(false);
	IO_LedRx(false);
	IO_LedTx(false);
	IO_Amp(0xFF, false);
	BK4819_Sleep();
	flat_show();
	t = look = SYSTEM_Ms();
	shown = t + 3000u;
	GPIO_ClearBit(PIN_POWER_HOLD);
	for (;;) {
		SYSTEM_WatchdogClear();
		SYSTEM_DelayMs(20);
		t = SYSTEM_Ms();
		if (GPIO_CheckBit(PIN_POWER_SENSE)) {        /* the switch is off */
			if (++off >= 10)
				BOARD_PowerOff();
		} else
			off = 0;
		if ((int32_t)(t - look) >= 2000) {
			look = t;
			good = BATT_ReadNow() >= FLAT_BACK_CV ? (uint8_t)(good + 1u) : 0;
			if (good >= 5) {                         /* charged enough: start again */
				GPIO_SetBit(PIN_POWER_HOLD);
				SYSTEM_DelayMs(10);
				IRQ_GlobalOff();
				P33_Write(0xA0u, 0x10u);             /* the chip's own restart */
				for (;;)
					;
			}
		}
		if (KEYBOARD_Poll() != KEY_INVALID || KEYBOARD_IsPttPressed() || KEYBOARD_IsPtt2Pressed()) {
			shown = t + 5000u;
			if (!on) {
				on = true;
				ST7735S_Sleep(false);
				flat_show();
				light_level(false);
			}
		} else if (on && (int32_t)(t - shown) >= 0) {
			on = false;
			BACKLIGHT_Set(false);
			ST7735S_Sleep(true);
		}
	}
}

/* ------------------------------------------------------------------------------------------- start and tick */
/* PC6 (PIN_WIRE): free on a stock board, and where a receive-audio wire mod is soldered (Open UV-5R Mini RX-WIRE). It is
 * made an input with no pulls and no digital input at power-on, so it can never drive against the radio chip's audio. */
static void pc6_guard(void)
{
	GPIO_Port_t *q = GPIO_PIN_TO_PORT(PIN_WIRE);
	uint32_t m = GPIO_PIN_TO_BIT(PIN_WIRE);

	q->PU &= ~m;
	q->PD &= ~m;
	q->DIE &= ~m;
	q->DIR |= m;
}

void APP_Init(void)
{
	BOARD_Init();
	pc6_guard();
	ST7735S_KeepDark(true);
	ST7735S_Init();
	KEYBOARD_Init();
	CRASH_Init();
	BK4819_Init();
	EXTFLASH_Init();
	s_xf_id = EXTFLASH_ReadId();
	s_xf_ok = s_xf_id == EXTFLASH_ID;
	s_xf_ok = EXTFLASH_IdOk(s_xf_id);
	if (s_xf_ok) {
		EXTFLASH_Read(CALIB_ADDR, gScratch, CALIB_LEN);   /* read only: the calibration is never written */
		CALIB_Set(gScratch);
		EXTFLASH_Read(0xF230u, gScratch, 21);             /* the factory band limits, for TX range Full (read only) */
		WR_SetFactoryLimits(gScratch);
	}
	BK4819_Filters();
	ADC_Init();
	WR_Init();
	load();
	WR_SetTxRange(gOwn.tx_range);
	WR_SetTxRangeChosen(gOwn.range_set);
	WR_SetMic(gOwn.mic);
	side_tune(0);
	side_tune(1);
	gListen = gActive;
	s_wait_release = true;
	if (s_xf_ok)
		PROG_Init();
	TXR_Init();
	EXT_Load();
	PHONE_Init();
	UI_Boot();
	ST7735S_KeepDark(false);
	light_level(false);
	s_light_on = true;
	s_light_ms = SYSTEM_Ms();
	for (uint32_t t0 = SYSTEM_Ms(); SYSTEM_Ms() - t0 < (gX.wallpaper && gX.boot_ms10 ? gX.boot_ms10 * 100u : 900u);)
		SYSTEM_DelayMs(10), SYSTEM_WatchdogClear();
	SIMPLE_Rescue();                 /* (0.2.0) EXIT held from power-on: out of simple mode */
	APP_Retune();
	UI_Go(gOwn.range_set ? SCR_MAIN : SCR_RANGE);   /* (0.1.1 review S1) the first start: the TX range screen */
	if (!s_xf_ok)
		UI_Note("No memory chip!", C_RED);
	else if (!CALIB_Present())
		UI_Note("No TX: no calibration", C_ORANGE);
}

void APP_Tick(void)
{
	power_tick();
	if (s_tx && s_xf_ok)
		PROG_Drain();
	if (!s_tx && s_xf_ok) {
		bool fm = FM_On();
		int p = PROG_Poll();
		/* (0.2.8) a look at the screen or the status only: nothing to set up again, and the light stays as it is */
		if (p && (p != 3 || fm)) {
			if (p == 2) {
				s_chp[0].on = s_chp[1].on = false;
				s_cht.on = false;                   /* (0.1.7) the cable's channels win */
				load();
				WR_SetTxRange(gOwn.tx_range);
				WR_SetTxRangeChosen(gOwn.range_set);
				side_tune(0);
				side_tune(1);
				gListen = gActive;
			}
			APP_Retune();
			if (p != 3)                                 /* (0.2.0) 3: it only looked at the screen or the status */
				UI_Go(gOwn.range_set ? SCR_MAIN : SCR_RANGE);   /* (S1) settings written without a range: asked again */
			light_wake();
		}
	}
	ptt_tick();
	keys_tick();
	if (!s_tx) {
		WR_Tick();
		if (WR_Open())
			light_wake();
		/* (0.2.3) not while the radio talks: every retune is a tick in the speaker, and dual watch makes one every
		 * 150 and 90 ms (a tester's recording: pops all through the voice, at just those times) */
		if (TALK_Speaking())
			;
		else if (SCAN_On())
			SCAN_Tick();
		else if (DW_On())
			DW_Tick();
	}
	TXR_Tick();                      /* TEXT: listening, and its transmissions (they run while s_tx) */
	APPS2_Background();
	EXT_Tick();                      /* (0.2.0) the new features' background parts */
	APPS3_Background();              /* (0.1.2) sounds through the DAC, CLOCK's timer */
	FM_Tick();
	FM_Poll();
	switch (BATT_Tick()) {
	case FLAT_WARN:
		if (UI_Now() != SCR_KEYTEST) {
			light_wake();
			UI_Note("Battery empty", C_RED);
		}
		break;
	case FLAT_OFF:
		flat_off();
	default:
		break;
	}
	UI_Tick();
	light_tick();
	/* (0.1.7) only where no app is using the shared scratch block, which the write needs for the sector */
	if (s_cht.on && !s_tx && SYSTEM_Ms() - s_cht.ms > 1500u && (UI_Now() == SCR_SETTINGS || UI_Now() == SCR_MAIN))
		APP_ToneFlush();
	if (s_dirty && !s_tx && !WR_Open() && SYSTEM_Ms() - s_save_ms > 3000u)
		save();
}

/* ------------------------------------------------------------------------------------------- for the screens */
uint16_t APP_Step(uint8_t s) { return STEPS[gSide[s].step < STEP_N ? gSide[s].step : 4]; }
uint8_t  APP_StepCount(void) { return STEP_N; }
uint16_t APP_StepAt(uint8_t i) { return STEPS[i < STEP_N ? i : 4]; }
bool     APP_MemoryOk(void) { return s_xf_ok; }
uint32_t APP_MemoryId(void) { return s_xf_id; }
void     APP_SetLocked(bool on) { gLocked = on; gOwn.key_lock = on; APP_SaveSoon(); }
