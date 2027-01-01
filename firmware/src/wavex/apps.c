/* WaveX Mini / wavexradio.com: the apps and the settings. Our own code.
 *
 * Lists (Settings and its pages, Tools, About) share one look, the WaveX DM-32's: a large title, a dark rounded
 * group of rows, each with a coloured icon tile, a label, a grey value or a switch, and a chevron where it opens
 * something; the selected row lighter. MENU opens, flips a switch or edits a value in place (the value turns into a
 * blue pill; UP and DOWN change it; MENU or EXIT is done). */
#include "wavex/ext.h"
#include "wavex/txp.h"
#include "wavex/look.h"
#include "wavex/ext.h"
#include "wavex/blifel.h"
#include "wavex/uniq.h"
#include "wavex/zui.h"
#include "driver/bk4819.h"
#include "driver/io.h"
#include "driver/keyboard.h"
#include "driver/system.h"
#include "radio/tones.h"
#include "store/calib.h"
#include "store/channels.h"
#include "store/settings.h"
#include "variant.h"

#define LIST_X   3
#define LIST_Y   31
#define ROW_H    17
#define ROWS     5

static int digit_of(uint8_t k)
{
	static const struct { uint8_t k, d; } M[] = {
		{ KEY_0, 0 }, { KEY_1, 1 }, { KEY_2, 2 }, { KEY_3, 3 }, { KEY_4, 4 }, { KEY_5, 5 }, { KEY_6, 6 }, { KEY_7, 7 },
		{ KEY_8, 8 }, { KEY_9, 9 },
	};
	for (unsigned i = 0; i < sizeof M / sizeof M[0]; i++)
		if (M[i].k == k)
			return M[i].d;
	return -1;
}

static void dbm_text(char *b, int dbm)
{
	int n = 0;
	if (dbm < 0) {
		b[n++] = '-';
		dbm = -dbm;
	}
	wx_dec(b + n, (uint32_t)dbm, 0);
	wx_cat(b, " dBm");
}

static void freq7(char *b, uint32_t f)         /* 146.520 */
{
	wx_freq(b, f);
	b[wx_strlen(b) - 2] = 0;
}

static void chevron(int x, int y, uint16_t c)
{
	gfx_icon(IC_CHEV, 8, x, y, c);
}

/* a scroll bar inside the right edge of a list of n rows, `top` the first one shown */
static void scrollbar(int y, int h, int n, int top, int rows)
{
	int bh, by;
	if (n <= rows)
		return;
	bh = h * rows / n;
	if (bh < 8)
		bh = 8;
	by = y + (h - bh) * top / (n - rows);
	gfx_rrect(LIST_X + 120, by + 2, 2, bh - 4, 1, C_DIM3);
}

/* ============================================================================================ the list engine */
enum { R_NAV, R_VAL, R_SW, R_INFO, R_OPEN, R_LOCKED, R_EDIT };   /* R_EDIT: MENU calls change(i, 0) (a line editor) */

typedef struct { uint8_t icon; uint16_t col; const char *label; uint8_t kind; uint8_t arg; } Row;
typedef struct Page {
	const char *title;
	const Row *rows;
	uint8_t n;
	void (*value)(uint8_t i, char *b);
	bool (*sw)(uint8_t i);
	void (*change)(uint8_t i, int dir);
	const struct Page *const *sub;            /* R_NAV rows: the page they open (by arg) */
	const char *hint;                         /* a hint of its own while a row is selected, or 0 */
	const char *(*hint_at)(uint8_t i);        /* or one for each row (0: the hint above, or the kind's) */
} Page;

static const Page *s_pg;                      /* the page shown */
static uint8_t s_sel, s_top;
static bool    s_edit;
static struct { const Page *pg; uint8_t sel, top; } s_stack[3];
static uint8_t s_depth;

static void list_open(const Page *p)
{
	s_pg = p;
	s_sel = s_top = 0;
	s_edit = false;
	s_depth = 0;
}

static void list_push(const Page *p)
{
	if (s_depth < 3) {
		s_stack[s_depth].pg = s_pg;
		s_stack[s_depth].sel = s_sel;
		s_stack[s_depth].top = s_top;
		s_depth++;
	}
	s_pg = p;
	s_sel = s_top = 0;
	s_edit = false;
}

/* (0.2.1) where Settings or Tools was when one of its rows opened another screen: EXIT there comes back to that
 * row, not to the top */
static struct { Screen_t scr; const Page *pg; uint8_t sel, top, depth; struct { const Page *pg; uint8_t sel, top; } st[3]; } s_left;

static void list_leave(void)
{
	Screen_t s = UI_Now();

	if (s != SCR_SETTINGS && s != SCR_TOOLS)
		return;
	s_left.scr = s;
	s_left.pg = s_pg;
	s_left.sel = s_sel;
	s_left.top = s_top;
	s_left.depth = s_depth;
	for (int i = 0; i < 3; i++) {
		s_left.st[i].pg = s_stack[i].pg;
		s_left.st[i].sel = s_stack[i].sel;
		s_left.st[i].top = s_stack[i].top;
	}
}

static void list_root(Screen_t s, const Page *root)
{
	list_open(root);
	if (!UI_Backing() || s_left.scr != s || !s_left.pg)
		return;
	s_pg = s_left.pg;
	s_sel = s_left.sel;
	s_top = s_left.top;
	s_depth = s_left.depth;
	for (int i = 0; i < 3; i++) {
		s_stack[i].pg = s_left.st[i].pg;
		s_stack[i].sel = s_left.st[i].sel;
		s_stack[i].top = s_left.st[i].top;
	}
}

static bool list_pop(void)
{
	if (!s_depth)
		return false;
	s_depth--;
	s_pg = s_stack[s_depth].pg;
	s_sel = s_stack[s_depth].sel;
	s_top = s_stack[s_depth].top;
	s_edit = false;
	return true;
}

static void list_draw(const char *title)
{
	const Page *p = s_pg;
	int n = p->n, rows = n < ROWS ? n : ROWS;
	int h = rows * ROW_H;
	char b[24];

	UI_Title(title ? title : p->title);
	gfx_rrect(LIST_X, LIST_Y, 122, h, 10, C_CARD);
	for (int r = 0; r < rows; r++) {
		uint8_t i = (uint8_t)(s_top + r);
		const Row *w = &p->rows[i];
		int y = LIST_Y + r * ROW_H;
		bool sel = i == s_sel;
		uint16_t lc = w->kind == R_LOCKED ? C_DIM : C_TEXT;
		int right = LIST_X + 111;

		if (sel) {
			gfx_rrect(LIST_X + 1, y + (r == 0 ? 1 : 0), 120, ROW_H - (r == 0 || r == rows - 1 ? 1 : 0), 8, C_SEL);
		} else if (r > 0 && i - 1u != s_sel)
			gfx_fill(LIST_X + 21, y, 98, 1, C_HAIR);
		gfx_tile(w->icon, LIST_X + 4, y + 2, 13, 9, w->col);
		/* the value, or a switch, then the chevron */
		if (w->kind == R_SW) {
			UI_Switch(LIST_X + 97, y + 2, p->sw(i));
			right = LIST_X + 93;
		} else {
			b[0] = 0;
			if (p->value)
				p->value(i, b);
			if (sel && s_edit)
				right = LIST_X + 119;
			else if (w->kind == R_NAV || w->kind == R_OPEN || w->kind == R_VAL || w->kind == R_EDIT)
				chevron(LIST_X + 111, y + 5, sel ? C_DIM : C_DIM2);
			else if (w->kind == R_LOCKED)
				gfx_icon(IC_LOCK, 7, LIST_X + 112, y + 5, C_DIM2);
			else
				right = LIST_X + 117;
			if (b[0]) {
				if (sel && s_edit) {
					int vw = gfx_text_w(&F_BODY, b) + 10;
					gfx_rrect(right - vw + 2, y + 2, vw, 13, 6, C_BLUE);
					gfx_text_r(&F_BODY, right - 3, y + 12, b, C_TEXT);
					right -= vw + 2;
				} else
					right = gfx_text_r(&F_BODY, right - 1, y + 12, b, sel ? C_TEXT : C_DIM) - 4;
			}
		}
		{
			int room = right - (LIST_X + 21);
			const WxFont *lf = gfx_text_w(&F_ROW, w->label) <= room ? &F_ROW : &F_BODYB;   /* as the DM-32: long labels smaller */
			gfx_text_fit(lf, LIST_X + 21, y + 12, room, w->label, lc);
		}
	}
	scrollbar(LIST_Y, h, n, s_top, ROWS);
	{
		const Row *w = &p->rows[s_sel];
		const char *own = p->hint_at ? p->hint_at(s_sel) : 0;
		const char *hint = s_edit ? WX_UP WX_DOWN "   MENU done"
		                 : own ? own
		                 : p->hint ? p->hint
		                 : w->kind == R_SW ? "MENU on / off   EXIT back"
		                 : w->kind == R_VAL ? "MENU edit   EXIT back"
		                 : w->kind == R_NAV || w->kind == R_OPEN ? "MENU open   EXIT back"
		                 : w->kind == R_EDIT ? "MENU edit   EXIT back"
		                 : "EXIT back";
		UI_Hint(hint);
	}
}

/* returns false when EXIT left the list (the screen closes) */
static bool list_key(uint8_t k)
{
	const Page *p = s_pg;
	const Row *w = &p->rows[s_sel];

	if (s_edit) {
		if (k == KEY_UP || k == KEY_DOWN)
			p->change(s_sel, k == KEY_UP ? 1 : -1);
		else if (k == KEY_MENU || k == KEY_EXIT)
			s_edit = false;
		return true;
	}
	switch (k) {
	case KEY_UP:
		s_sel = (uint8_t)(s_sel ? s_sel - 1 : p->n - 1);
		break;
	case KEY_DOWN:
		s_sel = (uint8_t)(s_sel + 1 < p->n ? s_sel + 1 : 0);
		break;
	case KEY_MENU:
		if (w->kind == R_SW)
			p->change(s_sel, 1);
		else if (w->kind == R_VAL)
			s_edit = true;
		else if (w->kind == R_NAV && p->sub)
			list_push(p->sub[w->arg]);
		else if (w->kind == R_OPEN) {
			list_leave();
			UI_Open((Screen_t)w->arg);
		}
		else if (w->kind == R_EDIT) {
			list_leave();          /* (1.0.2) the editor's EXIT comes back to this row */
			p->change(s_sel, 0);
		}
		break;
	case KEY_EXIT:
		if (!list_pop())
			return false;
		break;
	default:
		break;
	}
	if (s_sel < s_top)
		s_top = s_sel;
	if (s_sel >= s_top + ROWS)
		s_top = (uint8_t)(s_sel - ROWS + 1);
	return true;
}

/* ============================================================================================ SETTINGS */
static void steps_text(char *b, uint16_t st)
{
	wx_dec(b, st / 100u, 0);
	if (st % 100u) {
		int n = wx_strlen(b);
		b[n++] = '.';
		b[n++] = (char)('0' + st % 100u / 10u);
		if (st % 10u)
			b[n++] = (char)('0' + st % 10u);
		b[n] = 0;
	}
	wx_cat(b, "k");
}

static uint8_t sq_level(void) { return gStock.raw[SET_SQUELCH] > 9 ? 3 : gStock.raw[SET_SQUELCH]; }

/* ---- the channel page: the shown side */
enum { CH_MODE, CH_SQ, CH_SQK, CH_STEP, CH_WIDTH, CH_POWER, CH_SHIFT, CH_OFFSET, CH_CTCSS, CH_DCS, CH_N };
static const Row CH_ROWS[CH_N] = {
	{ IC_RADIO, C_BLUE, "Mode", R_VAL, 0 },      { IC_SQUELCH, C_BLUE, "Squelch", R_VAL, 0 },
	{ IC_SQUELCH, C_TEAL, "SQ type", R_VAL, 0 }, { IC_LR, C_GREEN, "Step", R_VAL, 0 },
	{ IC_WIDTH, C_TEAL, "Width", R_VAL, 0 },     { IC_BOLT, C_ORANGE, "Power", R_VAL, 0 },
	{ IC_ANTENNA, C_ORANGE, "Shift", R_VAL, 0 }, { IC_ANTENNA, C_ORANGE, "Offset", R_VAL, 0 },
	{ IC_NOTE, C_PINK, "CTCSS", R_NAV, 0 },      { IC_NOTE, C_PURPLE, "DCS", R_NAV, 1 },
};

/* ---- CTCSS and DCS (0.1.1, as the WaveX DM-32 1.2.1): each a page with On / Off, Receive and Transmit. A side has
 * one receive and one transmit tone (stock's channel record): a CTCSS tone or a DCS code, so setting one replaces the
 * other on that row. Off takes that kind off both rows; On sends 100.0 Hz (CTCSS) or D023N (DCS). */
static bool is_ct(uint16_t t) { return TONE_Kind(t) == TONE_CTCSS; }
static bool is_dc(uint16_t t) { return TONE_Kind(t) == TONE_DCS_N || TONE_Kind(t) == TONE_DCS_I; }

static uint16_t ct_step(uint16_t t, int dir)          /* Off and the 51 tones, round */
{
	int pos = 0, n = 1 + (int)TONE_CTCSS_COUNT;
	for (unsigned i = 0; i < TONE_CTCSS_COUNT && is_ct(t); i++)
		if (TONE_Ctcss[i] == t)
			pos = 1 + (int)i;
	pos = ((pos + dir) % n + n) % n;
	return pos ? TONE_Ctcss[pos - 1] : 0;
}

static uint16_t dc_step(uint16_t t, int dir)          /* Off, D023N, D023I, D025N, D025I ... round */
{
	int pos = 0, n = 1 + 2 * (int)TONE_DCS_COUNT;
	if (TONE_Kind(t) == TONE_DCS_N)
		pos = 2 * (t - 1) + 1;
	else if (TONE_Kind(t) == TONE_DCS_I)
		pos = 2 * (t - 1 - (int)TONE_DCS_COUNT) + 2;
	pos = ((pos + dir) % n + n) % n;
	if (!pos)
		return 0;
	return (uint16_t)((pos - 1) / 2 + 1 + ((pos - 1) % 2 ? (int)TONE_DCS_COUNT : 0));
}

enum { TN_ON, TN_RX, TN_TX, TN_N };
static const Row CT_ROWS[TN_N] = {
	{ IC_NOTE, C_PINK, "CTCSS", R_SW, 0 }, { IC_NOTE, C_PINK, "Receive", R_VAL, 0 }, { IC_NOTE, C_PURPLE, "Transmit", R_VAL, 0 },
};
static const Row DC_ROWS[TN_N] = {
	{ IC_NOTE, C_TEAL, "DCS", R_SW, 0 }, { IC_NOTE, C_TEAL, "Receive", R_VAL, 0 }, { IC_NOTE, C_PURPLE, "Transmit", R_VAL, 0 },
};

static void tn_value(bool dcs, uint8_t i, char *b)
{
	uint16_t rx, tx, t;
	APP_Tones(gActive, &rx, &tx);
	t = i == TN_RX ? rx : tx;
	if (i != TN_ON && (dcs ? is_dc(t) : is_ct(t)))
		TONE_Format(b, t);
	else
		wx_strcpy(b, i == TN_ON ? "" : "Off", 6);
}

static bool tn_on(bool dcs)
{
	uint16_t rx, tx;
	APP_Tones(gActive, &rx, &tx);
	return dcs ? is_dc(rx) || is_dc(tx) : is_ct(rx) || is_ct(tx);
}

static void tn_change(bool dcs, uint8_t i, int dir)
{
	uint16_t rx, tx;
	bool (*is)(uint16_t) = dcs ? is_dc : is_ct;
	uint16_t (*step)(uint16_t, int) = dcs ? dc_step : ct_step;

	APP_Tones(gActive, &rx, &tx);
	switch (i) {
	case TN_ON:
		if (tn_on(dcs)) {
			if (is(rx))
				rx = 0;
			if (is(tx))
				tx = 0;
		} else
			tx = dcs ? 1u : 1000u;                  /* D023N / 100.0 Hz sent */
		break;
	case TN_RX: rx = step(is(rx) ? rx : 0, dir); break;
	case TN_TX: tx = step(is(tx) ? tx : 0, dir); break;
	default: return;
	}
	APP_SetTones(gActive, rx, tx);
	APP_SaveSoon();
}

