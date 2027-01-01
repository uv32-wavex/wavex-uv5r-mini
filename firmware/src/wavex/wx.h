/* WaveX Mini / wavexradio.com: what the parts of WaveX Mini share.
 *
 * WaveX Mini runs on Open UV-5R Mini's platform layer (src/open: drivers, stores, the core with the cable update mode),
 * used under its licence (LICENSE-open-uv5r.md); everything in src/wavex is WaveX's own. */
#ifndef WAVEX_WX_H
#define WAVEX_WX_H

#include <stdbool.h>
#include <stdint.h>

#define WX_NAME     "WaveX Mini"
#ifdef WX_TRY                            /* a second build of the same, its code moved, only to try the fast update with */
#define WX_VERSION  "1.0b"
#else
#define WX_VERSION  "1.0.7"
#endif
#define WX_TICK_MS  10u
#ifndef WX_PUBLIC
#define WX_PUBLIC   1      /* 1: the first start preselects Ham + GMRS and warns once before Full; 0: Full preselected */
#endif

/* ------------------------------------------------------------------------------------------- colours (RGB565)
 * iOS dark mode's system colours, as the WaveX DM-32 and UV-32 screens use them. The grey tiers sit higher than
 * iOS's (0.1.1): the radio's ST7735S panel crushes dark greys, so iOS's #8E8E93 / #636366 / #1C1C1E read nearly
 * black on it. */
#define RGB(r, g, b) ((uint16_t)((((r) * 31 + 127) / 255) << 11 | (((g) * 63 + 127) / 255) << 5 | (((b) * 31 + 127) / 255)))
#define C_BG     RGB(0, 0, 0)
#define C_CARD   RGB(46, 46, 50)      /* #2E2E32: cards, grouped lists (iOS #1C1C1E) */
#define C_CARD2  RGB(64, 64, 68)      /* #404044: the dock, an inner box */
#define C_SEL    RGB(86, 86, 92)      /* #56565C: the selected row */
#define C_HAIR   RGB(80, 80, 86)      /* #505056: separators */
#define C_TEXT   RGB(255, 255, 255)
#define C_WHITE  0xFFDFu              /* white on a coloured tile or pill: stays white in every theme */
#define C_DIM    RGB(184, 184, 190)   /* #B8B8BE: second text (iOS #8E8E93) */
#define C_DIM2   RGB(160, 160, 166)   /* #A0A0A6: third: hints, footers (iOS #636366) */
#define C_DIM3   RGB(112, 112, 118)   /* #707076: page dots, off switches, the LOW chip (iOS #48484A) */
#define C_BLUE   RGB(10, 132, 255)
#define C_GREEN  RGB(48, 209, 88)
#define C_RED    RGB(255, 69, 58)
#define C_ORANGE RGB(255, 159, 10)
#define C_YELLOW RGB(255, 214, 10)
#define C_TEAL   RGB(64, 200, 224)
#define C_CYAN   RGB(100, 210, 255)
#define C_PURPLE RGB(191, 90, 242)
#define C_INDIGO RGB(94, 92, 230)
#define C_PINK   RGB(255, 55, 95)
#define C_MINT   RGB(99, 230, 226)
#define C_GRAY   RGB(152, 152, 158)
#define C_NAVY   RGB(20, 50, 94)      /* the WaveX accent behind a selection */

