/* WaveX Mini / wavexradio.com: DOCTOR: a check-up of the radio as it is set now (the rules: docl.c), one finding a page,
 * the worst first. MENU puts it right, or opens the setting it is about. Our own code; nothing here transmits. */
#include "wavex/ext.h"
#include "wavex/docl.h"
#include "wavex/rptfind.h"
#include "wavex/uniq.h"
#include "wavex/zui.h"
#include "driver/bk4819.h"
#include "driver/extflash.h"
#include "driver/keyboard.h"
#include "driver/system.h"
#include "radio/tones.h"
#include "store/calib.h"
#include "store/channels.h"
#include "store/settings.h"

static uint8_t s_sel;

static void gather(DocIn *in)
{
	const WxSide *d = &gSide[gActive];
	WxTune t = d->t;
	uint8_t b = 0;

	/* as it is set, before Reverse and Talkaround (they are findings of their own) */
	if (gWxReverse && t.tx) {
		uint32_t f = t.rx;
		t.rx = t.tx;
		t.tx = f;
	}
	if (d->mode == MODE_CH && APP_MemoryOk())
		EXTFLASH_Read((uint32_t)d->ch * CHANNEL_SIZE + 15u, &b, 1);
	in->mem = APP_MemoryOk();
	in->calib = CALIB_Present();
	in->range_set = gOwn.range_set != 0;
	in->listen = WR_TxRange() == TXRANGE_LISTEN;
	in->rx_only = d->rx_only || !d->t.tx;
	in->tx_ok = WR_TxRefusal(&d->t) == 0;
	in->batt_empty = BATT_Empty();
	in->batt = BATT_Percent();
	in->volume = gWxVolume;
	in->squelch = d->t.squelch;
	in->lock = gLocked;
	in->scan = SCAN_On();
	in->reverse = gWxReverse;
	in->talkaround = gWxTalkaround;
	in->bcl = gStock.raw[SET_BCL] != 0;
	in->bcl_ch = d->mode == MODE_CH && b != 0xFF && (b & 8u);
	in->monitor = WR_MonitorOn();
	in->pttb_fn = KEYS_Fn(KEYF_PTTB) != KF_DEFAULT;
	in->dual = gStock.raw[SET_DUAL_WATCH] != 0;
	in->low_power = d->t.power != 0;
	in->receipts = gTxr.receipts;
	in->call = gTxr.call[0] != 0;
	in->light_always = gStock.raw[SET_BACKLIGHT] == 0 || gStock.raw[SET_BACKLIGHT] > 4;
	in->bt = PHONE_On();
	in->rx = t.rx;
	in->tx = gWxTalkaround ? 0 : t.tx;             /* Talkaround hides the split: only its own finding */
	in->rx_tone = t.rx_tone;
	in->tx_tone = t.tx_tone;
}

/* what MENU does about it, in this case (a VFO is put right here; a channel is only changed in its own menu) */
static const char *fix_text(uint8_t id)
{
	bool ch = gSide[gActive].mode == MODE_CH;
	switch (id) {
	case DC_RXTONE:   return ch ? "Tone page" : "Remove it";
	case DC_NOOFFSET: return ch ? "Channel menu" : "Add the offset";
	case DC_LOWPOWER: return ch ? "Channel menu" : "Set High";
	default:          return DOC_TEXT[id].fix;
	}
}

static void call_done(void) { TXR_SaveSoon(); }

static void squelch3(void)
{
	gStock.raw[SET_SQUELCH] = 3;
	APP_SideChanged(0);
	APP_SideChanged(1);
}

static void fix(uint8_t id)
{
	WxSide *d = &gSide[gActive];
	bool ch = d->mode == MODE_CH;
	const char *say = "Done";

	switch (id) {
	case DC_NORANGE:
	case DC_LISTEN:     APPS_SettingsAt(AS_TXRANGE); return;
	case DC_NOTX:       APPS_SettingsAt(AS_BANDS); return;
	case DC_PTTB:       APPS_SettingsAt(AS_KEYS); return;
	case DC_RECEIPTS:   APPS_SettingsAt(AS_RECEIPTS); return;
	case DC_RPT_NOTONE: APPS_SettingsAt(AS_CTCSS); return;
	case DC_BCL_CH:     ZUI_Menu(-1); return;
	case DC_BT:         UI_Open(SCR_PHONE); return;
	case DC_NOCALL:     APPS2_Edit("Call sign", gTxr.call, TXR_CALL_MAX, ED_CALL, call_done); return;
	case DC_RXTONE:
		if (ch) {
			APPS_SettingsAt(TONE_Kind(d->t.rx_tone) == TONE_CTCSS ? AS_CTCSS : AS_DCS);
			return;
		}
		APP_SetTones(gActive, 0, d->tx_tone);
		say = "Receive tone off";
		break;
	case DC_NOOFFSET: {
		int32_t o = RF_PlanOffset(d->t.rx);
		if (ch) {
			ZUI_Menu(-1);
			return;
		}
		d->shift = o > 0 ? 1 : -1;
		d->offset = (uint32_t)(o > 0 ? o : -o);
		APP_SideChanged(gActive);
		say = "Offset added";
		break;
	}
	case DC_LOWPOWER:
		if (ch) {
			ZUI_Menu(-1);
			return;
		}
		d->power = 0;
		APP_SideChanged(gActive);
		say = "Power: High";
		break;
	case DC_VOL0:
		gWxVolume = 10;
		BK4819_SetVolume(gWxVolume);
		break;
	case DC_SQ_HIGH:
	case DC_SQ0:        squelch3(); say = "Squelch 3"; break;
	case DC_LOCK:       APP_SetLocked(false); say = "Keys unlocked"; break;
	case DC_SCAN:       SCAN_Stop(); say = "Scan stopped"; break;
	case DC_REVERSE:
	case DC_TALKAROUND:
		gWxReverse = gWxTalkaround = false;
		APP_SideChanged(0);
		APP_SideChanged(1);
		break;
	case DC_BCL:        gStock.raw[SET_BCL] = 0; break;
	case DC_MONITOR:    WR_Monitor(false); break;
	case DC_DUAL:       gStock.raw[SET_DUAL_WATCH] = 0; DW_Reset(); break;
	case DC_DRAIN:      gStock.raw[SET_BACKLIGHT] = 2; break;
	default:            return;
	}
	APP_SaveSoon();
	UI_Note(say, C_GREEN);
}