static void ct_value(uint8_t i, char *b) { tn_value(false, i, b); }
static void dc_value(uint8_t i, char *b) { tn_value(true, i, b); }
static bool ct_sw(uint8_t i) { (void)i; return tn_on(false); }
static bool dc_sw(uint8_t i) { (void)i; return tn_on(true); }
static void ct_change(uint8_t i, int dir) { tn_change(false, i, dir); }
static void dc_change(uint8_t i, int dir) { tn_change(true, i, dir); }
static const Page P_CTCSS = { "CTCSS", CT_ROWS, TN_N, ct_value, ct_sw, ct_change, 0, 0, 0 };
static const Page P_DCS = { "DCS", DC_ROWS, TN_N, dc_value, dc_sw, dc_change, 0, 0, 0 };
static const Page *const CH_SUB[] = { &P_CTCSS, &P_DCS };

static void ch_value(uint8_t i, char *b)
{
	const WxSide *d = &gSide[gActive];
	switch (i) {
	case CH_MODE:   wx_strcpy(b, d->mode == MODE_CH ? "Channel" : "VFO", 12); break;
	case CH_SQ:     wx_dec(b, sq_level(), 0); break;
	case CH_SQK:    wx_strcpy(b, gWxSqKind == SQ_CLASSIC ? "Classic" : "Factory", 12); break;
	case CH_STEP:   steps_text(b, APP_Step(gActive)); break;
	case CH_WIDTH:  wx_strcpy(b, d->narrow ? "Narrow" : "Wide", 12); break;
	case CH_POWER:  wx_strcpy(b, d->power ? "Low" : "High", 12); break;
	case CH_SHIFT:  wx_strcpy(b, d->shift > 0 ? "+" : d->shift < 0 ? "-" : "Off", 12); break;
	case CH_OFFSET: freq7(b, d->offset); break;
	case CH_CTCSS:
	case CH_DCS: {                                       /* the receive one if set, else the sent one, else Off */
		bool dcs = i == CH_DCS;
		uint16_t rx, tx, t;
		APP_Tones(gActive, &rx, &tx);
		t = (dcs ? is_dc(rx) : is_ct(rx)) ? rx : (dcs ? is_dc(tx) : is_ct(tx)) ? tx : 0;
		if (t)
			TONE_Format(b, t);
		else
			wx_strcpy(b, "Off", 6);
		break;
	}
	default:        b[0] = 0; break;
	}
}

static void ch_change(uint8_t i, int dir)
{
	WxSide *d = &gSide[gActive];
	int v;

	switch (i) {
	case CH_MODE:
		if (d->mode == MODE_VFO) {
			int n = CHANNEL_Filled(d->ch) ? d->ch : CHANNEL_Next(d->ch, 1);
			if (n < 0) {
				UI_Note("No channels", C_ORANGE);
				return;
			}
			d->ch = (uint16_t)n;
			d->mode = MODE_CH;
		} else
			d->mode = MODE_VFO;
		APP_SideChanged(gActive);
		break;
	case CH_SQ:
		v = sq_level() + dir;
		gStock.raw[SET_SQUELCH] = (uint8_t)(v < 0 ? 0 : v > 9 ? 9 : v);
		APP_SideChanged(0);
		APP_SideChanged(1);
		break;
	case CH_SQK:
		gWxSqKind ^= 1u;
		APP_Retune();
		break;
	case CH_STEP:
		v = d->step + dir;
		d->step = (uint8_t)(v < 0 ? APP_StepCount() - 1 : v >= APP_StepCount() ? 0 : v);
		break;
	case CH_WIDTH:  d->narrow = !d->narrow; APP_SideChanged(gActive); break;
	case CH_POWER:  d->power ^= 1u; APP_SideChanged(gActive); break;
	case CH_SHIFT:
		d->shift = (int8_t)(d->shift == 0 ? (dir > 0 ? 1 : -1) : d->shift > 0 ? (dir > 0 ? -1 : 0) : (dir > 0 ? 0 : 1));
		APP_SideChanged(gActive);
		break;
	case CH_OFFSET:
		v = (int)(d->offset / 5000u) + dir;                 /* 50 kHz a step */
		d->offset = (uint32_t)(v < 0 ? 0 : v > 1999 ? 1999 : v) * 5000u;
		APP_SideChanged(gActive);
		break;
	default: break;
	}
	APP_SaveSoon();
}

/* 0.1.7: under the CTCSS and DCS rows: where they are kept, and what the receiver makes of what it hears now (three
 * test sheets said "tones not working" with no way to see why): the last line is the chip's own flags (REG_0C) */
static void tn_live(void)
{
	int y = LIST_Y + 3 * ROW_H + 11;
	uint16_t r0c, tone;
	uint8_t w = WR_ToneWhy(&r0c, &tone);
	const char *t = w & 32u ? "Text is listening: no tones" : w & 16u ? "Monitor on: hears all"
	              : w & 64u ? "No receive tone: hears all" : !(w & 1u) ? "Nothing heard" : w & 2u ? "Right tone heard" : "Wrong tone or none";
	char b[24], f[10];

	gfx_text_c(&F_SMALL, 64, y, gSide[gActive].mode == MODE_CH ? "Saved in this channel" : "Saved in the VFO", C_DIM);
	gfx_text_c(&F_SMALLB, 64, y + 11, t, w & 0x70u ? C_ORANGE : !(w & 1u) ? C_DIM : w & 2u ? C_GREEN : C_RED);
	TONE_Format(f, tone);
	wx_strcpy(b, tone ? f : "-", sizeof b);
	wx_cat(b, w & 8u ? "  open  " : "  shut  ");
	{
		static const char H[] = "0123456789ABCDEF";
		char h[5] = { H[r0c >> 12], H[r0c >> 8 & 15u], H[r0c >> 4 & 15u], H[r0c & 15u], 0 };
		wx_cat(b, h);
	}
	gfx_text_c(&F_SMALL, 64, y + 22, b, C_DIM2);
}

/* (0.1.1 review N2) in channel mode these rows set the VFO's values (a channel keeps its own: side_tune), so say so, as
 * the DM-32 does. 0.1.7: not CTCSS and DCS: those change the channel (app.c APP_SetTones) */
static bool ch_mode(void) { return gSide[gActive].mode == MODE_CH; }
static const char *ch_hint_at(uint8_t i)
{
	return ch_mode() && (i == CH_WIDTH || i == CH_POWER) ? "Sets the VFO, not a channel" : 0;
}
static const Page P_CHANNEL = { "Channel", CH_ROWS, CH_N, ch_value, 0, ch_change, CH_SUB, 0, ch_hint_at };

/* ---- display and sound */
enum { DS_THEME, DS_HOME, DS_BACK, DS_BRIGHT, DS_LIGHT, DS_IDLE, DS_SLIDES, DS_VOL, DS_BEEP, DS_VOICE, DS_VVOL, DS_VWHAT, DS_N };   /* (Roger: Settings > Transmit, 0.1.1) */
static const Row DS_ROWS[DS_N] = {
	{ IC_GEAR, C_PURPLE, "Theme", R_VAL, 0 },       { IC_HOME, C_BLUE, "Home", R_VAL, 0 },
	{ IC_PICTURE, C_PINK, "My picture", R_VAL, 0 }, { IC_SUN, C_ORANGE, "Brightness", R_VAL, 0 },
	{ IC_MOON, C_INDIGO, "Light for", R_VAL, 0 },   { IC_MOON, C_GRAY, "Then", R_VAL, 0 },
	{ IC_LR, C_TEAL, "Slides", R_SW, 0 },
	{ IC_SPEAKER, C_BLUE, "Volume", R_VAL, 0 },
	{ IC_SPEAKER, C_GRAY, "Key beep", R_SW, 0 },
	{ IC_BUBBLE, C_GREEN, "Voice", R_VAL, 0 },      { IC_SPEAKER, C_GREEN, "Voice vol", R_VAL, 0 },   /* (0.2.0) talk.c */
	{ IC_LIST, C_GREEN, "It says", R_VAL, 0 },
};

static void ds_value(uint8_t i, char *b)
{
	static const char *const L[8] = { "Always", "5 s", "10 s", "15 s", "20 s", "30 s", "1 min", "2 min" };
	static const char *const HM[4] = { "Normal", "Tall", "Name", "Minimal" };   /* (0.2.0) look.h */
	static const char *const PB[3] = { "Off", "Start-up", "Home too" };
	switch (i) {
	case DS_THEME:  wx_strcpy(b, LOOK_Theme() < 0 ? "My own" : LOOK_TH[LOOK_Theme()].name, 12); break;
	case DS_HOME:   wx_strcpy(b, HM[gX.home_style & 3], 12); break;
	case DS_BACK:   wx_strcpy(b, PB[gX.wallpaper <= 2 ? gX.wallpaper : 0], 12); break;
	case DS_BRIGHT: wx_dec(b, APP_BrightPct(), 0); wx_cat(b, "%"); break;
	case DS_LIGHT:  wx_strcpy(b, L[APP_LightStep()], 12); break;
	case DS_IDLE:   wx_strcpy(b, gX.light_dim ? "Dim" : "Off", 12); break;
	case DS_VOL:    wx_dec(b, gWxVolume, 0); break;
	case DS_VOICE:  wx_strcpy(b, gX.talk == 0 ? "Off" : gX.talk == 1 ? "Asked" : "On", 12); break;
	case DS_VVOL:
		if (gX.talk_vol)
			wx_dec(b, gX.talk_vol, 0);
		else
			wx_strcpy(b, "Radio", 12);
		break;
	case DS_VWHAT:  wx_strcpy(b, gX.talk_what & 1u ? "Menus too" : "Channels", 12); break;
	default:        wx_strcpy(b, "Off", 12); break;
	}
}

/* Slides: A/B and the app pages slide in (0.1's look) when on. Off by default from 0.1.1: on the radio's panel every
 * frame of a slide is a whole screen sent, about 0.6 s for the five, so a switch at once is the default (ui.c). */
static bool ds_sw(uint8_t i) { return i == DS_BEEP ? gX.key_beep != 0 : gOwn.slides != 0; }

static void ds_change(uint8_t i, int dir)
{
	int v;
	switch (i) {
	case DS_THEME: LOOK_StepTheme(dir); return;  /* (0.2.0) the built-in themes and (0.2.5) the user's own, round */
	case DS_HOME:
		gX.home_style = (uint8_t)((gX.home_style + (dir > 0 ? 1 : 3)) & 3);
		EXT_SaveSoon();
		return;
	case DS_BACK:
		gX.wallpaper = (uint8_t)((gX.wallpaper + (dir > 0 ? 1 : 2)) % 3);
		LOOK_Apply();
		EXT_SaveSoon();
		return;
	case DS_VOICE:
		gX.talk = (uint8_t)((gX.talk + (dir > 0 ? 1 : 2)) % 3);
		EXT_SaveSoon();
		TALK_Say("hello wavex");
		return;
	case DS_VVOL:
		gX.talk_vol = (uint8_t)((gX.talk_vol + (dir > 0 ? 1 : 15)) & 15);
		EXT_SaveSoon();
		TALK_Say("volume");
		return;
	case DS_VWHAT:
		gX.talk_what ^= 1u;
		EXT_SaveSoon();
		return;
	case DS_SLIDES: gOwn.slides ^= 1u; break;
	case DS_BEEP:                                  /* (1.0.4) */
		gX.key_beep ^= 1u;
		EXT_SaveSoon();
		return;
	case DS_BRIGHT: APP_BrightStep(dir); break;
	case DS_LIGHT:
		v = (int)APP_LightStep() + dir;             /* (0.2.6) past stock's 20 s: its byte stays 4, ours says which */
		v = v < 0 ? 7 : v > 7 ? 0 : v;
		gStock.raw[SET_BACKLIGHT] = (uint8_t)(v > 4 ? 4 : v);
		gX.light_long = (uint8_t)(v > 4 ? v - 4 : 0);
		EXT_SaveSoon();
		break;
	case DS_IDLE:                                  /* (0.2.6) a tester: "dim after say 30 seconds but never turn off" */
		gX.light_dim ^= 1u;
		EXT_SaveSoon();
		return;
	case DS_VOL:
		v = gWxVolume + dir;
		gWxVolume = (uint8_t)(v < 0 ? 0 : v > 15 ? 15 : v);
		BK4819_SetVolume(gWxVolume);
		break;
	default: break;
	}
	APP_SaveSoon();
}

static const char *ds_hint(uint8_t i)
{
	return i == DS_VOICE ? (gX.talk == 1 ? "Give a key: Speak (Keys)" : gX.talk ? "Says each new channel" : "The radio talks")
	       : i == DS_VWHAT ? "What it says by itself"
	       : i == DS_BEEP ? "Only you hear it"
	       : i == DS_IDLE ? (!APP_LightStep() ? "The light is always on" : gX.light_dim ? "Dims, stays on" : "Dims, then goes off") : 0;
}

static const Page P_DISPLAY = { "Display & sound", DS_ROWS, DS_N, ds_value, ds_sw, ds_change, 0, 0, ds_hint };

/* ---- keys */
/* (0.2.0) the keys' jobs (keys.c): PTT B's too: another job than sending, and it never transmits */
enum { K_PTTA, K_PTTB, K_SWAP, K_MODE, K_LOCK, K_SIDE, K_SIDEH, K_LAMP, K_LAMPH, K_STAR, K_STARH, K_HASH, K_HASHH, K_N };
static const Row K_ROWS[K_N] = {
	{ IC_RADIO, C_BLUE, "PTT A", R_INFO, 0 },     { IC_RADIO, C_TEAL, "PTT B", R_VAL, 0 },
	{ IC_LR, C_ORANGE, "Swap PTT", R_SW, 0 },     { IC_RADIO, C_PURPLE, "PTT", R_VAL, 0 },
	{ IC_LOCK, C_ORANGE, "Key lock", R_SW, 0 },
	{ IC_KEYPAD, C_GREEN, WX_MENU3, R_VAL, 0 },           { IC_KEYPAD, C_GREEN, WX_MENU3 " held", R_VAL, 0 },
	{ IC_LIGHT, C_ORANGE, "Light", R_VAL, 0 },            { IC_LIGHT, C_ORANGE, "Held", R_VAL, 0 },
	{ IC_KEYPAD, C_BLUE, "*", R_VAL, 0 },                 { IC_KEYPAD, C_BLUE, "* held", R_VAL, 0 },
	{ IC_KEYPAD, C_BLUE, "#", R_VAL, 0 },                 { IC_KEYPAD, C_BLUE, "# held", R_VAL, 0 },
};

static uint8_t k_fn(uint8_t i) { return i == K_PTTB ? KEYF_PTTB : (uint8_t)(KEYF_SIDE + i - K_SIDE); }

static void k_value(uint8_t i, char *b)
{
	if (i >= K_SIDE || i == K_PTTB) {
		wx_strcpy(b, KEYS_Name(k_fn(i)), 14);
		return;
	}
	switch (i) {
	case K_PTTA:
		if (gOwn.ptt_mode)
			wx_strcpy(b, "Shown side", 12);
		else
			wx_strcpy(b, KEYS_Fn(KEYF_PTTB) != KF_DEFAULT || !gOwn.swap_ptt ? "Side A" : "Side B", 12);
		break;
	case K_MODE: wx_strcpy(b, gOwn.ptt_mode ? "Shown side" : "Each side", 12); break;
	default:     b[0] = 0; break;
	}
}

static bool k_sw(uint8_t i) { return i == K_SWAP ? gOwn.swap_ptt : gLocked; }