/* ------------------------------------------------------------------------------------------- drawing (gfx.c) */
#include "wavex/assets.h"
extern void (*gGfxIdle)(void);
void gfx_init(void);
void gfx_frame(bool bt);                        /* (0.2.0) the frame's place: Bluetooth on or off (phone.c only) */
const uint16_t *gfx_pixels(void);              /* the frame, 128 x 128, high byte first */
#define GFX_TH_N 10
void gfx_theme(const uint16_t *from, const uint16_t *to, unsigned n);  /* (0.2.0) look.c only */
bool gfx_raw(bool on);                         /* colours as given, not the theme's: black on white codes, pictures; returns what it was */
void gfx_row(int y, const uint16_t *px);       /* 128 ready pixels, high byte first */
void gfx_invalidate(void);                     /* the panel shows something else: send all next time */
uint32_t gfx_present(void);                    /* send what changed to the panel */
void gfx_clip(int x, int y, int w, int h);
void gfx_clip_all(void);
void gfx_origin(int dx);                       /* every draw moved dx to the right (slides) */
uint16_t gfx_get(int x, int y);
uint16_t gfx_mix(uint16_t f, uint16_t b, unsigned a, unsigned of);   /* a of `of` parts f */
void gfx_fill(int x, int y, int w, int h, uint16_t c);
void gfx_blend(int x, int y, int w, int h, uint16_t c, unsigned a);  /* a of 15 */
void gfx_vgrad(int x, int y, int w, int h, uint16_t top, uint16_t bottom);
void gfx_hgrad(int x, int y, int w, int h, uint16_t left, uint16_t right);
void gfx_rrect(int x, int y, int w, int h, int r, uint16_t c);       /* rounded, anti-aliased, r <= 16 */
void gfx_rframe(int x, int y, int w, int h, int r, int t, uint16_t c);
void gfx_disc16(int cx, int cy, int r, uint16_t c);                  /* in 1/16 pixel */
void gfx_line16(int x0, int y0, int x1, int y1, int w, uint16_t c);
void gfx_arc16(int cx, int cy, int r, int w, int a0, int a1, uint16_t c);   /* angles 0-1023, clockwise from east */
bool gfx_icon(uint8_t id, uint8_t size, int x, int y, uint16_t c);
void gfx_tile(uint8_t id, int x, int y, int size, int glyph, uint16_t bg);
void gfx_round_tile(uint8_t id, int x, int y, int size, int glyph, uint16_t bg);
void gfx_image(const WxImage *im, int x, int y);
int  gfx_text(const WxFont *f, int x, int y, const char *s, uint16_t c);    /* y: the baseline; returns the end */
int  gfx_text_w(const WxFont *f, const char *s);
int  gfx_text_r(const WxFont *f, int right, int y, const char *s, uint16_t c);
void gfx_text_c(const WxFont *f, int cx, int y, const char *s, uint16_t c);
int  gfx_text_fit(const WxFont *f, int x, int y, int maxw, const char *s, uint16_t c);

/* ------------------------------------------------------------------------------------------- small helpers (gfx.c) */
char *wx_dec(char *b, uint32_t v, int digits);          /* zero padded when digits > 0 */
char *wx_freq(char *b, uint32_t f10);                   /* "146.52000": MHz with five decimals */
uint32_t wx_snap_entry(uint32_t f10);                   /* a typed frequency onto the 5 or 6.25 kHz grid */
uint32_t wx_snap_fine(uint32_t f10);                    /* seven digits typed: onto 6.25 kHz only within 50 Hz */
#define WX_FREQ_REC_TOP 99999999u   /* the most a stock VFO record holds, and typing reaches: 999.99999 MHz (0.1.1) */
extern const uint32_t WX_VFO_START[2], WX_VFO_START_OFS[2];   /* the VFOs' start-up frequency and offset (A, B) */
bool     wx_vfo_storable(uint32_t f10);                 /* a frequency a stock VFO record keeps: 18-999.99999 MHz */

void  wx_strcpy(char *d, const char *s, int max);
int   wx_strlen(const char *s);
char *wx_cat(char *d, const char *s);

/* ------------------------------------------------------------------------------------------- the radio (radio.c)
 * One receiver and one transmitter (the BK4819 / FD6818B), two sides A and B, as stock. */
typedef struct {
	uint32_t rx;            /* 10 Hz */
	uint32_t tx;            /* 10 Hz; 0 = receive only */
	uint16_t rx_tone, tx_tone;    /* radio/tones.h encoding; 0 = none */
	uint8_t  power;         /* 0 High, 1 Low (store/calib.h) */
	bool     narrow, am;
	uint8_t  squelch;       /* 0-9 */
} WxTune;

typedef enum { WR_RX = 0, WR_RX_OPEN, WR_TX } WrState_t;
enum { SQ_FACTORY = 0, SQ_CLASSIC = 1 };

extern uint8_t gWxSqKind;            /* SQ_FACTORY / SQ_CLASSIC */
extern uint8_t gWxVolume;            /* 0-15, the BK4819's audio gain */