static void d_open(void) { s_sel = 0; }

static void d_draw(void)
{
	uint8_t id[DC_COUNT], n;
	DocIn in;
	char b[64], t[12];

	gather(&in);
	n = DOC_Run(&in, id);
	UI_Title("Doctor");
	if (!n) {
		gfx_rrect(3, 31, 122, 86, 12, C_CARD);
		gfx_disc16(64 * 16, 55 * 16, 15 * 16, C_GREEN);
		gfx_line16(57 * 16, 55 * 16, 62 * 16, 60 * 16, 44, C_WHITE);
		gfx_line16(62 * 16, 60 * 16, 71 * 16, 50 * 16, 44, C_WHITE);
		gfx_text_c(&F_ROW, 64, 87, "All good", C_TEXT);
		gfx_text_c(&F_SMALL, 64, 100, "Still can't talk to someone?", C_DIM);
		gfx_text_c(&F_SMALL, 64, 111, "Hold their radio close by:", C_DIM);
		UI_Hint("MENU can't talk?   EXIT");
		return;
	}
	if (s_sel >= n)
		s_sel = (uint8_t)(n - 1u);
	{
		const DocText *x = &DOC_TEXT[id[s_sel]];
		const char *title = x->title, *why = x->why, *f = fix_text(id[s_sel]);
		uint16_t col = x->level == 2 ? C_RED : x->level == 1 ? C_ORANGE : C_BLUE;

		if (id[s_sel] == DC_NOTX) {
			const char *r = WR_TxRefusal(&gSide[gActive].t);
			wx_strcpy(b, r ? r : "", sizeof b);
			if (!r)
				why = "";
			else {
				wx_cat(b, ": PTT does nothing on this frequency.");
				why = b;
			}
		} else if (id[s_sel] == DC_RXTONE) {
			TONE_Format(t, in.rx_tone);
			wx_strcpy(b, "Receive tone ", sizeof b);
			wx_cat(b, t);
			title = b;
		} else if (id[s_sel] == DC_NOMEM) {
			uint32_t fid = APP_MemoryId();
			wx_strcpy(b, "Memory ID ", sizeof b);
			for (int k = 0; k < 6; k++)
				b[10 + k] = "0123456789ABCDEF"[(fid >> (20 - 4 * k)) & 15u];
			b[16] = 0;
			title = b;
		}
		gfx_rrect(3, 31, 122, 86, 12, C_CARD);
		gfx_rrect(9, 36, 15, 15, 7, col);
		if (x->level)
			gfx_text_c(&F_ROW, 17, 47, "!", C_WHITE);
		else
			gfx_text_c(&F_ROW, 17, 47, "i", C_WHITE);
		gfx_text_fit(gfx_text_w(&F_ROW, title) <= 92 ? &F_ROW : gfx_text_w(&F_BODYB, title) <= 92 ? &F_BODYB : &F_SMALLB,
		             29, 47, 93, title, C_TEXT);
		UQ_Lines(&F_SMALL, 10, 62, 110, 10, why, C_DIM, 4);
		if (f) {
			gfx_rrect(10, 95, 108, 17, 7, C_BLUE);
			gfx_text_c(&F_BODYB, 64, 107, f, C_WHITE);
		} else
			gfx_text(&F_SMALL, 10, 108, "Nothing to press for this", C_DIM2);
		wx_dec(b, s_sel + 1u, 0);
		wx_cat(b, "/");
		wx_dec(b + wx_strlen(b), n, 0);
		gfx_text_r(&F_SMALLB, 122, 25, b, C_DIM);
	}
	UI_Hint(fix_text(id[s_sel]) ? WX_UP WX_DOWN " next   MENU do it" : WX_UP WX_DOWN " next   EXIT back");
}

static void d_key(uint8_t k, bool lng, bool rpt)
{
	uint8_t id[DC_COUNT], n;
	DocIn in;

	(void)lng;
	(void)rpt;
	if (k == KEY_EXIT) {
		UI_Back();
		return;
	}
	gather(&in);
	n = DOC_Run(&in, id);
	if (!n) {
		if (k == KEY_MENU)
			UI_Go(SCR_MATCH);
		return;
	}
	if (s_sel >= n)
		s_sel = (uint8_t)(n - 1u);
	if (k == KEY_DOWN)
		s_sel = (uint8_t)((s_sel + 1u) % n);
	else if (k == KEY_UP)
		s_sel = (uint8_t)((s_sel + n - 1u) % n);
	else if (k == KEY_MENU)
		fix(id[s_sel]);
}

const ExtApp X_DOCTOR = { SCR_DOCTOR, false, d_open, 0, d_draw, 0, d_key, 500 };