static void k_change(uint8_t i, int dir)
{
	if (i >= K_SIDE || i == K_PTTB) {
		KEYS_Step(k_fn(i), dir);
		return;
	}
	if (i == K_SWAP)
		gOwn.swap_ptt ^= 1u;
	else if (i == K_MODE)
		gOwn.ptt_mode ^= 1u;
	else if (i == K_LOCK) {
		APP_SetLocked(!gLocked);
		if (gLocked)
			UI_Note("Locked: hold *", C_ORANGE);
	}
	APP_SaveSoon();
}

static const char *k_hint(uint8_t i)
{
	return i == K_PTTB && KEYS_Fn(KEYF_PTTB) != KF_DEFAULT ? "PTT B never sends now" 
	       : i == K_LAMP ? "The flashlight key, pressed" : i == K_LAMPH ? "The flashlight key, held"
	       : i == K_SIDE ? "The side key, pressed" : i == K_SIDEH ? "The side key, held" : i >= K_STAR ? "On the home screen"
	       : i == K_LOCK ? "* held always unlocks" : 0;
}
static const Page P_KEYS = { "Keys", K_ROWS, K_N, k_value, k_sw, k_change, 0, 0, k_hint };

/* ---- scan */
enum { SC_RESUME, SC_SMART, SC_LIST, SC_DUAL, SC_N };
static const Row SC_ROWS[SC_N] = {
	{ IC_PLAY, C_RED, "Resume", R_VAL, 0 }, { IC_SCAN, C_GREEN, "Smart scan", R_SW, 0 }, { IC_LIST, C_ORANGE, "Scan list", R_INFO, 0 },
	{ IC_LR, C_TEAL, "Dual watch", R_SW, 0 },
};

static bool any_flagged(void)
{
	Channel_t c;
	int first = CHANNEL_Next(-1, 1), n = first;
	while (n >= 0) {
		if (CHANNEL_Load((uint16_t)n, &c) && c.scan)
			return true;
		n = CHANNEL_Next(n, 1);
		if (n <= first)
			break;
	}
	return false;
}

static void sc_value(uint8_t i, char *b)
{
	static const char *const R[3] = { "Time", "Carrier", "Stop" };
	if (i == SC_RESUME)
		wx_strcpy(b, R[gOwn.scan_resume <= 2 ? gOwn.scan_resume : 1], 12);
	else if (i == SC_LIST)
		wx_strcpy(b, any_flagged() ? "Marked" : "All", 12);
	else
		b[0] = 0;
}

static bool dual_on(uint8_t i) { (void)i; return gStock.raw[SET_DUAL_WATCH] != 0; }

static void dual_flip(void)
{
	gStock.raw[SET_DUAL_WATCH] = gStock.raw[SET_DUAL_WATCH] ? 0 : 1;
	DW_Reset();
	APP_SaveSoon();
}

static void sc_change(uint8_t i, int dir)
{
	if (i == SC_RESUME) {
		gOwn.scan_resume = (uint8_t)((gOwn.scan_resume + (dir > 0 ? 1 : 2)) % 3u);
		APP_SaveSoon();
	} else if (i == SC_SMART) {
		gX.smart_scan ^= 1u;                     /* (0.2.0) busy channels looked at more often (smart.h) */
		EXT_SaveSoon();
	} else if (i == SC_DUAL)
		dual_flip();
}

static bool sc_sw(uint8_t i) { return i == SC_SMART ? gX.smart_scan != 0 : dual_on(i); }
static const char *sc_hint(uint8_t i) { return i == SC_SMART ? "Busy channels more often" : 0; }

static const Page P_SCAN = { "Scan", SC_ROWS, SC_N, sc_value, sc_sw, sc_change, 0, 0, sc_hint };

/* ---- the transmit plan of the TX range in use, to read (radio.c WR_TxAllowed decides). In Full: each factory pair cut
 * to each transmit path it reaches, one row a piece (0.1.1, the review's S2 and its display nit: a single pair of
 * 18-1300 MHz is two rows, VHF 136-174 and UHF 400-520), and a pair that reaches none as read, "No path" */
#define BD_MAX 8
static Row BD_ROWS[BD_MAX] = {
	{ IC_PIN, C_BLUE, "2 m", R_INFO, 0 }, { IC_PIN, C_TEAL, "70 cm", R_INFO, 0 },
	{ IC_PIN, C_GREEN, "GMRS", R_INFO, 0 }, { IC_PIN, C_ORANGE, "Rpt in", R_INFO, 0 },
};
static uint32_t s_bd_lo[BD_MAX], s_bd_hi[BD_MAX];
static uint8_t  s_bd_n;                 /* Full's rows (0: the Ham + GMRS plan's four) */

static void bd_row(uint8_t i, const char *label, uint16_t col)
{
	BD_ROWS[i].icon = IC_PIN;
	BD_ROWS[i].kind = R_INFO;
	BD_ROWS[i].arg = 0;
	BD_ROWS[i].col = col;
	BD_ROWS[i].label = label;
}

static void bd_fill(void)               /* the rows for the range in use (drawn from tx_value, before this opens) */
{
	static const char *const HAM[4] = { "2 m", "70 cm", "GMRS", "Rpt in" };
	uint32_t lo, hi;
	for (uint8_t i = 0; i < 4; i++)
		bd_row(i, HAM[i], i == 0 ? C_BLUE : i == 1 ? C_TEAL : i == 2 ? C_GREEN : C_ORANGE);
	s_bd_n = 0;
	if (WR_TxRange() != TXRANGE_FULL)
		return;
	for (uint8_t i = 0; i < 4 && WR_FactoryLimit(i, &lo, &hi); i++) {
		bool any = false;
		for (uint8_t c = 0; c < 2 && s_bd_n < BD_MAX; c++) {
			uint32_t a = lo, z = hi;
			if (WR_TxCapPath(c, &a, &z)) {
				s_bd_lo[s_bd_n] = a;
				s_bd_hi[s_bd_n] = z;
				bd_row(s_bd_n++, c ? "UHF" : "VHF", c ? C_TEAL : C_BLUE);
				any = true;
			}
		}
		if (!any && s_bd_n < BD_MAX) {
			s_bd_lo[s_bd_n] = lo;
			s_bd_hi[s_bd_n] = hi;
			bd_row(s_bd_n++, "No path", C_GRAY);
		}
	}
}

static uint8_t bd_n(void)
{
	if (WR_TxRange() == TXRANGE_LISTEN)
		return 1;
	return s_bd_n ? s_bd_n : 4;
}

static void bd_value(uint8_t i, char *b)
{
	static const char *const V[4] = { "144-148", "430-450", "462.550-.725", "467.550-.725" };
	if (WR_TxRange() == TXRANGE_LISTEN) {
		wx_strcpy(b, "Nothing", 14);
	} else if (s_bd_n && i < s_bd_n) {
		wx_dec(b, s_bd_lo[i] / 100000u, 0);
		wx_cat(b, "-");
		wx_dec(b + wx_strlen(b), s_bd_hi[i] / 100000u, 0);
	} else
		wx_strcpy(b, V[i & 3], 14);
}

static Page P_BANDS = { "TX bands", BD_ROWS, 4, bd_value, 0, 0, 0, "Only these send   EXIT back", 0 };

/* ---- transmit */
enum { TX_RANGE, TX_TOT, TX_BCL, TX_POWER, TX_MIC, TX_ROGER, TX_BANDS, TX_REV, TX_TA, TX_N };
static const Row TX_ROWS[TX_N] = {
	{ IC_ANTENNA, C_RED, "TX range", R_VAL, 0 },
	{ IC_TIMER, C_ORANGE, "Time-out", R_VAL, 0 }, { IC_BUSY, C_RED, "Busy lock", R_SW, 0 },
	{ IC_BOLT, C_ORANGE, "Power", R_VAL, 0 },     { IC_PHONES, C_BLUE, "Mic gain", R_VAL, 0 },
	{ IC_BUBBLE, C_GREEN, "Roger", R_SW, 0 },
	{ IC_PIN, C_GREEN, "TX bands", R_NAV, 0 },
	{ IC_UD, C_ORANGE, "Reverse", R_SW, 0 },      { IC_LR, C_GREEN, "Talkaround", R_SW, 0 },
};

static const char *range_name(uint8_t r)
{
	return r == TXRANGE_FULL ? "Full" : r == TXRANGE_LISTEN ? "Listen only" : "Ham+GMRS";
}

static void tx_value(uint8_t i, char *b)
{
	if (i == TX_RANGE) {
		wx_strcpy(b, range_name(gOwn.tx_range), 14);
		bd_fill();
		P_BANDS.n = bd_n();
	} else if (i == TX_TOT) {
		uint32_t v = APP_TotMs() / 1000u;
		int n;
		wx_dec(b, v / 60u, 0);
		n = wx_strlen(b);
		b[n] = ':';
		b[n + 1] = (char)('0' + v % 60u / 10u);
		b[n + 2] = (char)('0' + v % 10u);
		b[n + 3] = 0;
	} else if (i == TX_POWER)
		wx_strcpy(b, gSide[gActive].power ? "Low" : "High", 12);
	else if (i == TX_MIC) {
		wx_dec(b, gOwn.mic, 0);
		if (gOwn.mic == 3u)
			wx_cat(b, " (own)");
	}
	else
		b[0] = 0;
}

static bool tx_sw(uint8_t i)
{
	return i == TX_BCL ? gStock.raw[SET_BCL] != 0 : i == TX_ROGER ? gOwn.roger != 0 : i == TX_REV ? gWxReverse : gWxTalkaround;
}

static void retune_both(void)
{
	APP_SideChanged(0);
	APP_SideChanged(1);
}

/* TX range (0.1.1): Ham + GMRS, Listen only, Full. A public build (WX_PUBLIC) warns once before Full: the first
 * time Full comes up it stays where it was and says so; Full again within 8 s takes it, and is remembered. */
static uint32_t s_full_ask;

static void range_step(int dir)
{
	static const uint8_t ORDER[3] = { TXRANGE_HAM, TXRANGE_LISTEN, TXRANGE_FULL };
	int k = 0;
	uint8_t want;
	while (k < 3 && ORDER[k] != gOwn.tx_range)
		k++;
	want = ORDER[(k + (dir > 0 ? 1 : 2)) % 3];
	if (WX_PUBLIC && want == TXRANGE_FULL && !gOwn.full_ack) {
		if (!s_full_ask || SYSTEM_Ms() - s_full_ask > 8000u) {
			s_full_ask = SYSTEM_Ms() | 1u;
			UI_Note("Full: your licence. Again", C_ORANGE);
			return;
		}
		gOwn.full_ack = 1;
	}
	if (!gOwn.range_set)
		APP_RangeChosen(want);          /* chosen here: it counts, as on the first start's screen */
	else {
		gOwn.tx_range = want;
		WR_SetTxRange(want);
	}
	bd_fill();
	P_BANDS.n = bd_n();
	APP_SaveSoon();
}

static void tx_change(uint8_t i, int dir)
{
	int v;
	switch (i) {
	case TX_RANGE:
		range_step(dir);
		break;
	case TX_TOT:
		v = gOwn.tot + dir;                          /* ours, 15 s steps (stock's byte is kept 0-12 by app.c) */
		gOwn.tot = (uint8_t)(v < 1 ? 1 : v > 40 ? 40 : v);
		APP_SaveSoon();
		break;
	case TX_BCL:   gStock.raw[SET_BCL] = gStock.raw[SET_BCL] ? 0 : 1; APP_SaveSoon(); break;
	case TX_POWER: gSide[gActive].power ^= 1u; APP_SideChanged(gActive); break;
	case TX_ROGER: gOwn.roger ^= 1u; APP_SaveSoon(); break;   /* (0.1.1) off by default: it sends a tone */
	case TX_MIC:
		v = gOwn.mic + dir;
		gOwn.mic = (uint8_t)(v < 1 ? 1 : v > 5 ? 5 : v);
		WR_SetMic(gOwn.mic);
		APP_SaveSoon();
		break;
	case TX_REV:   gWxReverse = !gWxReverse; if (gWxReverse) gWxTalkaround = false; retune_both(); break;
	case TX_TA:    gWxTalkaround = !gWxTalkaround; if (gWxTalkaround) gWxReverse = false; retune_both(); break;
	default: break;
	}
}

static const Page *const TX_SUB[] = { &P_BANDS };
static const char *tx_hint(uint8_t i) { return i == TX_ROGER ? "They hear it, you don't" : 0; }   /* 0.2.2 */
static const Page P_TX = { "Transmit", TX_ROWS, TX_N, tx_value, tx_sw, tx_change, TX_SUB, 0, tx_hint };

/* ---- Text (TEXT, txtradio.c) */
enum { MS_CALL, MS_RCPT, MS_BG, MS_POWER, MS_GMRS, MS_MORSE, MS_TAG, MS_RELAY, MS_QUICK, MS_ID, MS_OFFSET, MS_HEARD, MS_N };
static const Row MS_ROWS[MS_N] = {
	{ IC_ANTENNA, C_BLUE, "Call sign", R_EDIT, 0 },  { IC_CHECK, C_GREEN, "Receipts", R_SW, 0 },
	{ IC_BUBBLE, C_TEAL, "Background", R_SW, 0 },    { IC_BOLT, C_ORANGE, "TX power", R_VAL, 0 },
	{ IC_ANTENNA, C_GREEN, "GMRS send", R_SW, 0 },
	{ IC_NOTE, C_ORANGE, "Morse ID", R_VAL, 0 },     { IC_ANTENNA, C_TEAL, "Name tag", R_NAV, 1 },   /* 0.2.0 */
	{ IC_ANTENNA, C_PINK, "Relay", R_NAV, 2 },
	{ IC_LIST, C_PURPLE, "Quick texts", R_NAV, 0 }, { IC_INFO, C_GRAY, "Radio ID", R_INFO, 0 },
	{ IC_WIDTH, C_INDIGO, "RX offset", R_INFO, 0 },  { IC_SIGNAL, C_TEAL, "Heard", R_INFO, 0 },
};

static void ms_value(uint8_t i, char *b)
{
	uint16_t good, bad;
	b[0] = 0;
	switch (i) {
	case MS_CALL:  wx_strcpy(b, gTxr.call[0] ? gTxr.call : "Not set", 12); break;
	case MS_POWER: wx_strcpy(b, gTxr.high ? "High" : "Low", 8); break;
	case MS_MORSE:
		wx_dec(b, gX.id_quiet ? gX.id_quiet : TXP_QUIET_MIN, 0);
		wx_cat(b, " min");
		break;
	case MS_TAG:   wx_strcpy(b, gX.tag_on ? "On" : "Off", 8); break;
	case MS_RELAY: wx_strcpy(b, RELAY_On() ? "On" : "Off", 8); break;
	case MS_ID:
		b[0] = "0123456789ABCDEF"[gTxr.id >> 4];
		b[1] = "0123456789ABCDEF"[gTxr.id & 15u];
		b[2] = 0;
		break;
	case MS_OFFSET: {
		int v = gTxr.learned;
		int n = 0;
		if (v < 0) {
			b[n++] = '-';
			v = -v;
		}
		wx_dec(b + n, (uint32_t)v, 0);
		wx_cat(b, " Hz");
		break;
	}
	case MS_HEARD:
		TXR_Heard(&good, &bad);
		wx_dec(b, good, 0);
		wx_cat(b, " ok ");
		wx_dec(b + wx_strlen(b), bad, 0);
		wx_cat(b, " bad");
		break;
	default: break;
	}
}

static bool ms_sw(uint8_t i)
{
	return i == MS_RCPT ? gTxr.receipts : i == MS_GMRS ? gTxr.gmrs_on : gTxr.background;
}

static void ms_call_done(void) { TXR_SaveSoon(); }