void        WR_Init(void);
void        WR_Tune(const WxTune *t);      /* receive on t (also after transmit) */
void        WR_Tick(void);                 /* every 10 ms: squelch */
WrState_t   WR_State(void);
bool        WR_Open(void);                 /* the squelch is open (receiving) */
bool        WR_Carrier(void);              /* the chip hears something (for scan and dual watch), tone or not */
uint16_t    WR_Rssi(void);                 /* REG_67: (dBm + 160) x 2 */
int         WR_Dbm(void);
void        WR_Monitor(bool on);
bool        WR_MonitorOn(void);
const char *WR_TxRefusal(const WxTune *t); /* 0 = may transmit */
bool        WR_TxAllowed(uint32_t f, bool narrow);   /* the transmit plan of the TX range in use (radio.c) */
/* TX range (0.1.1, Settings > Transmit; radio.c): Ham + GMRS (the WaveX plan), Listen only (nothing), or Full (the
 * radio's own factory limits at 0xF230, still only through the VHF / UHF transmit paths, with PA calibration) */
enum { TXRANGE_HAM = 0, TXRANGE_LISTEN, TXRANGE_FULL };
#define WX_TX_RANGE_DEFAULT (WX_PUBLIC ? TXRANGE_HAM : TXRANGE_FULL)   /* the first start's screen: preselected */
void        WR_SetTxRange(uint8_t range);
void        WR_SetTxRangeChosen(bool chosen);   /* (0.1.1 review S1) false: nothing transmits ("Choose TX range") */
uint8_t     WR_TxRange(void);
void        WR_SetFactoryLimits(const uint8_t *b);   /* the 21 bytes at 0xF230 (BCD MHz pairs) */
uint8_t     WR_FactoryLimit(uint8_t i, uint32_t *lo, uint32_t *hi);   /* the i-th valid pair (10 Hz); 0 = none */
bool        WR_TxPath(uint32_t f);                   /* a transmit path there: 136-174 or 400-520 MHz */
bool        WR_TxCap(uint32_t *lo, uint32_t *hi);    /* a range cut to its transmit path; false: none */
bool        WR_TxCapPath(uint8_t c, uint32_t *lo, uint32_t *hi);   /* cut to path c (0 VHF, 1 UHF); false: not there */
void        WR_SetMic(uint8_t level);                /* Mic gain 1-5 (3: the calibration's own), for the next TX */
void        WR_TxTone(uint16_t hz);                  /* while sending: a tone instead of the microphone (0: off) */
void        WR_TxMode(WxTune *t, bool reverse, bool talkaround);   /* Tools' reverse and talkaround, before the gate */
bool        WR_TxStart(const WxTune *t);
void        WR_TxEnd(void);
void        WR_Cover(bool on);             /* (0.2.0) the station heard now isn't for the meters (radio.c) */
void        WR_Mute(bool on);              /* nothing on the speaker (scanning) */
uint16_t    WR_ChipId(void);
void        WR_DataMute(bool on);          /* TEXT: the data warble off the speaker */
void        WR_DataRx(int16_t off10, bool no_tone);   /* TEXT: the receive offset (10 Hz), the sub-audio decoder out */
uint16_t    WR_Tunes(void);                /* receive set-ups so far (TEXT sets its modem up again after each) */
uint32_t    WR_TunedRx(void);              /* the frequency the receiver is on (10 Hz) */
/* (0.1.2) the receiver's gain (radio.c): -1 the chip's AGC (as at start-up), else fixed at a step of the ladder, each
 * further down (WR_GainAtt: dB under step 0). The readings (WR_Rssi, WR_Dbm) and the squelch carry on as the signal
 * is; WR_RawRssi is the reading as measured. FOX's attenuator; the AM fix. */
void        WR_Gain(int8_t step);
uint16_t    WR_Probe(uint32_t f, int8_t gain);   /* (0.2.3) f's RSSI (0.5 dB) at that gain step; 20 ms, the receiver left there, muted */
void        WR_CssScan(void);              /* (0.2.3) the tone scan starts; then, every tick, WR_CssTake(a signal is there): */
uint16_t    WR_CssTake(bool there);        /* a fresh reading (radio/tones.h) or 0. Two alike are a tone (TV_Add) */
int8_t      WR_GainStep(void);
int8_t      WR_GainSteps(void);
uint8_t     WR_GainAtt(int8_t step);
uint16_t    WR_RawRssi(void);

/* ------------------------------------------------------------------------------------------- the app (app.c) */
typedef enum { SIDE_A = 0, SIDE_B = 1 } Side_t;
enum { MODE_VFO = 0, MODE_CH = 1 };

typedef struct {
	uint8_t  mode;          /* MODE_VFO / MODE_CH */
	uint16_t ch;            /* 0-based channel in MODE_CH */
	/* the VFO (stock VFO record, store/settings.h) */
	uint32_t freq, offset;
	int8_t   shift;
	uint16_t rx_tone, tx_tone;
	uint8_t  power, step;
	bool     narrow;
	/* what is tuned now: from the VFO or the channel */
	WxTune   t;
	char     name[13];      /* the channel's name, "" in VFO mode */
	bool     rx_only, ch_ok;
	uint32_t rxo_f;         /* (0.1.2) LISTS: the VFO frequency a receive-only preset put it on (0: none). While the VFO
	                         * is there it only receives (marine, weather, air, the ISS, CB), and hears AM if rxo_am;
	                         * moved off it, the transmit gate decides again as always (app.c side_tune) */
	bool     rxo_am;
} WxSide;

extern WxSide gSide[2];
extern uint8_t gActive;              /* the selected side */
extern uint8_t gListen;              /* the side the receiver is on now (dual watch moves it) */

bool FLASH2_Ok(void);                /* (0.2.0) the image's second part is this build's (flash2.c) */
void APP_Init(void);
void APP_Tick(void);
void APP_Retune(void);               /* the receiver to the side it should be on */
void APP_SideChanged(uint8_t s);     /* the side's VFO or channel changed: work out its tune, retune, save later */
bool        APP_ChPower(uint8_t s);        /* (0.2.8) the channel High / Low, not saved; false: it only receives */
void        APP_ChPowerDrop(uint8_t s);    /* the saved power again */
void APP_SaveSoon(void);
#define BRIGHT_75 4u
uint8_t APP_BrightPct(void);                     /* the brightness set, % */
uint8_t APP_LightStep(void);                     /* how long the light stays: 0 always, 1-4 = 5-20 s, 5 = 30 s, 6 = 1 min, 7 = 2 min */
void APP_BrightStep(int dir);                    /* 10, 25, 50, 75, 100 %, round */
/* (0.1.7) the tones of what the side is on, its channel or its VFO: read, set (a channel's is saved a moment later),
 * and saved now */
void APP_Tones(uint8_t s, uint16_t *rx, uint16_t *tx);
void APP_SetTones(uint8_t s, uint16_t rx, uint16_t tx);
void APP_ToneFlush(void);
bool APPS_OnTones(void);             /* the CTCSS or DCS page is shown */
uint8_t WR_ToneWhy(uint16_t *r0c, uint16_t *tone);
void APP_Beep(void);                 /* key feedback: the light wakes (no tone in 0.1: see app.c) */
bool APP_Transmitting(void);
uint8_t APP_TxSide(void);
uint16_t APP_Step(uint8_t s);
uint8_t APP_StepCount(void);
uint16_t APP_StepAt(uint8_t i);
bool APP_MemoryOk(void);
uint32_t APP_MemoryId(void);
void APP_SetLocked(bool on);
bool APP_LightOn(void);              /* (0.2.0) the screen's light is on now */
bool APP_PttRaw(uint8_t which);      /* the button now (0 = PTT-A on PA4, 1 = PTT-B on PA12), for the key test */
uint32_t APP_TotMs(void);
void APP_SaveNow(void);
/* data (TEXT, txtradio.c): the transmitter as PTT keys it, with the same refusals (the start-up arming, the cable, a
 * flat battery, something else sending, WR_TxRefusal); the caller drives the modem and ends it */
const char *APP_DataTxBegin(const WxTune *t);   /* 0: sending on t; else why not */
void APP_DataTxEnd(void);
bool APP_CableByte(void);                    /* APP_CableBusy after a look at the UART (GMRS data, 0.1.1) */
void APP_KeysLetGo(void);                    /* keys and PTT held now count only once let go (0.1.1) */
void APP_RangeChosen(uint8_t range);         /* the first start's TX range screen (apps.c): kept, saved (0.1.1) */
bool APP_DataTx(void);
bool APP_PttArmed(void);
bool APP_CableBusy(void);