static void ms_change(uint8_t i, int dir)
{
	int v;
	switch (i) {
	case MS_CALL:  APPS2_Edit("Call sign", gTxr.call, TXR_CALL_MAX, ED_CALL, ms_call_done); return;
	case MS_RCPT:  gTxr.receipts = !gTxr.receipts; break;
	case MS_BG:    gTxr.background = !gTxr.background; break;
	case MS_GMRS:  gTxr.gmrs_on = !gTxr.gmrs_on; break;     /* (0.1.1, Off by default) the limited GMRS send, txp.h */
	case MS_POWER: gTxr.high = !gTxr.high; break;
	case MS_MORSE:                                           /* (0.2.0) how long a chat is quiet before its closing ID */
		v = (gX.id_quiet ? gX.id_quiet : (int)TXP_QUIET_MIN) + dir;
		gX.id_quiet = (uint8_t)(v < 1 ? 1 : v > 8 ? 8 : v);
		EXT_SaveSoon();
		return;
	default: return;
	}
	TXR_SaveSoon();
}

static const char *ms_hint(uint8_t i)
{
	switch (i) {
	case MS_CALL:   return "Needed on the ham bands";
	case MS_RCPT:   return gTxr.receipts ? "They see it came, how strong" : "Off: they see: no receipt";
	case MS_BG:     return "TEXT listens outside its app";
	case MS_GMRS:   return gTxr.gmrs_on ? "462 MHz: 1 s, one in 30 s" : "Texts go to all: your call";   /* (0.1.1) */
	case MS_MORSE:  return "After a chat this long quiet";
	case MS_TAG:    return "Your name after you talk";
	case MS_RELAY:  return "Passes texts along from here";
	case MS_OFFSET: return "The receive offset that worked";
	case MS_HEARD:  return "Packets heard since power-on";
	default:        return 0;
	}
}

/* the quick texts (as the WaveX DM-32 calls them): each one a row, edited in the line editor */
static const Row QR_ROWS[TXR_QUICK] = {
	{ IC_BUBBLE, C_GREEN, gTxr.quick[0], R_EDIT, 0 }, { IC_BUBBLE, C_GREEN, gTxr.quick[1], R_EDIT, 1 },
	{ IC_BUBBLE, C_GREEN, gTxr.quick[2], R_EDIT, 2 }, { IC_BUBBLE, C_GREEN, gTxr.quick[3], R_EDIT, 3 },
	{ IC_BUBBLE, C_GREEN, gTxr.quick[4], R_EDIT, 4 }, { IC_BUBBLE, C_GREEN, gTxr.quick[5], R_EDIT, 5 },
	{ IC_BUBBLE, C_GREEN, gTxr.quick[6], R_EDIT, 6 }, { IC_BUBBLE, C_GREEN, gTxr.quick[7], R_EDIT, 7 },
};

static void qr_value(uint8_t i, char *b) { wx_strcpy(b, gTxr.quick[i][0] ? "" : "Empty", 8); }

static void qr_change(uint8_t i, int dir)
{
	(void)dir;
	APPS2_Edit("Quick text", gTxr.quick[i], TXR_QUICK_LEN, ED_TEXT, ms_call_done);
}

static const Page P_QUICK = { "Quick texts", QR_ROWS, TXR_QUICK, qr_value, 0, qr_change, 0, 0, 0 };

/* ---- (0.2.0) the name tag (who.c) */
enum { NT_ON, NT_NAME, NT_CALL, NT_SHOW, NT_N };
static const Row NT_ROWS[NT_N] = {
	{ IC_ANTENNA, C_TEAL, "Send mine", R_SW, 0 }, { IC_INFO, C_BLUE, "Name", R_EDIT, 0 },
	{ IC_ANTENNA, C_BLUE, "Call sign", R_EDIT, 0 }, { IC_BUBBLE, C_GREEN, "Show names", R_SW, 0 },
};
static char s_nt[sizeof gX.tag_name + 1];

static void nt_value(uint8_t i, char *b)
{
	b[0] = 0;
	if (i == NT_NAME)
		wx_strcpy(b, gX.tag_name[0] ? "Set" : "None", 8);     /* (the hint shows it: ten letters don't fit here) */
	else if (i == NT_CALL)
		wx_strcpy(b, gTxr.call[0] ? gTxr.call : "Not set", 12);
}

static bool nt_sw(uint8_t i) { return i == NT_ON ? gX.tag_on != 0 : !gX.tag_show_off; }

static void nt_done(void)
{
	for (unsigned i = 0, end = 0; i < sizeof gX.tag_name; i++) {
		end |= !s_nt[i];
		gX.tag_name[i] = end ? 0 : s_nt[i];
	}
	EXT_SaveSoon();
}

static void nt_change(uint8_t i, int dir)
{
	(void)dir;
	switch (i) {
	case NT_NAME:
		wx_strcpy(s_nt, gX.tag_name, sizeof s_nt);
		APPS2_Edit("My name", s_nt, sizeof gX.tag_name, ED_NAME, nt_done);
		return;
	case NT_CALL:
		APPS2_Edit("Call sign", gTxr.call, TXR_CALL_MAX, ED_CALL, ms_call_done);
		return;
	case NT_ON:
		if (!gX.tag_on && !TXP_CallOk(gTxr.call)) {
			UI_Note("Set your call sign", C_ORANGE);
			return;
		}
		gX.tag_on ^= 1u;
		break;
	default:
		gX.tag_show_off ^= 1u;
		break;
	}
	EXT_SaveSoon();
}

static const char *nt_hint(uint8_t i)
{
	static char b[32];

	switch (i) {
	case NT_ON:   return gX.tag_on ? "Ham simplex: 1 s after talking" : "Others may hear a 1 s buzz";
	case NT_NAME:
		if (!gX.tag_name[0])
			return "Sent with your call sign";
		wx_strcpy(b, gX.tag_name, sizeof gX.tag_name + 1);
		wx_cat(b, " ");
		wx_cat(b, gTxr.call);
		return b;
	case NT_SHOW: return gX.tag_on ? "Shows who just talked" : "Works with Send mine on";
	default:      return "Needed for the name tag";
	}
}

static const Page P_TAG = { "Name tag", NT_ROWS, NT_N, nt_value, nt_sw, nt_change, 0, 0, nt_hint };

/* ---- (0.2.0) the relay (relay.c) */
enum { RL_ON, RL_NOW, RL_TEXTS, RL_RCPT, RL_LEFT, RL_N };
static const Row RL_ROWS[RL_N] = {
	{ IC_ANTENNA, C_PINK, "Relay", R_SW, 0 },          { IC_SIGNAL, C_GREEN, "Now", R_INFO, 0 },
	{ IC_BUBBLE, C_GREEN, "Passed on", R_INFO, 0 },    { IC_CHECK, C_GREEN, "Receipts", R_INFO, 0 },
	{ IC_INFO, C_ORANGE, "Left out", R_INFO, 0 },
};

static void rl_value(uint8_t i, char *b)
{
	b[0] = 0;
	if (i == RL_NOW)
		wx_strcpy(b, RELAY_Now(), 20);
	else if (i != RL_ON)
		wx_dec(b, RELAY_Count((uint8_t)(i - RL_TEXTS)), 0);
}

static bool rl_sw(uint8_t i) { (void)i; return RELAY_On(); }

static void rl_change(uint8_t i, int dir)
{
	const char *why = RELAY_Set(!RELAY_On());

	(void)i;
	(void)dir;
	if (why)
		UI_Note(why, C_ORANGE);
}

static const char *rl_hint(uint8_t i)
{
	const char *why = TXR_CanSend();

	switch (i) {
	case RL_ON:    return RELAY_On() ? "Off at each power-on" : "Repeats each text once";
	case RL_NOW:   return RELAY_On() && why ? why : "On the side shown on home";
	case RL_TEXTS: return "At most 6 a minute";
	case RL_RCPT:  return "Brought back to the sender";
	default:       return RELAY_Why() ? RELAY_Why() : "Texts it didn't repeat";
	}
}

static const Page P_RELAY = { "Relay", RL_ROWS, RL_N, rl_value, rl_sw, rl_change, 0, 0, rl_hint };
static const Page *const MS_SUB[] = { &P_QUICK, &P_TAG, &P_RELAY };
static const Page P_MSG = { "Text", MS_ROWS, MS_N, ms_value, ms_sw, ms_change, MS_SUB, 0, ms_hint };

/* ---- the root */
enum { RT_CHANNEL, RT_DISPLAY, RT_KEYS, RT_SCAN, RT_DUAL, RT_TX, RT_MSG, RT_SIMPLE, RT_BATT, RT_ABOUT, RT_N };
static const Row RT_ROWS[RT_N] = {
	{ IC_RADIO, C_BLUE, "Channel", R_NAV, 0 },          { IC_SUN, C_ORANGE, "Display & sound", R_NAV, 1 },
	{ IC_KEYPAD, C_PURPLE, "Keys", R_NAV, 2 },           { IC_SEARCH, C_RED, "Scan", R_NAV, 3 },
	{ IC_LR, C_TEAL, "Dual watch", R_SW, 0 },            { IC_ANTENNA, C_PINK, "Transmit", R_NAV, 4 },
	{ IC_BUBBLE, C_GREEN, "Text", R_NAV, 5 },            { IC_SIMPLE, C_GREEN, "Simple mode", R_OPEN, SCR_SIMPLE },
	{ IC_BATTERY, C_GREEN, "Battery", R_OPEN, SCR_BATTERY }, { IC_INFO, C_GRAY, "About", R_OPEN, SCR_ABOUT },
};
static const Page *const RT_SUB[] = { &P_CHANNEL, &P_DISPLAY, &P_KEYS, &P_SCAN, &P_TX, &P_MSG };

static void rt_value(uint8_t i, char *b)
{
	b[0] = 0;
	if (i == RT_CHANNEL)
		wx_strcpy(b, gActive ? "Side B" : "Side A", 12);
	else if (i == RT_MSG && TXR_Unread()) {
		wx_dec(b, TXR_Unread(), 0);
		wx_cat(b, " new");
	}
	else if (i == RT_BATT && BATT_Percent() != 0xFF) {
		wx_dec(b, BATT_Percent(), 0);
		wx_cat(b, "%");
	}
}

static void rt_change(uint8_t i, int dir)
{
	(void)dir;
	if (i == RT_DUAL)
		dual_flip();
}

static const Page P_ROOT = { "Settings", RT_ROWS, RT_N, rt_value, dual_on, rt_change, RT_SUB, 0, 0 };

/* ============================================================================================ TOOLS */
/* 0.1.5 (0.1.4 sheet: "some of the apps should be in an app folder, tools like the light, battery, DTMF,
 * decode, Rpt check"): Tools is that folder; those apps left the home pages */
/* 0.1.6: Clock, Counter, Ch check, Time machine and Share joined it (0.1.5 notes) */
enum { TL_LIGHT, TL_CLOCK, TL_COUNTER, TL_CHCHECK, TL_BATT0, TL_DTMF, TL_DEC, TL_RPT, TL_TMACH, TL_SHARE, TL_KEYS,
       TL_REV, TL_TA, TL_TONE, TL_SMETER, TL_SIGNAL, TL_SOS, TL_N };
static const Row TL_ROWS[TL_N] = {
	{ IC_LIGHT, C_ORANGE, "Flashlight", R_OPEN, SCR_LIGHT }, { IC_TIMER, C_ORANGE, "Clock", R_OPEN, SCR_CLOCK },
	{ IC_COUNTER, C_TEAL, "Counter", R_OPEN, SCR_COUNTER },  { IC_CHCHECK, C_GREEN, "Ch check", R_OPEN, SCR_CHCHECK },
	{ IC_BATTERY, C_GREEN, "Battery", R_OPEN, SCR_BATTERY },
	{ IC_DTMF, C_TEAL, "DTMF", R_OPEN, SCR_DTMF },           { IC_SIGNALS, C_BLUE, "Decoder", R_OPEN, SCR_SIGNALS },
	{ IC_RPTCHK, C_BLUE, "Rpt check", R_OPEN, SCR_RPTCHK },  { IC_TMACH, C_PURPLE, "Time machine", R_OPEN, SCR_TMACH },
	{ IC_SHARE, C_INDIGO, "Share", R_OPEN, SCR_SHARE },      { IC_KEYPAD, C_PURPLE, "Key test", R_OPEN, SCR_KEYTEST },
	{ IC_UD, C_ORANGE, "Reverse", R_SW, 0 },                 { IC_LR, C_GREEN, "Talkaround", R_SW, 0 },
	{ IC_WAVE, C_MINT, "Tone scan", R_OPEN, SCR_TONESCAN },
	{ IC_GAUGE, C_PINK, "S-meter", R_OPEN, SCR_SMETER },     { IC_WAVE, C_TEAL, "Signal graph", R_OPEN, SCR_SIGNAL },
	{ IC_SOS, C_RED, "SOS card", R_OPEN, SCR_SOS },
};

static bool tl_sw(uint8_t i) { return i == TL_REV ? gWxReverse : gWxTalkaround; }

static void tl_change(uint8_t i, int dir)
{
	(void)dir;
	tx_change(i == TL_REV ? TX_REV : TX_TA, 1);
}

static const Page P_TOOLS = { "Tools", TL_ROWS, TL_N, 0, tl_sw, tl_change, 0, 0, 0 };

/* (0.2.0) DOCTOR: Settings on the row a finding is about; EXIT there goes back to it */
void APPS_SettingsAt(uint8_t what)
{
	static const struct { const Page *p; uint8_t sel; } AT[] = {
		[AS_TXRANGE] = { &P_TX, TX_RANGE }, [AS_BANDS] = { &P_TX, TX_BANDS }, [AS_CTCSS] = { &P_CTCSS, TN_RX },
		[AS_DCS] = { &P_DCS, TN_RX },       [AS_KEYS] = { &P_KEYS, K_PTTB }, [AS_RECEIPTS] = { &P_MSG, MS_RCPT },
	};
	if (what >= sizeof AT / sizeof AT[0])
		return;
	UI_Open(SCR_SETTINGS);
	list_open(AT[what].p);
	s_sel = AT[what].sel;
	s_top = (uint8_t)(s_sel >= ROWS ? s_sel - ROWS + 1 : 0);
	UI_Draw(true);
}

/* ============================================================================================ ABOUT */
enum { AB_NAME, AB_VER, AB_RADIO, AB_CHIP, AB_BATT, AB_CAL, AB_MEM, AB_CREDITS, AB_N };
static const Row AB_ROWS[AB_N] = {
	{ IC_INFO, C_BLUE, "Name", R_INFO, 0 },         { IC_INFO, C_INDIGO, "Version", R_INFO, 0 },
	{ IC_RADIO, C_BLUE, "Radio", R_INFO, 0 },       { IC_CHIP, C_PURPLE, "RF chip", R_INFO, 0 },
	{ IC_BATTERY, C_GREEN, "Battery", R_INFO, 0 },  { IC_CHECK, C_GREEN, "Calibration", R_INFO, 0 },
	{ IC_CHIP, C_ORANGE, "Memory", R_INFO, 0 },     { IC_INFO, C_PINK, "Credits", R_OPEN, 0xFF },
};

static void ab_value(uint8_t i, char *b)
{
	uint16_t id = WR_ChipId(), cv = BATT_CentiVolts();
	switch (i) {
	case AB_NAME:  wx_strcpy(b, WX_NAME, 14); break;
	case AB_VER:   wx_strcpy(b, WX_VERSION, 14); break;
	case AB_RADIO: wx_strcpy(b, "Mini NRFB", 14); break;
	case AB_CHIP:
		if (id == 0x4829u || id == 0x4819u)
			wx_strcpy(b, id == 0x4829u ? "FD6818B" : "BK4819", 14);
		else {
			b[0] = '0'; b[1] = 'x';
			for (int i = 0; i < 4; i++)
				b[2 + i] = "0123456789ABCDEF"[(id >> (12 - 4 * i)) & 15u];
			b[6] = 0;
		}
		break;
	case AB_BATT:
		if (cv) {
			int n;
			wx_dec(b, cv / 100u, 0);
			n = wx_strlen(b);
			b[n++] = '.';
			b[n++] = (char)('0' + cv / 10u % 10u);
			b[n++] = (char)('0' + cv % 10u);
			b[n] = 0;
			wx_cat(b, " V");
		} else
			wx_strcpy(b, "?", 4);
		break;
	case AB_CAL:   wx_strcpy(b, CALIB_Present() ? "Yes" : "None", 14); break;
	case AB_MEM: {   /* on failure, show the 6-hex-digit JEDEC ID read at boot */
		if (APP_MemoryOk()) {
			wx_strcpy(b, "OK", 14);
		} else {
			uint32_t fid = APP_MemoryId();
			wx_strcpy(b, "Fail ", 14);
			for (int k = 0; k < 6; k++)
				b[5 + k] = "0123456789ABCDEF"[(fid >> (20 - 4 * k)) & 15u];
			b[11] = 0;
		}
		break;
	}
	default:       b[0] = 0; break;
	}
}