/* settings that are ours (kept in the stock settings slot's spare bytes, store/settings.h ext) */
typedef struct {
	uint8_t ptt_mode;        /* 0: PTT-A on A, PTT-B on B (stock); 1: both on the selected side */
	uint8_t swap_ptt;        /* 1: the two PTT buttons the other way round (hardware V1.0 radios have them swapped) */
	uint8_t bright;          /* 0 = 100 %, 1 = 50, 2 = 25, 3 = 10 (as stored since 0.1), BRIGHT_75 */
	uint8_t scan_resume;     /* 0 time, 1 carrier, 2 stop */
	uint8_t key_lock;
	uint8_t slides;          /* 1: A/B and the app pages slide in (five whole-screen frames); 0 (default): at once */
	uint8_t tx_range;        /* TXRANGE_* (0.1.1; Ham + GMRS until chosen) */
	uint8_t range_set;       /* (0.1.1 review S1) 1: chosen (kept as a code and its complement); 0: the first start's screen */
	uint8_t full_ack;        /* a public build: the warning before Full was accepted (this session, or Full kept) */
	uint8_t mic;             /* (0.1.1) Mic gain 1-5, 3 = the radio's own calibration (0 in 0.1's records: 3) */
	uint8_t roger;           /* (0.1.1) a roger beep at the end of a voice transmission; Off by default */
	uint8_t tot;             /* the TX time-out, 1-40 x 15 s (ours: stock's byte 0x05 only goes to 12) */
	uint16_t fm_code;        /* the FM radio's frequency: (kHz - 64000) / 50 + 1, 0 = not set (fm.c) */
	uint8_t fm_vol;          /* 1-15 */
	uint16_t fm_preset[5];   /* FM_PRESETS, coded as fm_code, 0 = empty */
} WxOwn;
extern WxOwn gOwn;
extern bool gLocked;
extern bool gWxReverse, gWxTalkaround;   /* Tools (off at power-on): radio.c WR_TxMode, through the gate as always */

/* ------------------------------------------------------------------------------------------- the FM radio (fm.c) */
enum { FM_OFF = 0, FM_PLAY, FM_HELD, FM_TX };   /* HELD: the radio has the speaker (a signal); TX: closed for a transmission */
#define FM_PRESETS 5
void     FM_Start(void);                 /* the side key below B (a short press), or the FM app */
void     FM_Stop(void);
void     FM_Tick(void);                  /* every 10 ms: FM watch, the 3 s resume, seeking */
void     FM_TxBegin(void);               /* app.c: a transmission is about to start (its checks passed): FM closes */
void     FM_Poll(void);                  /* RDS, in the main loop */
bool     FM_On(void);
uint8_t  FM_State(void);
bool     FM_Failed(void);
uint32_t FM_Khz(void);
void     FM_Tune(uint32_t khz);
void     FM_Seek(int dir);               /* +1 up, -1 down; again: stop */
bool     FM_Seeking(void);
uint8_t  FM_Volume(void);
void     FM_SetVolume(uint8_t v);        /* 1-15 */
bool     FM_Stereo(void);
int      FM_Rssi(void);
const char *FM_Station(void);            /* the RDS station name, or 0 */
uint32_t FM_Preset(uint8_t i);           /* kHz, 0 = empty */
void     FM_SavePreset(uint8_t i);
uint32_t FM_CodeToKhz(uint16_t c);
uint16_t FM_KhzToCode(uint32_t khz);

/* ------------------------------------------------------------------------------------------- screens (ui.c, apps.c) */
typedef enum {
	SCR_MAIN, SCR_APPS, SCR_CHANNELS, SCR_SCAN, SCR_WEATHER, SCR_SMETER, SCR_LIGHT, SCR_SETTINGS, SCR_KEYTEST,
	SCR_ABOUT, SCR_SIGNAL, SCR_TOOLS, SCR_BATTERY, SCR_FM,
	SCR_TEXT, SCR_SCOPE, SCR_FINDER, SCR_RECENT, SCR_TONESCAN, SCR_EDIT, SCR_SNAKE, SCR_RANGE /* 0.1.1 */,
	SCR_SHARE, SCR_CHCHECK, SCR_DFIND, SCR_RPTCHK, SCR_RFI, SCR_TMACH, SCR_SAT, /* the newer tool apps (uniq.h) */
	SCR_GAMES, SCR_TETRIS, SCR_2048, SCR_COUNTER, SCR_LISTS, SCR_CLOCK, SCR_FOX /* 0.1.2: apps3.h */,
	SCR_ZONES /* 0.1.2: ZONES, the channel menu and editor (zui.c) */,
	SCR_SIGNALS, SCR_DTMF /* 0.1.2: sig.c */, SCR_APRS /* 0.1.3 */,
	SCR_MATCH, SCR_DOCTOR, SCR_SIMPLE, SCR_PICS, SCR_PHONE, SCR_ALERTS, SCR_WHERE, SCR_SOS /* 0.2.0: ext.h */, SCR_COUNT
} Screen_t;

void UI_Go(Screen_t s);
void UI_SideKey(uint8_t k);              /* A/B or V/M, as at home */
Screen_t UI_Now(void);
void UI_Key(uint8_t key, bool lng, bool rpt);   /* a key for the screen shown (KEY_Code_t) */
void UI_Draw(bool all);                          /* redraw what changed (all: everything) */
void UI_Note(const char *msg, uint16_t col);     /* a message in the island for 2 s */
bool UI_Backing(void);                           /* (0.2.1) a screen is opened by EXIT, not anew */
void UI_GridSet(void);                           /* (0.2.0) the app grid again from gX (look.h) */
void UI_Tick(void);                              /* every 10 ms */
void UI_Boot(void);                              /* the boot screen */
void UI_Busy(const char *title, const char *line);   /* a full screen message (programming, power-off) */
void UI_Update(uint8_t pct);             /* (0.2.7) a new WaveX is coming over the cable */
void UI_FmHeard(void);                           /* FM watch: the radio heard something, home shows it (fm.c) */

/* the entry of a frequency or channel number on the main screen */
extern char gEntry[10];
extern uint8_t gEntryN;

/* scanning (scan.c) */
void SCAN_Start(uint8_t side);
void SCAN_Stop(void);
bool SCAN_On(void);
void SCAN_Tick(void);
uint32_t SCAN_Freq(void);
bool SCAN_Paused(void);
void SCAN_Skip(void);
uint8_t  SCAN_Busy(void);                 /* (0.2.0) smart scan: how many busy ones it looks at more often (0: off) */
void SCAN_Dir(int d);

/* dual watch (scan.c) */
bool DW_On(void);
void DW_Tick(void);
void DW_Reset(void);

/* the cable programming (prog.c), the stock protocol CHIRP's UV-5R Mini driver speaks */
void PROG_Init(void);
int  PROG_Poll(void);                /* 0 nothing, 1 a session ran (read), 2 it wrote: reload */
uint32_t PROG_LastByteMs(void);      /* when a byte last came over the cable (PTT-B shares the jack's lines) */
uint32_t PROG_LastTrafficMs(void);   /* when the programming hello or a session last ran (the cable rule, 0.1.1) */
void PROG_Drain(void);               /* while transmitting: note cable bytes, drop them */

/* the battery (battery.c) */
enum { FLAT_NONE = 0, FLAT_WARN, FLAT_OFF };
#define FLAT_CV      600u            /* empty: 6.0 V or less ... */
#define FLAT_MIN_CV  400u            /* ... but not under 4.0 V (no battery there: no reading, or a bench supply) */
#define FLAT_BACK_CV 640u            /* on again from 6.4 V (the charger) */
#define FLAT_WARN_S  30u
uint8_t BATT_Tick(void);             /* every 10 ms; reads once a second: FLAT_WARN, FLAT_OFF or FLAT_NONE */
uint8_t BATT_FlatStep(uint16_t cv, bool sent);   /* the count, once a second (host-tested) */
bool    BATT_Empty(void);            /* reads empty now: nothing may be written to the flash */
uint16_t BATT_ReadNow(void);         /* one reading, centivolts */
uint8_t BATT_Percent(void);          /* 0-100, 0xFF unknown */
uint16_t BATT_CentiVolts(void);