static const Page P_ABOUT = { "About", AB_ROWS, AB_N, ab_value, 0, 0, 0, 0, 0 };

/* the credits: paragraphs, wrapped to the card on the screen; UP and DOWN scroll */
static bool s_credits;
static uint8_t s_cr_top;
static const struct { const char *t; uint8_t kind; } CREDITS[] = {     /* kind: 0 text, 1 heading, 2 link */
	{ "WaveX Mini " WX_VERSION, 1 },
	{ "Radio, screens and apps by WaveX.", 0 },
	{ "wavexradio.com", 2 },
	{ "Open UV-5R Mini", 1 },
	{ "Built on its platform: the drivers, the stores, the FM receiver glue and the core with the cable update mode. "
	  "By MegaTheLEGEND and the Open UV-5R Mini contributors.", 0 },
	{ "github.com/MegaTheLEGEND/ Open-UV5R-Mini", 2 },
	{ "MIT + Commons Clause: free, never for sale.", 0 },
	{ "JieLi Technology", 1 },
	{ "The FM receiver and DAC libraries from its public SDK, unchanged. Apache License 2.0.", 0 },
	{ "Kokoro-82M", 1 },
	{ "The voice: our words, spoken by this open model (hexgrad). Apache License 2.0.", 0 },
	{ "Inter", 1 },
	{ "The font: The Inter Project Authors, SIL Open Font License 1.1.", 0 },
};
#define CR_N (sizeof CREDITS / sizeof CREDITS[0])
#define CR_ROWS 7
#define CR_W 112

/* line n of the wrapped text (a blank line before each heading but the first); false past the end, and then how many
 * there are is in s_cr_n: one pass, once (1.0.2: counted a line at a time at every draw, the page hung) */
static int s_cr_n;
static bool cr_line(int n, char *out, uint8_t *kind)
{
	int line = 0;
	for (unsigned p = 0; p < CR_N; p++) {
		const char *t = CREDITS[p].t;
		const WxFont *f = CREDITS[p].kind == 1 ? &F_SMALLB : &F_SMALL;
		if (CREDITS[p].kind == 1 && p) {
			if (line++ == n) {
				out[0] = 0;
				*kind = 0;
				return true;
			}
		}
		while (*t) {
			char b[48];
			int len = 0, cut = 0;
			while (t[len] && len < 46) {
				b[len] = t[len];
				b[len + 1] = 0;
				if (gfx_text_w(f, b) > CR_W)
					break;
				if (t[len] == ' ' || t[len] == '/')
					cut = len + 1;
				len++;
			}
			if (t[len] && cut)
				len = cut;
			if (line++ == n) {
				int k = len;
				while (k && t[k - 1] == ' ')
					k--;
				for (int i = 0; i < k; i++)
					out[i] = t[i];
				out[k] = 0;
				*kind = CREDITS[p].kind;
				return true;
			}
			t += len;
			while (*t == ' ')
				t++;
		}
	}
	s_cr_n = line;
	return false;
}

static int cr_count(void)
{
	char b[48];
	uint8_t k;
	if (!s_cr_n)
		(void)cr_line(-1, b, &k);
	return s_cr_n;
}

static void credits_draw(void)
{
	char b[48];
	uint8_t k;
	int n = cr_count();

	UI_Title("Credits");
	gfx_rrect(LIST_X, LIST_Y, 122, 86, 10, C_CARD);
	for (int r = 0; r < CR_ROWS && cr_line(s_cr_top + r, b, &k); r++) {
		int y = LIST_Y + 14 + r * 11;
		gfx_text(k == 1 ? &F_SMALLB : &F_SMALL, LIST_X + 6, y, b, k == 1 ? C_TEXT : k == 2 ? C_BLUE : C_DIM);
	}
	scrollbar(LIST_Y, 86, n, s_cr_top, CR_ROWS);
	UI_Hint(WX_UP WX_DOWN "   EXIT back");
}

/* ============================================================================================ CHANNELS */
static int s_ch_sel, s_ch_top;

static void chl_open(void)
{
	WxSide *d = &gSide[gActive];
	s_ch_sel = CHANNEL_Filled(d->ch) ? d->ch : CHANNEL_Next(d->ch, 1);
	s_ch_top = -1;
}

static void chl_draw(void)
{
	Channel_t c;
	int n, row = 0, top = s_ch_sel, count = 0, before = 0;
	char f[32];

	UI_Title("Channels");
	if (s_ch_sel < 0) {
		gfx_rrect(LIST_X, LIST_Y, 122, 70, 10, C_CARD);
		gfx_tile(IC_LIST, 57, LIST_Y + 9, 14, 9, C_GREEN);
		gfx_text_c(&F_ROW, 64, LIST_Y + 38, "No channels", C_TEXT);
		gfx_text_c(&F_SMALL, 64, LIST_Y + 51, "Program them with", C_DIM);
		gfx_text_c(&F_SMALL, 64, LIST_Y + 62, "CHIRP or WaveX CPS", C_DIM);
		UI_Hint("EXIT back");
		return;
	}
	/* the window: the old top if the selection is still in it, else up to ROWS - 1 channels before it */
	if (s_ch_top >= 0 && s_ch_top <= s_ch_sel) {
		int k = s_ch_top, r = 0;
		while (k != s_ch_sel && r < ROWS) {
			int q = CHANNEL_Next(k, 1);
			if (q <= k)
				break;
			k = q;
			r++;
		}
		if (k == s_ch_sel && r < ROWS)
			top = s_ch_top;
	}
	if (top == s_ch_sel)
		for (int i = 0; i < ROWS - 1; i++) {
			int p = CHANNEL_Next(top, -1);
			if (p < 0 || p >= top)
				break;
			top = p;
		}
	s_ch_top = top;
	/* how many there are, and how many come before the window (the scroll bar) */
	for (int k = CHANNEL_Next(-1, 1), first = k; k >= 0; ) {
		if (k < top)
			before++;
		count++;
		k = CHANNEL_Next(k, 1);
		if (k <= first)
			break;
	}
	gfx_rrect(LIST_X, LIST_Y, 122, (count < ROWS ? count : ROWS) * ROW_H, 10, C_CARD);
	n = top;
	for (;;) {
		int y = LIST_Y + row * ROW_H;
		bool sel = n == s_ch_sel;
		bool cur = gSide[gActive].mode == MODE_CH && gSide[gActive].ch == n;
		int q;
		if (!CHANNEL_Load((uint16_t)n, &c))
			break;
		if (sel)
			gfx_rrect(LIST_X + 1, y + (row == 0 ? 1 : 0), 120, ROW_H - 1, 8, C_SEL);
		else if (row > 0 && !(n > s_ch_sel && row > 0 && CHANNEL_Next(n, -1) == s_ch_sel))
			gfx_fill(LIST_X + 7, y, 112, 1, C_HAIR);
		freq7(f, c.rx);
		{
			int fx = gfx_text_r(&F_BODY, LIST_X + 117, y + 12, f, sel ? C_TEXT : C_DIM);
			char num[8];
			const char *nm = c.name;
			int room = fx - 5 - (LIST_X + 7);
			if (!nm[0]) {                    /* no name (many radios have none): its number, grey */
				wx_strcpy(num, "CH ", sizeof num);
				wx_dec(num + 3, (uint32_t)n + 1u, 3);
				gfx_text(&F_ROW, LIST_X + 7, y + 12, num, cur ? C_BLUE : C_DIM);
			} else
				gfx_text_fit(gfx_text_w(&F_ROW, nm) <= room ? &F_ROW : &F_BODYB, LIST_X + 7, y + 12, room, nm,
				             cur ? C_BLUE : C_TEXT);
		}
		if (++row >= ROWS)
			break;
		q = CHANNEL_Next(n, 1);
		if (q <= n)
			break;
		n = q;
	}
	scrollbar(LIST_Y, ROWS * ROW_H, count, before, ROWS);
	wx_strcpy(f, "CH ", sizeof f);
	wx_dec(f + 3, (uint32_t)s_ch_sel + 1u, 3);
	wx_cat(f, "  MENU use  # menu");
	UI_Hint(f);
}

static void chl_key(uint8_t k)
{
	if (k == KEY_EXIT) {
		UI_Back();
		return;
	}
	if (s_ch_sel < 0)
		return;
	if (k == KEY_UP || k == KEY_DOWN) {
		int n = CHANNEL_Next(s_ch_sel, k == KEY_UP ? -1 : 1);
		if (n >= 0)
			s_ch_sel = n;
	} else if (k == KEY_HASH) {
		ZUI_Menu(s_ch_sel);                      /* (0.1.2) the channel menu: edit, copy, delete, find, zones */
	} else if (k == KEY_MENU) {
		gSide[gActive].mode = MODE_CH;
		gSide[gActive].ch = (uint16_t)s_ch_sel;
		APP_SideChanged(gActive);
		UI_Go(SCR_MAIN);
	}
}

/* ============================================================================================ SCANNER */
static uint32_t s_found[3];
static int8_t   s_found_dbm[3];
static bool     s_was_paused;

static void sc_note_found(void)
{
	bool p = SCAN_Paused();
	if (p && !s_was_paused) {
		uint32_t f = SCAN_Freq();
		if (f != s_found[0]) {
			s_found[2] = s_found[1];
			s_found[1] = s_found[0];
			s_found_dbm[2] = s_found_dbm[1];
			s_found_dbm[1] = s_found_dbm[0];
			s_found[0] = f;
		}
		s_found_dbm[0] = (int8_t)WR_Dbm();
	} else if (p && WR_Dbm() > s_found_dbm[0])
		s_found_dbm[0] = (int8_t)WR_Dbm();
	s_was_paused = p;
}

static void scan_draw(void)
{
	const WxSide *d = &gSide[gActive];
	uint32_t fr = SCAN_On() ? SCAN_Freq() : d->t.rx;
	char f[14], b[16];
	bool on = SCAN_On(), found = SCAN_Paused();
	int x, n;

	UI_Title("Scanner");
	gfx_rrect(LIST_X, LIST_Y, 122, 48, 10, C_CARD);
	gfx_text(&F_SMALL, LIST_X + 6, LIST_Y + 11, d->mode == MODE_CH ? (any_flagged() ? "Marked" : "All")  /* (0.2.9) short: the state is beside it */
	                                                               : "VFO band", C_DIM);
	/* the state, a small pill */
	{
		const char *t = !on ? "Stopped" : found ? (WR_Open() ? "Receiving" : "Found") : "Scanning";
		uint16_t c = !on ? C_DIM3 : found ? C_GREEN : C_BLUE;
		int w = gfx_text_w(&F_SMALLB, t) + 8;
		gfx_rrect(LIST_X + 117 - w, LIST_Y + 3, w, 11, 5, c);
		gfx_text(&F_SMALLB, LIST_X + 121 - w, LIST_Y + 11, t, C_TEXT);
	}
	wx_freq(f, fr);
	n = wx_strlen(f);
	f[n - 2] = 0;
	x = gfx_text(&F_NUM, LIST_X + 6, LIST_Y + 36, f, found ? C_GREEN : C_TEXT);
	gfx_text(&F_SMALL, x + 3, LIST_Y + 36, "MHz", C_DIM);
	if (d->mode == MODE_CH && on) {                /* (0.1.2c) the channel number above MHz: beside it, it hit MHz */
		wx_dec(b, d->ch + 1u, 3);
		gfx_text(&F_SMALL, x + 3, LIST_Y + 27, b, C_DIM);
	}
	/* how far through: the band, or the channel number out of 999 */
	{
		int pos = 0;
		if (d->mode == MODE_CH)
			pos = (int)(d->ch * 110u / 999u);
		else {
			uint32_t lo = fr >= 40000000u && fr < 48000000u ? 40000000u : fr >= 13600000u && fr < 17400000u ? 13600000u
			              : fr >= 10800000u && fr < 13600000u ? 10800000u : fr >= 48000000u && fr < 52000000u ? 48000000u : fr - 500000u;
			uint32_t hi = lo == 40000000u ? 48000000u : lo == 13600000u ? 17400000u : lo == 10800000u ? 13600000u
			              : lo == 48000000u ? 52000000u : fr + 500000u;
			pos = (int)((fr - lo) / ((hi - lo) / 110u + 1u));
		}
		if (pos > 110)
			pos = 110;
		gfx_rrect(LIST_X + 6, LIST_Y + 41, 110, 3, 1, C_DIM3);
		if (on)
			gfx_rrect(LIST_X + 6, LIST_Y + 41, pos < 3 ? 3 : pos, 3, 1, found ? C_GREEN : C_BLUE);
	}
	/* what it found */
	gfx_rrect(LIST_X, LIST_Y + 52, 122, 34, 10, C_CARD);
	gfx_text(&F_SMALLB, LIST_X + 6, LIST_Y + 62, "Found", C_DIM);
	if (on && gX.smart_scan) {                     /* (0.2.0) smart scan: how many busy ones it comes back to */
		uint8_t k = SCAN_Busy();
		wx_strcpy(b, "Smart: ", sizeof b);
		if (k) {
			wx_dec(b + 7, k, 0);
			wx_cat(b, " busy");
		} else
			wx_cat(b, "learning");
		gfx_text_r(&F_SMALL, LIST_X + 116, LIST_Y + 62, b, k ? C_TEAL : C_DIM);
	}
	gfx_fill(LIST_X + 6, LIST_Y + 64, 110, 1, C_HAIR);
	if (!s_found[0])
		gfx_text(&F_SMALL, LIST_X + 6, LIST_Y + 77, "Nothing yet", C_DIM2);
	for (int i = 0; i < 2 && s_found[i]; i++) {
		int y = LIST_Y + 73 + i * 10;
		freq7(f, s_found[i]);
		gfx_disc16((LIST_X + 9) * 16 + 8, (y - 3) * 16, 32, i == 0 ? C_GREEN : C_DIM3);
		gfx_text(&F_BODY, LIST_X + 15, y, f, i == 0 ? C_TEXT : C_DIM);
		gfx_text(&F_SMALL, LIST_X + 58, y, "MHz", C_DIM2);
		UI_SUnits(b, s_found_dbm[i]);
		gfx_text_r(&F_SMALLB, LIST_X + 117, y, b, i == 0 ? C_GREEN : C_DIM2);
	}
	UI_Hint(on ? "*  stop    #  skip    EXIT" : "*  scan    EXIT back");
}

static void scan_key(uint8_t k)
{
	switch (k) {
	case KEY_STAR:
	case KEY_MENU:
		if (SCAN_On())
			SCAN_Stop();
		else
			SCAN_Start(gActive);
		break;
	case KEY_HASH:
		SCAN_Skip();
		break;
	case KEY_UP:
	case KEY_DOWN:
		SCAN_Dir(k == KEY_UP ? 1 : -1);
		break;
	case KEY_EXIT:
		SCAN_Stop();
		UI_Back();
		break;
	default:
		break;
	}
}

/* ============================================================================================ WEATHER (NOAA) */
extern const uint32_t WX_FREQ[7];
const uint32_t WX_FREQ[7] = { 16255000u, 16240000u, 16247500u, 16242500u, 16245000u, 16250000u, 16252500u };
static uint8_t s_wx;
static uint8_t s_wx_lvl[7];          /* what Find heard on each, 0-4 bars (0: not looked) */

static void wx_tune(void)
{
	WxTune t = { 0 };
	t.rx = WX_FREQ[s_wx];
	t.tx = 0;
	t.narrow = false;
	t.squelch = gStock.raw[SET_SQUELCH] > 9 ? 3 : gStock.raw[SET_SQUELCH];
	WR_Tune(&t);
}