/* TEXT on the radio (txtradio.c): the chip's modem, the link (txt.c) and the rules for data (txp.c) */
#define TXR_CALL_MAX  10
#define TXR_QUICK     8
#define TXR_QUICK_LEN 24
#define TXR_MSGS      24
typedef struct {
	char    call[TXR_CALL_MAX + 1];  /* the call sign ("" = none: no sending on the ham bands) */
	bool    receipts;                /* a receipt goes out for every text heard (default Off: it transmits by itself) */
	bool    background;              /* TEXT listens outside its app too (default Off) */
	bool    high;                    /* TEXT sends at High (default Low) */
	bool    gmrs_on;                 /* Settings > Text > GMRS send (0.1.1; Off by default: a text is not addressed to one radio yet, txp.h) */
	bool    asked;                   /* (0.2) the question about receipts, at TEXT's first opening, was answered */
	uint8_t id;                      /* this radio's TEXT ID, odd (0: not made yet) */
	int16_t learned;                 /* the receive offset that worked last (Hz) */
	bool    learned_ok;
	char    quick[TXR_QUICK][TXR_QUICK_LEN + 1];
} TxrSet;
extern TxrSet gTxr;
/* a text kept: heard, or ours with its result (0.2: as the WaveX UV-32 9.2b says them) */
enum { TXM_HEARD = 0, TXM_SENDING, TXM_DELIVERED, TXM_FAILED /* a try refused: "Not sent" */, TXM_STOPPED,
       TXM_SENT /* one try, GMRS */, TXM_NOREPLY, TXM_NOTCONF, TXM_BUSY };
typedef struct {
	char     text[51];
	uint8_t  id, st, tries, max;     /* the sender (heard) or us; TXM_*; the tries so far and at most (sent) */
	bool     mine;
	int8_t   dbm;
	uint8_t  how;                    /* heard: how it came (txt.h TXT_HOW_*: inverted, byte pairs swapped) */
	int8_t   rdbm;                   /* (0.2.0) delivered: how strongly it was heard there (0: not said) */
	uint8_t  hops;                   /* the relays it came through; ours: the relays the receipt says, or that passed it on */
	uint32_t ms;
} TxrMsg;
enum { TXR_IDLE = 0, TXR_LISTEN, TXR_RECEIVING, TXR_SENDING, TXR_ID };
void TXR_Init(void);                       /* at start-up, after the memory chip */
void TXR_Tick(void);                       /* every 10 ms (app.c) */
void TXR_App(bool open);                   /* the TEXT app: it listens while open */
const char *TXR_Send(const char *text);    /* 0: on its way; else why not */
bool TXR_Stop(void);                       /* a text still being tried: stopped */
bool TXR_Out(void);                        /* (0.2.0) a text is being tried: dual watch stays on its side */
const char *TXR_CanSend(void);             /* why nothing can be sent here now (0: it can) */
uint8_t TXR_State(void);                   /* TXR_* */
uint8_t TXR_Count(void);
const TxrMsg *TXR_At(uint8_t i);           /* 0: the oldest kept */
uint8_t TXR_Unread(void);
void TXR_Seen(void);
const TxrMsg *TXR_Banner(void);            /* a text heard outside the app in the last 6 s, or 0 */
bool TXR_Hold(void);                       /* a packet coming in, or the ID keyed: the screen waits (timing) */
const char *TXR_By(uint8_t i);             /* (0.2.0) the call sign that confirmed our latest text, "" when not said or not i */
/* the name tag at the end of a voice transmission (who.c), inside it: false: not now. Then every 10 ms until false */
bool TXR_TagBegin(uint8_t side, uint32_t talked);
bool TXR_TagTick(void);
void TXR_TagEnd(void);
bool TXR_Yields(void);                     /* what is being sent is a relay's repeat, or the closing ID on home: PTT ends it */
void TXR_Bye(void);                        /* the power switch is off: an ID owed goes out first */
void TXR_VoiceTx(void);                    /* app.c: voice is about to go out: the modem off first */
void TXR_Abort(void);                      /* app.c: a data transmission ends now (power off, flat battery) */
void TXR_SaveSoon(void);
void TXR_SaveNow(void);
uint16_t TXR_Heard(uint16_t *good, uint16_t *bad);
uint8_t TXR_Try(void);                     /* the try of the text out (1-8), 0: none */
uint32_t TXR_Freq(void);                   /* where TEXT listens and sends: the shown side's receive frequency */
uint32_t TXR_Where(void);                  /* for the emulator's tests (ui.c gUiWhere) */
uint8_t TXR_MaxChars(void);                /* (0.2) the longest text that may go out here (GMRS 25, else 50) */

/* the newer apps (apps2.c): TEXT, SCOPE, REPEATER FINDER, RECENT, TONE SCAN, the line editor, SNAKE */
void APPS2_Key(Screen_t s, uint8_t key, bool lng, bool rpt);
void APPS2_Draw(Screen_t s);
void APPS2_Open(Screen_t s);
void APPS2_Close(Screen_t s);
void APPS2_Tick(Screen_t s);
uint16_t APPS2_Every(Screen_t s);
void APPS2_Background(void);               /* every 10 ms whatever is shown (app.c): RECENT's log */
bool APPS2_HoldsRadio(void);               /* an app moves the receiver (SCOPE, FINDER, TONE SCAN): no dual watch, no TEXT */
enum { ED_TEXT = 0, ED_CALL, ED_LINE = 4 /* 0.2.0: any line, no word about TEXT */ };
void APPS2_Edit(const char *title, char *buf, uint8_t max, uint8_t kind, void (*done)(void));
enum { ED_NAME = 2, ED_POS };              /* (0.2.0) the name tag's name; a position (digits, UP a point, DOWN a space) */
void APPS2_Line(const char *s);            /* TEXT's line set (a position): the user sends it there */
uint8_t APPS2_TextView(void);              /* (0.2) TEXT's view now, for the emulator's tests (TXR_Where) */

/* the apps of 0.1.2 (apps3.c, apps3.h): true when the screen is one of theirs (and it was handled) */
bool     APPS3_Open(Screen_t s);
bool     APPS3_Close(Screen_t s);
bool     APPS3_Draw(Screen_t s);
bool     APPS3_Key(Screen_t s, uint8_t k, bool lng, bool rpt);
bool     APPS3_Tick(Screen_t s);
uint16_t APPS3_Every(Screen_t s);          /* 0: not one of theirs */
bool     APPS3_HoldsRadio(Screen_t s);     /* APPS2_HoldsRadio asks */
void     APPS3_Background(void);           /* every 10 ms whatever is shown (app.c): sounds, CLOCK's timer */

/* the signalling apps (sig.c, sig_*.c; 0.1.2). apps2.c hands them the screens it doesn't know */
bool     SIG_Owns(Screen_t s);
void     SIG_Open(Screen_t s);
void     SIG_Close(Screen_t s);
void     SIG_Draw(Screen_t s);
uint16_t SIG_Every(Screen_t s);
void     SIG_Tick(Screen_t s);
void     SIG_Key(Screen_t s, uint8_t key, bool lng, bool rpt);
bool     SIG_HoldsRadio(void);             /* one of them is shown: it has the receiver (and maybe the FSK modem) */
bool     SIG_Hold(void);                   /* a packet coming in or a timed send: the screen waits (ui.c render) */
uint32_t SIG_Where(void);                  /* for the emulator's tests (ui.c gUiWhere[1]) */

/* apps (apps.c) */
void APPS_Key(Screen_t s, uint8_t key, bool lng, bool rpt);
void APPS_Draw(Screen_t s);                      /* the screen, from scratch, into the frame */
void APPS_Open(Screen_t s);
void APPS_Close(Screen_t s);
void APPS_Tick(Screen_t s);
uint16_t APPS_Every(Screen_t s);                 /* how often it is drawn again while open, ms (0: on changes) */
void APPS_LightOff(void);
enum { AS_TXRANGE = 0, AS_BANDS, AS_CTCSS, AS_DCS, AS_KEYS, AS_RECEIPTS };
void APPS_SettingsAt(uint8_t what);              /* (0.2.0) Settings open on that row; EXIT comes back here (DOCTOR) */

/* shared screen parts (ui.c) */
void UI_StatusBar(void);
void UI_Title(const char *t);                    /* a large title under the status bar, with the WaveX line */
void UI_Hint(const char *s);                     /* grey key hints along the bottom */
bool UI_TypeVfo(WxSide *d, const char *digits, int n);   /* (0.2.4) typed digits onto the VFO, its old tones off; false: out of range */
void UI_Back(void);                              /* back where this screen was opened from */
void UI_Open(Screen_t s);                        /* open a screen from the one shown (EXIT comes back) */
void UI_Switch(int x, int y, bool on);           /* an iOS switch, 20 x 12 */
void UI_Meter(int x, int y, int w, int dbm, bool live, bool tx);   /* the segmented S-meter */
void UI_MeterSegs(int x, int y, int w, int lit, uint16_t only, bool dim);
int  UI_MeterLit(int dbm);
void UI_MeterScale(int x, int y, int w);
int  UI_SUnits(char *b, int dbm);                /* "S7", "S9+20"; returns 1 over S9 */
uint8_t UI_Bars(void);                           /* 0-4: the signal now, for the status bar */

#endif