/* (0.2.0) the weather channel is kept, and the one the warnings are looked for on (wxalert.c) */
static void wx_keep(void)
{
	if (gX.wx_ch != s_wx) {
		gX.wx_ch = s_wx;
		EXT_SaveSoon();
	}
}

/* the strongest of the seven: 60 ms on each */
static void wx_find(void)
{
	uint16_t best = 0;
	uint8_t bi = 0;

	if (APP_Transmitting()) {             /* (0.1.1 review S3) it retunes and waits half a second: never while sending */
		UI_Note("Not while sending", C_ORANGE);
		return;
	}
	UI_Note("Finding the station", C_YELLOW);
	UI_Draw(true);
	for (uint8_t i = 0; i < 7; i++) {
		WxTune t = { 0 };
		uint16_t r = 0;
		int dbm;
		t.rx = WX_FREQ[i];
		t.squelch = 9;
		WR_Tune(&t);
		SYSTEM_DelayMs(60);
		for (int k = 0; k < 4; k++) {
			uint16_t v = BK4819_GetRSSI();
			if (v > r)
				r = v;
			SYSTEM_DelayMs(5);
		}
		dbm = (int)r / 2 - 160;
		s_wx_lvl[i] = (uint8_t)(dbm < -118 ? 1 : dbm < -103 ? 2 : dbm < -88 ? 3 : 4);
		if (r > best) {
			best = r;
			bi = i;
		}
	}
	s_wx = bi;
	wx_keep();
	wx_tune();
}

static void wx_draw(void)
{
	char f[14], b[24];
	bool open = WR_Open();
	int x;

	/* an iOS Weather card: a sky going from blue to night */
	gfx_rrect(2, 14, 124, 103, 14, RGB(36, 99, 190));
	gfx_clip(2, 26, 124, 91);
	gfx_vgrad(2, 26, 124, 91, RGB(36, 99, 190), RGB(17, 38, 86));
	gfx_clip(2, 14, 124, 103);
	gfx_rrect(2, 103, 124, 14, 14, RGB(17, 38, 86));
	gfx_clip_all();
	gfx_fill(2, 103, 124, 7, RGB(17, 38, 86));
	gfx_icon(IC_WEATHER, 26, 95, 18, C_TEXT);
	gfx_text(&F_SMALLB, 9, 26, "NOAA Weather", gfx_mix(C_TEXT, RGB(36, 99, 190), 13, 16));
	if (gX.wx_alert)                                 /* (0.2.0) it listens for warnings */
		gfx_icon(IC_ALERT, 9, 66, 33, C_YELLOW);
	b[0] = 'W'; b[1] = 'X'; b[2] = (char)('1' + s_wx); b[3] = 0;
	gfx_text(&F_TITLE, 9, 43, b, C_TEXT);
	freq7(f, WX_FREQ[s_wx]);
	x = gfx_text(&F_NUM, 8, 69, f, C_TEXT);
	gfx_text(&F_SMALL, x + 3, 69, "MHz", gfx_mix(C_TEXT, RGB(28, 70, 140), 10, 16));
	if (open) {
		UI_SUnits(f, WR_Dbm());
		wx_strcpy(b, "Receiving  ", sizeof b);
		wx_cat(b, f);
	} else
		wx_strcpy(b, "Quiet: nothing heard", sizeof b);
	gfx_text(&F_SMALL, 9, 82, b, open ? C_TEXT : gfx_mix(C_TEXT, RGB(22, 55, 110), 10, 16));
	gfx_fill(9, 86, 110, 1, gfx_mix(C_TEXT, RGB(22, 52, 104), 4, 16));
	/* the seven channels, as the hours in iOS Weather */
	for (int i = 0; i < 7; i++) {
		int cx = 15 + i * 16;
		bool sel = i == s_wx;
		char d[2] = { (char)('1' + i), 0 };
		if (sel)
			gfx_rrect(cx - 7, 88, 14, 27, 6, gfx_mix(C_TEXT, RGB(20, 46, 98), 4, 16));
		gfx_text_c(&F_SMALLB, cx, 97, d, sel ? C_TEXT : gfx_mix(C_TEXT, RGB(20, 46, 98), 11, 16));
		for (int k = 0; k < 4; k++) {
			bool lit = s_wx_lvl[i] > k;
			gfx_rrect(cx - 4 + k * 2, 110 - 2 - k * 2, 2, 3 + k * 2, 1,
			          lit ? C_TEXT : gfx_mix(C_TEXT, RGB(18, 42, 90), 3, 16));
		}
	}
	UI_Hint("1-7   * find   MENU alerts");
}

static void wx_key(uint8_t k)
{
	int d = digit_of(k);

	if (d >= 1 && d <= 7)
		s_wx = (uint8_t)(d - 1);
	else if (k == KEY_UP)
		s_wx = (uint8_t)(s_wx ? s_wx - 1 : 6);
	else if (k == KEY_DOWN)
		s_wx = (uint8_t)(s_wx < 6 ? s_wx + 1 : 0);
	else if (k == KEY_STAR) {
		wx_find();
		return;
	} else if (k == KEY_HASH || k == KEY_MENU) {
		UI_Open(SCR_ALERTS);                     /* (0.2.0) the warnings: on or off, the last ones */
		return;
	} else if (k == KEY_EXIT) {
		UI_Back();
		return;
	} else
		return;
	wx_keep();
	wx_tune();
}

/* ============================================================================================ S-METER: a dial */
static int s_peak = -140;
static uint32_t s_peak_ms;

/* the dial's angle (1/1024 turn, clockwise from east) for a reading: S1 lower left to +40 lower right, over the top */
static int dial_angle(int dbm)
{
	int lo = -121, hi = -33;
	if (dbm < lo) dbm = lo;
	if (dbm > hi) dbm = hi;
	return (484 + (dbm - lo) * 568 / (hi - lo)) & 1023;     /* 170 degrees round to 10 (clockwise, over the top) */
}

static void dial_point(int a, int r16, int *x, int *y)
{
	/* cos and sin of a (1/1024 turn) from a 64-step quarter table, 1/256 */
	static const uint16_t S[65] = {
		0, 6, 13, 19, 25, 31, 38, 44, 50, 56, 62, 68, 74, 80, 86, 92, 98, 104, 109, 115, 121, 126, 132, 137, 142, 147, 152, 157, 162, 167, 172, 177, 181, 185, 190, 194, 198, 202, 206, 209, 213, 216, 220, 223, 226, 229, 231, 234, 237, 239, 241, 243, 245, 247, 248, 250, 251, 252, 253, 254, 255, 255, 256, 256, 256,
	};
	int q = (a & 1023) >> 8, i = (a & 255) >> 2;
	int s = (int)S[i], c = (int)S[64 - i];
	int sn = q == 0 ? s : q == 1 ? c : q == 2 ? -s : -c;
	int cs = q == 0 ? c : q == 1 ? -s : q == 2 ? -c : s;
	*x = cs * r16 / 256;
	*y = sn * r16 / 256;
}

/* (0.2.4) S-METER and SIGNAL: a frequency typed there (testers), onto the shown side's VFO as on the home screen: six
 * digits, or fewer and MENU or #; EXIT deletes. It is kept in these pages' own line: home's entry isn't touched */
static char    s_tf[7];
static uint8_t s_sg_n;                       /* the signal graph's points so far */
static uint8_t s_tf_n;

static bool fe_draw(int x, int y, bool right)
{
	char b[10];
	int n = 0;

	if (!s_tf_n)
		return false;
	for (int i = 0; i < 6; i++) {
		if (i == 3)
			b[n++] = '.';
		b[n++] = i < s_tf_n ? s_tf[i] : '-';
	}
	b[n] = 0;
	(right ? gfx_text_r : gfx_text)(&F_BODYB, x, y, b, C_ORANGE);
	return true;
}

static void fe_key(uint8_t k, bool lng, bool rpt)
{
	WxSide *d = &gSide[gActive];
	int n = digit_of(k);

	if (lng || rpt)
		return;
	if (n >= 0) {
		s_tf[s_tf_n++] = (char)('0' + n);
		if (s_tf_n < 6u)
			return;
	} else if (k == KEY_EXIT) {
		if (s_tf_n)
			s_tf_n--;
		else
			UI_Back();
		return;
	} else if (!s_tf_n || (k != KEY_MENU && k != KEY_HASH))
		return;
	if (UI_TypeVfo(d, s_tf, s_tf_n)) {
		SCAN_Stop();
		if (d->mode == MODE_CH)
			UI_Note(gActive ? "On VFO B now" : "On VFO A now", C_TEAL);
		d->mode = MODE_VFO;
		gListen = gActive;
		APP_SideChanged(gActive);
		s_peak = -140;
		s_sg_n = 0;
	}
	s_tf_n = 0;
}

static void sm_draw(void)
{
	int dbm = WR_Dbm(), cx = 64 * 16, cy = 92 * 16, x, y;
	char b[24], f[12];
	static const struct { int dbm; const char *t; } T[] = {
		{ -121, "1" }, { -109, "3" }, { -97, "5" }, { -85, "7" }, { -73, "9" }, { -53, "+20" }, { -33, "+40" },
	};

	if (dbm > s_peak || SYSTEM_Ms() - s_peak_ms > 3000u) {
		s_peak = dbm;
		s_peak_ms = SYSTEM_Ms();
	}
	UI_Title("S-meter");
	gfx_rrect(LIST_X, LIST_Y, 122, 86, 12, C_CARD);
	/* the side and frequency the radio is on, the S units */
	b[0] = gListen ? 'B' : 'A';
	b[1] = ' ';
	freq7(b + 2, gSide[gListen].t.rx);
	if (!fe_draw(LIST_X + 116, LIST_Y + 12, true))
		gfx_text_r(&F_SMALL, LIST_X + 116, LIST_Y + 12, b, C_DIM);
	{
		bool over = UI_SUnits(f, dbm) != 0;
		gfx_text(&F_ROW, LIST_X + 6, LIST_Y + 13, f, over ? C_RED : C_TEXT);
	}
	/* the scale: grey S1-S9, red over S9 */
	gfx_arc16(cx, cy, 31 * 16, 24, dial_angle(-121), dial_angle(-73), C_DIM);
	gfx_arc16(cx, cy, 31 * 16, 24, dial_angle(-73), dial_angle(-33), C_RED);
	for (unsigned i = 0; i < sizeof T / sizeof T[0]; i++) {
		int a = dial_angle(T[i].dbm), x0, y0, x1, y1;
		bool red = T[i].dbm > -73;
		dial_point(a, 27 * 16, &x0, &y0);
		dial_point(a, 33 * 16, &x1, &y1);
		gfx_line16(cx + x0, cy + y0, cx + x1, cy + y1, 20, red ? C_RED : C_TEXT);
		dial_point(a, 40 * 16, &x, &y);
		gfx_text_c(&F_SMALL, (cx + x) / 16 + (T[i].dbm > -73 ? 2 : 0), (cy + y) / 16 + 4, T[i].t, red ? C_RED : C_DIM);
	}
	/* the peak, a small mark; the needle; the hub */
	dial_point(dial_angle(s_peak), 26 * 16, &x, &y);
	gfx_disc16(cx + x, cy + y, 24, C_YELLOW);
	dial_point(dial_angle(dbm), 28 * 16, &x, &y);
	gfx_line16(cx, cy, cx + x, cy + y, 26, C_ORANGE);
	gfx_disc16(cx, cy, 3 * 16 + 8, C_TEXT);
	dbm_text(f, dbm);
	wx_strcpy(b, "peak ", sizeof b);
	{
		char p[8];
		int v = s_peak < 0 ? -s_peak : s_peak;
		p[0] = '-';
		wx_dec(p + 1, (uint32_t)v, 0);
		wx_cat(b, p);
	}
	gfx_text(&F_BODY, LIST_X + 6, LIST_Y + 82, f, C_TEXT);
	gfx_text_r(&F_BODY, LIST_X + 116, LIST_Y + 82, b, C_DIM);
	UI_Hint(s_tf_n ? "MENU go   EXIT delete" : "0-9 tune   hold " WX_MENU3 " monitor");
}

/* ============================================================================================ SIGNAL GRAPH */
#define SG_N 110
static int8_t   s_sg[SG_N];
static uint32_t s_sg_ms;

static void sg_tick(void)
{
	if (SYSTEM_Ms() - s_sg_ms < 100u)
		return;
	s_sg_ms = SYSTEM_Ms();
	for (int i = 0; i < SG_N - 1; i++)
		s_sg[i] = s_sg[i + 1];
	/* the side shown only: dual watch's looks at the other side are left out */
	s_sg[SG_N - 1] = gListen == gActive ? (int8_t)WR_Dbm() : s_sg[SG_N - 2];
	if (s_sg_n < SG_N)
		s_sg_n++;
}

static int sg_y(int dbm, int top, int h)
{
	int v = (dbm + 130) * h / 90;                /* -130 .. -40 dBm */
	if (v < 0) v = 0;
	if (v > h) v = h;
	return top + h - v;
}

static void sg_draw(void)
{
	int top = LIST_Y + 18, h = 52, x0 = LIST_X + 6;
	char b[16], f[12];
	int dbm = WR_Dbm();

	UI_Title("Signal");
	gfx_rrect(LIST_X, LIST_Y, 122, 86, 12, C_CARD);
	b[0] = gActive ? 'B' : 'A';
	b[1] = ' ';
	freq7(b + 2, gSide[gActive].t.rx);
	if (!fe_draw(x0, LIST_Y + 12, false))
		gfx_text(&F_SMALL, x0, LIST_Y + 12, b, C_DIM);
	UI_SUnits(f, dbm);
	gfx_text_r(&F_SMALLB, LIST_X + 116, LIST_Y + 12, f, WR_Open() ? C_GREEN : C_TEXT);
	/* the grid: S1, S5, S9, +20 */
	{
		static const int G[4] = { -121, -97, -73, -53 };
		for (int i = 0; i < 4; i++) {
			int y = sg_y(G[i], top, h);
			for (int x = x0; x < x0 + SG_N; x += 3)
				gfx_fill(x, y, 1, 1, i == 2 ? gfx_mix(C_RED, C_CARD, 7, 16) : C_HAIR);
		}
	}
	/* the area under the line, teal fading down, and the line on it */
	for (int i = SG_N - s_sg_n; i < SG_N; i++) {
		int y = sg_y(s_sg[i], top, h);
		for (int yy = y + 1; yy <= top + h; yy++)
			gfx_fill(x0 + i, yy, 1, 1, gfx_mix(C_TEAL, C_CARD, (unsigned)(6 - (yy - y) * 6 / (top + h - y + 1)), 16));
		if (i > SG_N - s_sg_n) {
			int py = sg_y(s_sg[i - 1], top, h);
			int a = py < y ? py : y, z = py < y ? y : py;
			gfx_fill(x0 + i, a, 1, z - a + 1, C_TEAL);
		} else
			gfx_fill(x0 + i, y, 1, 1, C_TEAL);
	}
	gfx_text(&F_SMALL, x0, LIST_Y + 82, "11 s ago", C_DIM2);
	dbm_text(f, dbm);
	gfx_text_r(&F_SMALL, LIST_X + 116, LIST_Y + 82, f, C_DIM);
	UI_Hint(s_tf_n ? "MENU go   EXIT delete" : "0-9 tune   hold " WX_MENU3 " monitor");
}

/* ============================================================================================ LIGHT */
static uint8_t s_lmode;           /* 0 off, 1 on, 2 strobe, 3 SOS */
static uint32_t s_lms;
static const char *const LMODE[4] = { "Off", "On", "Strobe", "SOS" };

static void li_draw(void)
{
	bool on = s_lmode != 0;
	int x = 4;

	UI_Title("Flashlight");
	/* iOS Control Center's flashlight: a tall capsule, white with a dark glyph when on */
	if (on)                                        /* a soft glow round it */
		for (int k = 3; k >= 1; k--)
			gfx_rrect(48 - k * 2, 37 - k * 2, 32 + k * 4, 56 + k * 4, 16, gfx_mix(C_YELLOW, C_BG, (unsigned)(4 - k), 14));
	gfx_rrect(48, 37, 32, 56, 16, on ? C_TEXT : C_CARD2);
	gfx_icon(IC_LIGHT, 18, 55, 56, on ? RGB(40, 40, 42) : C_TEXT);
	/* the modes as a segmented control */
	gfx_rrect(4, 99, 120, 16, 7, C_CARD2);
	for (int i = 0; i < 4; i++) {
		int w = i == 2 ? 34 : i == 0 ? 26 : 30;
		if (i == s_lmode)
			gfx_rrect(x + 1, 100, w - 2, 14, 6, on ? C_ORANGE : C_SEL);
		gfx_text_c(i == s_lmode ? &F_SMALLB : &F_SMALL, x + w / 2, 110, LMODE[i], i == s_lmode ? C_TEXT : C_DIM);
		x += w;
	}
	UI_Hint(WX_UP WX_DOWN "   EXIT back");
}

static void li_tick(void)
{
	static const uint8_t SOS[] = { 1, 1, 1, 1, 1, 3, 3, 1, 3, 1, 3, 3, 1, 1, 1, 1, 1, 7 };   /* on/off units */
	static uint8_t i;
	static bool on;
	uint32_t unit = s_lmode == 2 ? 60u : 180u;

	if (s_lmode < 2)
		return;
	if (s_lmode == 2) {
		if (SYSTEM_Ms() - s_lms >= unit) {
			s_lms = SYSTEM_Ms();
			on = !on;
			IO_Lamp(on);
		}
		return;
	}
	if (SYSTEM_Ms() - s_lms >= SOS[i] * unit) {
		s_lms = SYSTEM_Ms();
		i = (uint8_t)((i + 1u) % sizeof SOS);
		IO_Lamp((i & 1u) == 0);
	}
}

static void li_set(uint8_t m)
{
	s_lmode = m;
	s_lms = SYSTEM_Ms();
	IO_Lamp(m == 1 || m >= 2);
}

static void li_key(uint8_t k)
{
	if (k == KEY_UP)
		li_set((uint8_t)(s_lmode ? s_lmode - 1 : 3));
	else if (k == KEY_DOWN)
		li_set((uint8_t)((s_lmode + 1) & 3));
	else if (k == KEY_EXIT)
		UI_Back();
}

void APPS_LightOff(void)
{
	s_lmode = 0;
	IO_Lamp(false);
}

/* ============================================================================================ KEY TEST
 * Every key by name, both PTT buttons and the radio chip, so the owner can see which side button is PTT A (PA4, the
 * top one) and which is PTT B (PA12, the bottom one). Nothing is sent from this screen. EXIT twice leaves. */
static uint8_t s_kt_last = 0xFF, s_kt_exit;

static const char *key_name(uint8_t k)
{
	static const char *const N[21] = { WX_MENU3, "?", "V/M", "A/B", "Light", "MENU", WX_UP, WX_DOWN, "EXIT", "1", "2", "3",
	                                   "*", "4", "5", "6", "0", "7", "8", "9", "#" };
	return k < 21 ? N[k] : "-";
}

static void kt_button(int y, const char *name, const char *pin, const char *where, bool down, uint8_t sends)
{
	char b[16];
	int x;
	/* the side button, lit while pressed; its name and pin; where it is and which side it sends on */
	gfx_rrect(LIST_X + 6, y + 2, 7, 17, 3, down ? C_GREEN : C_DIM3);
	x = gfx_text(&F_ROW, LIST_X + 19, y + 11, name, C_TEXT);
	gfx_text(&F_SMALL, x + 4, y + 11, pin, C_DIM2);
	gfx_text(&F_SMALL, LIST_X + 19, y + 20, where, C_DIM);
	if (sends == 2u)                         /* (0.2.0) PTT B with another job (Settings > Keys) */
		wx_strcpy(b, "a key, no TX", sizeof b);
	else if (gOwn.ptt_mode)
		wx_strcpy(b, "sends: shown", sizeof b);
	else {
		wx_strcpy(b, "sends on A", sizeof b);
		b[9] = sends ? 'B' : 'A';
	}
	gfx_text_r(&F_SMALL, LIST_X + 116, y + 20, b, C_DIM);
	if (down) {
		int w = gfx_text_w(&F_SMALLB, "Down") + 10;
		gfx_rrect(LIST_X + 116 - w, y + 1, w, 12, 6, C_GREEN);
		gfx_text(&F_SMALLB, LIST_X + 121 - w, y + 10, "Down", C_TEXT);
	}
}

static void kt_draw(void)
{
	bool a = APP_PttRaw(0), b2 = APP_PttRaw(1);
	uint16_t id = WR_ChipId();
	char b[20];
	const char *kn = s_kt_last == 0xFF ? "-" : key_name(s_kt_last);

	UI_Title("Key test");
	gfx_rrect(LIST_X, LIST_Y, 122, 46, 10, C_CARD);
	kt_button(LIST_Y + 1, "PTT A", "PA4", "top", a, !gOwn.swap_ptt ? 0 : KEYS_Fn(KEYF_PTTB) != KF_DEFAULT ? 2 : 1);
	gfx_fill(LIST_X + 19, LIST_Y + 23, 100, 1, C_HAIR);
	kt_button(LIST_Y + 24, "PTT B", "PA12", "bottom", b2, gOwn.swap_ptt ? 0 : KEYS_Fn(KEYF_PTTB) != KF_DEFAULT ? 2 : 1);
	/* the last key, as a key cap, named as it is marked on the radio (the side key below B: three lines; the
	 * flashlight key: its lamp); the radio chip */
	gfx_rrect(LIST_X, LIST_Y + 50, 122, 36, 10, C_CARD);
	gfx_text(&F_SMALL, LIST_X + 6, LIST_Y + 60, s_kt_last == KEY_EQUALS ? "Side, below B"
	         : s_kt_last == KEY_LAMP ? "Flashlight" : "Key", C_DIM);
	{
		bool lamp = s_kt_last == KEY_LAMP;
		int w = gfx_text_w(&F_TITLE, kn) + 14 + (lamp ? 12 : 0);
		if (w < 26)
			w = 26;
		gfx_rrect(LIST_X + 6, LIST_Y + 63, w, 20, 5, C_DIM3);
		gfx_rrect(LIST_X + 6, LIST_Y + 62, w, 19, 5, C_SEL);
		if (lamp) {
			gfx_icon(IC_LIGHT, 9, LIST_X + 13, LIST_Y + 67, C_YELLOW);
			gfx_text(&F_TITLE, LIST_X + 25, LIST_Y + 77, kn, C_TEXT);
		} else
			gfx_text_c(&F_TITLE, LIST_X + 6 + w / 2, LIST_Y + 77, kn, C_TEXT);
	}
	gfx_fill(LIST_X + 68, LIST_Y + 55, 1, 26, C_HAIR);
	gfx_text(&F_SMALL, LIST_X + 74, LIST_Y + 60, "RF chip", C_DIM);
	wx_strcpy(b, id == 0x4829u ? "FD6818B" : id == 0x4819u ? "BK4819" : "Unknown", sizeof b);
	gfx_text(&F_SMALLB, LIST_X + 74, LIST_Y + 71, b, id == 0x4829u || id == 0x4819u ? C_TEXT : C_ORANGE);
	b[0] = '0'; b[1] = 'x';
	for (int i = 0; i < 4; i++)
		b[2 + i] = "0123456789ABCDEF"[(id >> (12 - 4 * i)) & 15u];
	b[6] = 0;
	gfx_text(&F_SMALL, LIST_X + 74, LIST_Y + 81, b, C_DIM);
	UI_Hint("EXIT twice to leave");
}

static void kt_key(uint8_t k)
{
	if (k == KEY_EXIT && s_kt_exit) {
		UI_Back();
		return;
	}
	s_kt_exit = k == KEY_EXIT;
	s_kt_last = k;
}

/* ============================================================================================ BATTERY */
static void batt_draw(void)
{
	uint8_t p = BATT_Percent();
	uint16_t cv = BATT_CentiVolts();
	uint16_t c = p == 0xFF ? C_DIM : p <= 15 ? C_RED : p <= 25 ? C_YELLOW : C_GREEN;
	char b[16];
	int cx = 33 * 16, cy = 63 * 16;

	UI_Title("Battery");
	gfx_rrect(LIST_X, LIST_Y, 122, 86, 12, C_CARD);
	/* a ring, as iOS's battery widget, the battery in the middle */
	gfx_arc16(cx, cy, 23 * 16, 5 * 16, 0, 1023, gfx_mix(c, C_CARD, 4, 16));
	if (p != 0xFF && p) {
		int a1 = 768 + (int)p * 1024 / 100;
		if (p >= 100)                                    /* 0.1.8: the whole ring (768 to 768 drew nothing) */
			gfx_arc16(cx, cy, 23 * 16, 5 * 16, 0, 1023, c);
		else {
			gfx_arc16(cx, cy, 23 * 16, 5 * 16, 768, (a1 > 1023 ? a1 - 1024 : a1), c);
			gfx_disc16(cx, cy - 23 * 16, 5 * 8, c);
		}
	}
	gfx_icon(IC_BATTERY, 18, 24, 54, c == C_GREEN ? C_TEXT : c);
	if (p == 0xFF)
		wx_strcpy(b, "--", sizeof b);
	else {
		wx_dec(b, p, 0);
		wx_cat(b, "%");
	}
	gfx_text(&F_TITLE, 68, 53, b, C_TEXT);
	if (cv) {
		int n;
		wx_dec(b, cv / 100u, 0);
		n = wx_strlen(b);
		b[n++] = '.';
		b[n++] = (char)('0' + cv / 10u % 10u);
		b[n++] = (char)('0' + cv % 10u);
		b[n] = 0;
		wx_cat(b, " V");
	} else
		wx_strcpy(b, "? V", sizeof b);
	gfx_text(&F_ROW, 68, 68, b, C_DIM);
	gfx_text(&F_SMALL, 68, 81, p == 0xFF ? "Reading" : p <= 15 ? "Charge now" : p <= 25 ? "Charge soon" : p >= 100 ? "Full" : "Good", c);
	/* (0.2.0) the time left, and how the pack holds up when it has to give the most (blife.c) */
	{
		static const char *const H[4] = { "Health: talk once at High", "Good", "Worn", "Weak: replace it" };
		uint8_t h = BLIFE_Health();
		char t[24];
		int x;
		gfx_fill(LIST_X + 6, 91, 110, 1, C_HAIR);
		BLIFE_Line(t);
		gfx_text(&F_ROW, LIST_X + 7, 103, t, C_TEXT);
		x = gfx_text(&F_SMALL, LIST_X + 7, 113, h ? "Health:" : "", C_DIM);
		gfx_text(&F_SMALL, x + (h ? 4 : 0), 113, H[h & 3u], h == BLH_WEAK ? C_RED : h == BLH_WORN ? C_ORANGE : h ? C_GREEN : C_DIM);
	}
	UI_Hint("EXIT back");
}

/* ============================================================================================ FM radio (fm.c)
 * As the WaveX DM-32's: the pink tile, the frequency large, stereo and the level in green, the station's RDS name once
 * heard. UP / DOWN seek (again: stop); * and # 0.1 MHz; digits type a frequency (1007 = 100.7, 885 = 88.5; MENU takes it
 * early); MENU: the five presets (UP / DOWN, MENU plays, # saves there); the side key below B turns it off (app.c);
 * EXIT goes back with FM playing on (the island shows it). */
static char    s_fe[5];             /* a frequency being typed */
static uint8_t s_fe_n;
static bool    s_fm_presets;
static uint8_t s_fm_sel;

static void fm_text(char *b, uint32_t khz)            /* 100.7 */
{
	int n;
	wx_dec(b, khz / 1000u, 0);
	n = wx_strlen(b);
	b[n] = '.';
	b[n + 1] = (char)('0' + khz / 100u % 10u);
	b[n + 2] = 0;
}

/* the typed digits as a frequency, once there are enough of them (or MENU): 0 = not yet, else kHz */
static uint32_t fe_khz(bool now)
{
	uint32_t v = 0;
	bool four = s_fe_n && s_fe[0] == '1';          /* 100.0-108.0 MHz: four digits, below: three */
	if (!now && s_fe_n < (four ? 4u : 3u))
		return 0;
	for (uint8_t i = 0; i < s_fe_n; i++)
		v = v * 10u + (uint32_t)(s_fe[i] - '0');
	while (s_fe_n && v < (four ? 1000u : 100u) && now) /* MENU early: 10 -> 100.0 */
		v *= 10u;
	return v * 100u;
}

static void fm_presets_draw(void)
{
	char b[12];
	gfx_text(&F_SMALLB, LIST_X + 8, LIST_Y + 12, "Presets", C_DIM);
	for (uint8_t i = 0; i < FM_PRESETS; i++) {
		int y = LIST_Y + 16 + i * 12;
		uint32_t k = FM_Preset(i);
		bool sel = i == s_fm_sel;
		if (sel)
			gfx_rrect(LIST_X + 3, y, 116, 12, 6, C_SEL);
		b[0] = (char)('1' + i);
		b[1] = 0;
		gfx_text(&F_SMALLB, LIST_X + 9, y + 9, b, C_PINK);
		if (k) {
			fm_text(b, k);
			wx_cat(b, " MHz");
			gfx_text(&F_BODY, LIST_X + 24, y + 9, b, C_TEXT);
			if (k == FM_Khz())
				gfx_text_r(&F_SMALL, LIST_X + 114, y + 9, "playing", C_GREEN);
		} else
			gfx_text(&F_BODY, LIST_X + 24, y + 9, "empty", C_DIM2);
	}
	gfx_text_c(&F_SMALL, 64, 116, WX_UP WX_DOWN " pick   MENU play", C_DIM2);
	UI_Hint("# save here   EXIT back");
}

static void fm_draw(void)
{
	uint8_t st = FM_State();
	const char *name = FM_Station();
	char b[24], f[12];
	int x;

	UI_Title("FM radio");
	gfx_rrect(LIST_X, LIST_Y, 122, 78, 12, C_CARD);
	if (s_fm_presets) {
		fm_presets_draw();
		return;
	}
	/* the pink tile; the station (RDS) or what it is doing; stereo and the level */
	gfx_tile(IC_NOTE, LIST_X + 7, LIST_Y + 7, 22, 14, C_PINK);
	if (name && st == FM_PLAY)
		gfx_text_fit(&F_ROW, LIST_X + 35, LIST_Y + 17, 80, name, C_TEXT);
	else
		gfx_text(&F_ROW, LIST_X + 35, LIST_Y + 17,
		         FM_Seeking() ? "Searching" : st == FM_PLAY ? "Playing" : st == FM_HELD ? "Radio first"
		         : st == FM_TX ? "Off for TX" : FM_Failed() ? "Didn't start" : "Off",
		         FM_Seeking() || st == FM_HELD ? C_ORANGE : st == FM_TX || (st == FM_OFF && FM_Failed()) ? C_RED : C_TEXT);
	if (st == FM_PLAY && !FM_Seeking()) {
		/* stereo (the pilot found) or mono, and the level in five bars (the receiver's reading, 0-60 as Open
		 * UV-5R Mini's FM radio scales it) */
		int r = FM_Rssi(), bars = r <= 0 ? 0 : r >= 60 ? 5 : (r * 5 + 30) / 60;
		x = gfx_text(&F_SMALLB, LIST_X + 35, LIST_Y + 28, FM_Stereo() ? "Stereo" : "Mono", FM_Stereo() ? C_GREEN : C_DIM);
		for (int i = 0; i < 5; i++)
			gfx_rrect(x + 5 + i * 4, LIST_Y + 28 - 3 - i * 2, 3, 3 + i * 2, 1, i < bars ? C_TEXT : C_SEL);
	} else if (st == FM_HELD)
		gfx_text(&F_SMALL, LIST_X + 35, LIST_Y + 28, "FM back 3 s after", C_DIM);
	/* the frequency, or what is being typed */
	if (s_fe_n) {
		uint8_t want = s_fe[0] == '1' ? 4u : 3u;
		uint8_t n = 0;
		for (uint8_t i = 0; i < want; i++) {
			if (i == want - 1u)
				f[n++] = '.';
			f[n++] = i < s_fe_n ? s_fe[i] : '-';
		}
		f[n] = 0;
		gfx_text(&F_SMALLB, LIST_X + 8, LIST_Y + 42, "Frequency", C_BLUE);
		x = gfx_text(&F_NUM, LIST_X + 8, LIST_Y + 64, f, C_TEXT);
	} else {
		fm_text(f, FM_Khz());
		x = 64 - (gfx_text_w(&F_NUM, f) + 4 + gfx_text_w(&F_SMALL, "MHz")) / 2;
		x = gfx_text(&F_NUM, x, LIST_Y + 62, f, st == FM_PLAY ? C_TEXT : C_DIM);
	}
	gfx_text(&F_SMALL, x + 4, LIST_Y + 62, "MHz", C_DIM);
	/* the presets, a row of five: pink = playing now, grey = kept, dark = empty */
	for (uint8_t i = 0; i < FM_PRESETS; i++) {
		uint32_t k = FM_Preset(i);
		int px = LIST_X + 12 + i * 21;
		uint16_t bg = k && k == FM_Khz() ? C_PINK : k ? C_SEL : C_CARD2;
		b[0] = (char)('1' + i);
		b[1] = 0;
		gfx_rrect(px, LIST_Y + 66, 16, 9, 4, bg);
		gfx_text_c(&F_TINY, px + 8, LIST_Y + 73, b, k ? C_TEXT : C_DIM2);
	}
	if (!UQ_FmLine(116))                   /* the RDS clock time and RadioText, when heard (uniq.c) */
		gfx_text_c(&F_SMALL, 64, 116, WX_UP WX_DOWN " seek   0-9 type 1007", C_DIM2);
	UI_Hint("MENU presets   0 off   EXIT");
}

static void fm_key(uint8_t k, bool lng, bool rpt)
{
	int d = digit_of(k);

	if (rpt)
		return;                       /* a held UP / DOWN doesn't start search after search */
	if (s_fm_presets) {
		switch (k) {
		case KEY_UP:   s_fm_sel = (uint8_t)((s_fm_sel + FM_PRESETS - 1u) % FM_PRESETS); break;
		case KEY_DOWN: s_fm_sel = (uint8_t)((s_fm_sel + 1u) % FM_PRESETS); break;
		case KEY_HASH:
			if (!lng) {
				FM_SavePreset(s_fm_sel);
				UI_Note("Preset saved", C_PINK);
			}
			break;
		case KEY_MENU:
			if (FM_Preset(s_fm_sel)) {
				FM_Tune(FM_Preset(s_fm_sel));
				s_fm_presets = false;
			} else
				UI_Note("Empty: # saves here", C_DIM);
			break;
		case KEY_EXIT: s_fm_presets = false; break;
		default:
			if (d >= 1 && d <= FM_PRESETS && FM_Preset((uint8_t)(d - 1))) {
				FM_Tune(FM_Preset((uint8_t)(d - 1)));
				s_fm_presets = false;
			}
			break;
		}
		return;
	}
	if (d >= 0) {                     /* typing a frequency */
		uint32_t khz;
		if (!s_fe_n && d == 0) {      /* (1.0.4) off, also when the side key has another job */
			FM_Stop();
			UI_Back();
			return;
		}
		s_fe[s_fe_n++] = (char)('0' + d);
		if ((khz = fe_khz(false)) != 0) {
			s_fe_n = 0;
			if (khz < 64000u || khz > 108000u)
				UI_Note("64-108 MHz", C_ORANGE);
			else
				FM_Tune(khz);
		}
		return;
	}
	switch (k) {
	case KEY_UP:   FM_Seek(1); break;
	case KEY_DOWN: FM_Seek(-1); break;
	case KEY_STAR: if (!lng) FM_Tune(FM_Khz() - 100u); break;
	case KEY_HASH: if (!lng) FM_Tune(FM_Khz() + 100u); break;
	case KEY_MENU:
		if (s_fe_n) {
			uint32_t khz = fe_khz(true);
			s_fe_n = 0;
			if (khz >= 64000u && khz <= 108000u)
				FM_Tune(khz);
			else
				UI_Note("64-108 MHz", C_ORANGE);
		} else {
			s_fm_presets = true;
			s_fm_sel = 0;
		}
		break;
	case KEY_EXIT:
		if (s_fe_n)
			s_fe_n = 0;
		else
			UI_Back();                /* FM goes on playing: the island shows it */
		break;
	default:
		break;
	}
}

/* ============================================================================================ dispatch */
/* ------------------------------------------------------------------------------------------- the TX range, chosen once
 * (0.1.1 review S1). The first start of 0.1.1 (a new install, an update from 0.1, settings reset: no valid range kept,
 * app.c) opens this before anything can transmit: Full factory range, Ham + GMRS or Listen only, this build's choice
 * preselected (Ham + GMRS, and Full only after its warning and MENU again). Nothing transmits until MENU (OK) keeps one (radio.c "Choose TX range"); EXIT does nothing
 * here. Settings > Transmit > TX range changes it later. */
static const uint8_t RS_RANGE[3] = { TXRANGE_FULL, TXRANGE_HAM, TXRANGE_LISTEN };
static uint8_t  s_rs_sel;
static uint32_t s_rs_warn;            /* the public build's warning before Full: when it was shown (| 1); 0 none */

static void rs_open(void)
{
	s_rs_sel = WX_TX_RANGE_DEFAULT == TXRANGE_FULL ? 0u : WX_TX_RANGE_DEFAULT == TXRANGE_LISTEN ? 2u : 1u;
	s_rs_warn = 0;
}

static void rs_draw(void)
{
	static const char *const NAME[3] = { "Full range", "Ham + GMRS", "Listen only" };
	static const char *const LINE1[3] = { "The factory limits:", "2 m, 70 cm and GMRS", "Nothing is sent" };
	static const char *const LINE2[3] = { "your licence decides", "1-7, 15-22 (Low)", "anywhere" };
	static const uint8_t ICON[3] = { IC_ANTENNA, IC_RADIO, IC_PHONES };
	static const uint16_t COL[3] = { C_ORANGE, C_GREEN, C_BLUE };
	bool warn = WX_PUBLIC && s_rs_warn && SYSTEM_Ms() - s_rs_warn <= 8000u;

	UI_Title("TX range");
	gfx_rrect(LIST_X, LIST_Y, 122, 3 * ROW_H, 10, C_CARD);
	for (int r = 0; r < 3; r++) {
		int y = LIST_Y + r * ROW_H;
		bool sel = r == s_rs_sel;
		if (sel)
			gfx_rrect(LIST_X + 1, y + (r == 0 ? 1 : 0), 120, ROW_H - 1, 8, C_SEL);
		else if (r > 0 && r - 1 != s_rs_sel)
			gfx_fill(LIST_X + 21, y, 98, 1, C_HAIR);
		gfx_tile(ICON[r], LIST_X + 4, y + 2, 13, 9, COL[r]);
		gfx_text_fit(gfx_text_w(&F_ROW, NAME[r]) <= 84 ? &F_ROW : &F_BODYB, LIST_X + 21, y + 12, 84, NAME[r], C_TEXT);
		if (sel)
			gfx_icon(IC_CHECK, 9, LIST_X + 108, y + 4, C_BLUE);
	}
	if (warn) {
		gfx_text_c(&F_BODYB, 64, LIST_Y + 3 * ROW_H + 13, "Full: your licence", C_ORANGE);
		gfx_text_c(&F_SMALL, 64, LIST_Y + 3 * ROW_H + 25, "decides. MENU again", C_DIM);
	} else {
		gfx_text_c(&F_SMALL, 64, LIST_Y + 3 * ROW_H + 13, LINE1[s_rs_sel], C_DIM);
		gfx_text_c(&F_SMALL, 64, LIST_Y + 3 * ROW_H + 25, LINE2[s_rs_sel], C_DIM);
	}
	UI_Hint(WX_UP WX_DOWN " choose   MENU OK");
}

static void rs_key(uint8_t k)
{
	if (k == KEY_UP || k == KEY_DOWN) {
		s_rs_sel = (uint8_t)((s_rs_sel + (k == KEY_DOWN ? 1u : 2u)) % 3u);
		s_rs_warn = 0;
	} else if (k == KEY_MENU) {
		uint8_t want = RS_RANGE[s_rs_sel];
		if (WX_PUBLIC && want == TXRANGE_FULL && (!s_rs_warn || SYSTEM_Ms() - s_rs_warn > 8000u)) {
			s_rs_warn = SYSTEM_Ms() | 1u;           /* a public build: the warning first, then MENU again */
			return;
		}
		APP_RangeChosen(want);
		UI_Go(SCR_MAIN);
	}
}

void APPS_Open(Screen_t s)
{
	if (APPS3_Open(s))                     /* the apps of 0.1.2 (apps3.c) */
		return;
	switch (s) {
	case SCR_CHANNELS: chl_open(); break;
	case SCR_SCAN:     s_was_paused = false; if (!SCAN_On()) SCAN_Start(gActive); break;
	case SCR_WEATHER:  SCAN_Stop(); FM_Stop(); s_wx = gX.wx_ch; wx_tune(); break;
	case SCR_SMETER:   s_peak = -140; s_tf_n = 0; break;
	case SCR_SIGNAL:   s_sg_n = 0; s_tf_n = 0; break;
	case SCR_SETTINGS: list_root(s, &P_ROOT); break;
	case SCR_TOOLS:    list_root(s, &P_TOOLS); break;
	case SCR_ABOUT:    list_open(&P_ABOUT); s_credits = false; s_cr_top = 0; break;
	case SCR_KEYTEST:  s_kt_last = 0xFF; s_kt_exit = 0; break;
	case SCR_FM:       s_fe_n = 0; s_fm_presets = false; if (!FM_On()) FM_Start(); break;
	case SCR_RANGE:    rs_open(); break;
	case SCR_ZONES:    ZUI_Open(); break;
	default:           if (!UQ_Open(s)) APPS2_Open(s); break;
	}
}

void APPS_Close(Screen_t s)
{
	if (APPS3_Close(s))
		return;
	switch (s) {
	case SCR_WEATHER:
		WR_Monitor(false);
		gListen = gActive;
		APP_Retune();
		break;
	case SCR_LIGHT:
		if (s_lmode >= 2)
			APPS_LightOff();
		break;
	case SCR_SETTINGS:
		APP_SaveNow();
		break;
	case SCR_ZONES:
		ZUI_Close();
		break;
	default:
		if (!UQ_Close(s))
			APPS2_Close(s);
		break;
	}
}

void APPS_Draw(Screen_t s)
{
	if (APPS3_Draw(s))
		return;
	switch (s) {
	case SCR_CHANNELS: chl_draw(); break;
	case SCR_SCAN:     scan_draw(); break;
	case SCR_WEATHER:  wx_draw(); break;
	case SCR_SMETER:   sm_draw(); break;
	case SCR_SIGNAL:   sg_draw(); break;
	case SCR_LIGHT:    li_draw(); break;
	case SCR_SETTINGS:
	case SCR_TOOLS:
		list_draw(s_pg == &P_CHANNEL ? (gActive ? "Channel B" : "Channel A") : 0);
		if (s_pg == &P_CTCSS || s_pg == &P_DCS)
			tn_live();
		break;
	case SCR_ABOUT:    if (s_credits) credits_draw(); else list_draw(0); break;
	case SCR_KEYTEST:  kt_draw(); break;
	case SCR_BATTERY:  batt_draw(); break;
	case SCR_FM:       fm_draw(); break;
	case SCR_RANGE:    rs_draw(); break;
	case SCR_ZONES:    ZUI_Draw(); break;
	default:           if (!UQ_Draw(s)) APPS2_Draw(s); break;
	}
}

/* (0.2.0) the row chosen and its value, for the talking radio (talk.c); 0: no list shown */
const char *APPS_Speak(char *v)
{
	const Screen_t scr = UI_Now();
	const Row *w;
	if ((scr != SCR_SETTINGS && scr != SCR_TOOLS && scr != SCR_ABOUT) || !s_pg || (scr == SCR_ABOUT && s_credits))
		return 0;
	w = &s_pg->rows[s_sel];
	v[0] = 0;
	if (w->kind == R_SW)
		wx_strcpy(v, s_pg->sw(s_sel) ? "on" : "off", 8);
	else if (s_pg->value)
		s_pg->value(s_sel, v);
	return w->label;
}

bool APPS_OnTones(void) { return UI_Now() == SCR_SETTINGS && (s_pg == &P_CTCSS || s_pg == &P_DCS); }

uint16_t APPS_Every(Screen_t s)
{
	if (s == SCR_SETTINGS && (s_pg == &P_CTCSS || s_pg == &P_DCS))
		return 200;                          /* (0.1.7) the live line under the tones */
	if (s == SCR_SETTINGS && s_pg == &P_RELAY)
		return 500;                          /* (0.2.0) the relay's counts */
	uint16_t e = APPS3_Every(s);
	if (e)
		return e;
	switch (s) {
	case SCR_KEYTEST: return 50;
	case SCR_BATTERY: return 1000;
	case SCR_FM:      return FM_Seeking() ? 100 : 250;
	case SCR_RANGE:   return 500;
	case SCR_ZONES:   return ZUI_Every();
	case SCR_SETTINGS:
	case SCR_TOOLS:
	case SCR_ABOUT:
	case SCR_CHANNELS: return 500;
	default:          return UQ_Every(s) ? UQ_Every(s) : s >= SCR_TEXT ? APPS2_Every(s) : 100;
	}
}

void APPS_Tick(Screen_t s)
{
	if (APPS3_Tick(s))
		return;
	switch (s) {
	case SCR_SCAN:   sc_note_found(); break;
	case SCR_LIGHT:  li_tick(); break;
	case SCR_SETTINGS:
		if (APPS_OnTones() && gListen != gActive)
			DW_Reset();                  /* (0.1.7) dual watch was on the other side: back to this one */
		break;
	case SCR_SIGNAL: sg_tick(); break;
	case SCR_ZONES:  ZUI_Tick(); break;
	default:         if (!UQ_Tick(s)) APPS2_Tick(s); break;
	}
}

void APPS_Key(Screen_t s, uint8_t k, bool lng, bool rpt)
{
	if (APPS3_Key(s, k, lng, rpt))
		return;
	switch (s) {
	case SCR_FM:       fm_key(k, lng, rpt); return;
	case SCR_RANGE:    rs_key(k); return;
	case SCR_ZONES:    ZUI_Key(k, lng, rpt); return;
	case SCR_CHANNELS: chl_key(k); break;
	case SCR_SCAN:     scan_key(k); break;
	case SCR_WEATHER:  wx_key(k); break;
	case SCR_SMETER:
	case SCR_SIGNAL:   fe_key(k, lng, rpt); return;
	case SCR_BATTERY:  if (k == KEY_EXIT) UI_Back(); break;
	case SCR_LIGHT:    li_key(k); break;
	case SCR_SETTINGS:
	case SCR_TOOLS:
		if (!list_key(k))
			UI_Back();
		break;
	case SCR_ABOUT:
		if (s_credits) {
			if (k == KEY_UP && s_cr_top)
				s_cr_top--;
			else if (k == KEY_DOWN && s_cr_top + CR_ROWS < cr_count())
				s_cr_top++;
			else if (k == KEY_EXIT)
				s_credits = false;
		} else if (k == KEY_MENU && s_sel == AB_CREDITS) {
			s_credits = true;
			s_cr_top = 0;
		} else if (!list_key(k))
			UI_Back();
		break;
	case SCR_KEYTEST:  kt_key(k); break;
	default:           if (!UQ_Key(s, k, lng, rpt)) APPS2_Key(s, k, lng, rpt); break;
	}
}
