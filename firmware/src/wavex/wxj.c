/* WaveX Mini / wavexradio.com: journaled sector writes and the channel record save (wxj.h). Our own code. */
#include "wavex/wxj.h"
#include "wavex/wx.h"
#include "wavex/zone.h"
#include "app/scratch.h"
#include "driver/extflash.h"
#include "driver/system.h"
#include "store/channels.h"

#define PAGE 256u

static const uint8_t CLAIM[4] = { 'W', 'X', 'J', 'C' };
static const uint8_t RECORD[4] = { 'W', 'X', 'J', '1' };
static bool s_pending;

uint32_t XJ_Crc32(uint32_t crc, const uint8_t *p, uint32_t n)     /* CRC-32 (IEEE, reflected), bit by bit */
{
	crc = ~crc;
	while (n--) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++)
			crc = crc >> 1 ^ (0xEDB88320u & (0u - (crc & 1u)));
	}
	return ~crc;
}

static uint32_t crc_flash(uint32_t a)
{
	uint8_t b[64];
	uint32_t c = 0;

	for (uint32_t i = 0; i < XJ_SECTOR; i += sizeof b) {
		EXTFLASH_Read(a + i, b, sizeof b);
		c = XJ_Crc32(c, b, sizeof b);
	}
	return c;
}

static bool all_ff(const uint8_t *p, uint32_t n)
{
	while (n--)
		if (*p++ != 0xFF)
			return false;
	return true;
}

static bool blank(uint32_t a)                              /* a whole sector erased */
{
	uint8_t b[64];

	for (uint32_t i = 0; i < XJ_SECTOR; i += sizeof b) {
		EXTFLASH_Read(a + i, b, sizeof b);
		if (!all_ff(b, sizeof b))
			return false;
	}
	return true;
}

static bool same_flash(uint32_t a, const uint8_t *img)
{
	uint8_t b[64];

	for (uint32_t i = 0; i < XJ_SECTOR; i += sizeof b) {
		EXTFLASH_Read(a + i, b, sizeof b);
		for (unsigned k = 0; k < sizeof b; k++)
			if (b[k] != img[i + k])
				return false;
	}
	return true;
}

/* a channel sector, or the zone table: nothing else is ever written here */
static bool target_ok(uint32_t t)
{
	return !(t & (XJ_SECTOR - 1u)) && (t + XJ_SECTOR <= 0x8000u || t == XJ_ZONES_AT);
}

static bool battery_low(void)
{
	uint16_t cv = BATT_CentiVolts();

	if (!cv)                           /* no reading yet (start-up): one now */
		cv = BATT_ReadNow();
	return cv >= FLAT_MIN_CV && cv <= FLAT_CV;
}

/* ------------------------------------------------------------------------------------------- the log */
static uint32_t u32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

static bool rec_ok(const uint8_t *r, const uint8_t *magic)
{
	uint16_t c = ZN_Crc16(0, r, 60);

	return r[0] == magic[0] && r[1] == magic[1] && r[2] == magic[2] && r[3] == magic[3] && r[4] == 1
	       && (uint16_t)(r[60] | r[61] << 8) == c;
}

static void make(uint8_t *r, const uint8_t *magic, uint32_t target, uint32_t cnew, uint32_t cold)
{
	static const char TEXT[] = "WaveX journal";
	uint16_t c;

	for (unsigned i = 0; i < XJ_SLOT; i++)
		r[i] = 0xFF;
	for (unsigned i = 0; i < 4; i++)
		r[i] = magic[i];
	r[4] = 1;
	r[5] = r[6] = r[7] = 0;
	put32(r + 8, target);
	put32(r + 12, cnew);
	put32(r + 16, cold);
	for (unsigned i = 0; i < sizeof TEXT - 1u; i++)
		r[24 + i] = (uint8_t)TEXT[i];
	c = ZN_Crc16(0, r, 60);
	r[60] = (uint8_t)c;
	r[61] = (uint8_t)(c >> 8);
}

static int claim(void)
{
	uint8_t r[XJ_SLOT];

	make(r, CLAIM, 0, 0, 0);
	return EXTFLASH_Program(XJ_LOG, r, XJ_SLOT) ? XJ_FAILED : XJ_OK;
}

/* the log's first slot: blank, or a claim a power cut stopped half way (programming only clears bits, so every bit
 * the claim clears that is clear is one of them): programmed again it is whole */
static bool claim_started(const uint8_t *r)
{
	uint8_t c[XJ_SLOT];

	make(c, CLAIM, 0, 0, 0);
	for (unsigned i = 0; i < XJ_SLOT; i++)
		if ((r[i] & c[i]) != c[i])
			return false;
	return true;
}

uint8_t XJ_Owner(void)
{
	uint8_t r[XJ_SLOT], b[XJ_SLOT];

	EXTFLASH_Read(XJ_LOG, r, sizeof r);
	if (rec_ok(r, CLAIM))
		return XJO_OURS;
	if (!claim_started(r) || !blank(XJ_IMAGE))
		return XJO_FOREIGN;
	for (unsigned s = 1; s < XJ_SLOTS; s++) {
		EXTFLASH_Read(XJ_LOG + s * XJ_SLOT, b, sizeof b);
		if (!all_ff(b, sizeof b))
			return XJO_FOREIGN;
	}
	return XJO_FREE;
}

/* the newest record (its slot, its bytes in r), -1 if none */
static int newest(uint8_t *r)
{
	uint8_t b[XJ_SLOT];
	int at = -1;

	for (unsigned s = 1; s < XJ_SLOTS; s++) {
		EXTFLASH_Read(XJ_LOG + s * XJ_SLOT, b, sizeof b);
		if (rec_ok(b, RECORD)) {
			at = (int)s;
			for (unsigned i = 0; i < XJ_SLOT; i++)
				r[i] = b[i];
		}
	}
	return at;
}

static int free_slot(void)
{
	uint8_t b[XJ_SLOT];

	for (unsigned s = 1; s < XJ_SLOTS; s++) {
		EXTFLASH_Read(XJ_LOG + s * XJ_SLOT, b, sizeof b);
		if (all_ff(b, sizeof b))
			return (int)s;
	}
	return -1;
}

static int mark_done(int slot)
{
	static const uint8_t DONE = 0x00;
	return EXTFLASH_Program(XJ_LOG + (uint32_t)slot * XJ_SLOT + 62u, &DONE, 1) ? XJ_FAILED : XJ_OK;
}

/* the image into the target: erased, then its pages from the second on, the first (the zone table's header) last, so
 * a sector cut short never holds a header over half a table */
static int copy_in(uint32_t target)
{
	uint8_t b[PAGE];

	if (EXTFLASH_Erase4K(target))
		return XJ_FAILED;
	for (uint32_t k = 1; k <= XJ_SECTOR / PAGE; k++) {
		uint32_t off = (k % (XJ_SECTOR / PAGE)) * PAGE;
		EXTFLASH_Read(XJ_IMAGE + off, b, PAGE);
		if (!all_ff(b, PAGE) && EXTFLASH_Program(target + off, b, PAGE))
			return XJ_FAILED;
		SYSTEM_WatchdogClear();
	}
	return XJ_OK;
}

/* ------------------------------------------------------------------------------------------- recovery */
bool XJ_Pending(void) { return s_pending; }

int XJ_Recover(void)
{
	uint8_t r[XJ_SLOT];
	uint32_t target, cnew, cold, now;
	int slot;

	s_pending = false;
	if (!EXTFLASH_IdOk(EXTFLASH_ReadId()))
		return XJ_NOCHIP;
	if (XJ_Owner() != XJO_OURS)
		return XJ_OK;
	slot = newest(r);
	if (slot < 0 || r[62] == 0x00)
		return XJ_OK;
	target = u32(r + 8);
	cnew = u32(r + 12);
	cold = u32(r + 16);
	if (!target_ok(target) || crc_flash(XJ_IMAGE) != cnew)
		return mark_done(slot);          /* never so: the image is whole and read back before its record is written */
	s_pending = true;
	if (battery_low() || APP_Transmitting())
		return XJ_BATTERY;               /* later: the next start, or before the next write */
	now = crc_flash(target);
	/* finished unless the sector already holds the new contents, or it is the zone table and holds a whole table that
	 * isn't the one this write replaced (one written over the cable since, under another firmware): that one stays */
	if (now != cnew && !(target == XJ_ZONES_AT && now != cold && ZN_SectorIsTable())) {
		if (copy_in(target) || crc_flash(target) != cnew)
			return XJ_FAILED;
	}
	if (mark_done(slot))
		return XJ_FAILED;
	s_pending = false;
	return XJ_OK;
}

/* ------------------------------------------------------------------------------------------- writing */
int XJ_Take(void)
{
	if (!EXTFLASH_IdOk(EXTFLASH_ReadId()))
		return XJ_NOCHIP;
	if (battery_low())
		return XJ_BATTERY;
	if (APP_Transmitting())
		return XJ_SENDING;
	if (EXTFLASH_Erase4K(XJ_IMAGE) || EXTFLASH_Erase4K(XJ_LOG) || claim())
		return XJ_FAILED;
	s_pending = false;
	return XJ_OK;
}

int XJ_Write(uint32_t target, const uint8_t *img)
{
	uint8_t r[XJ_SLOT];
	uint32_t cnew, cold;
	int slot, err;

	if (!target_ok(target))
		return XJ_TARGET;
	if (!EXTFLASH_IdOk(EXTFLASH_ReadId()))
		return XJ_NOCHIP;
	if (battery_low())
		return XJ_BATTERY;
	if (APP_Transmitting())
		return XJ_SENDING;
	err = XJ_Recover();                  /* a write a power cut stopped comes first */
	if (err)
		return err;
	switch (XJ_Owner()) {
	case XJO_FOREIGN:
		return XJ_FOREIGN;
	case XJO_FREE:
		if (claim())
			return XJ_FAILED;
		break;
	default:
		break;
	}
	cnew = XJ_Crc32(0, img, XJ_SECTOR);
	cold = crc_flash(target);
	if (cold == cnew && same_flash(target, img))
		return XJ_OK;                    /* already so: nothing written */
	slot = free_slot();
	if (EXTFLASH_Erase4K(XJ_IMAGE))
		return XJ_FAILED;
	if (slot < 0) {                      /* the log is full: started again (nothing is pending now) */
		if (EXTFLASH_Erase4K(XJ_LOG) || claim())
			return XJ_FAILED;
		slot = 1;
	}
	for (uint32_t off = 0; off < XJ_SECTOR; off += PAGE) {
		if (!all_ff(img + off, PAGE) && EXTFLASH_Program(XJ_IMAGE + off, img + off, PAGE))
			return XJ_FAILED;
		SYSTEM_WatchdogClear();
	}
	if (crc_flash(XJ_IMAGE) != cnew)
		return XJ_FAILED;
	make(r, RECORD, target, cnew, cold);
	if (EXTFLASH_Program(XJ_LOG + (uint32_t)slot * XJ_SLOT, r, XJ_SLOT))
		return XJ_FAILED;
	s_pending = true;                    /* from here a cut ends new: XJ_Recover finishes it */
	if (copy_in(target) || crc_flash(target) != cnew)
		return XJ_FAILED;
	if (mark_done(slot))
		return XJ_FAILED;
	s_pending = false;
	return XJ_OK;
}

int XJ_PutRecord(uint16_t n, const uint8_t rec[32])
{
	uint32_t a = (uint32_t)n * CHANNEL_SIZE, base = a & ~(XJ_SECTOR - 1u);

	if (n >= CHANNEL_COUNT)
		return XJ_TARGET;
	EXTFLASH_Read(base, gScratch, XJ_SECTOR);
	for (unsigned i = 0; i < CHANNEL_SIZE; i++)
		gScratch[a - base + i] = rec[i];
	return XJ_Write(base, gScratch);
}

const char *XJ_Why(int err)
{
	switch (err) {
	case XJ_OK:      return "Saved";
	case XJ_NOCHIP:  return "No memory chip";
	case XJ_BATTERY: return "Battery low: not saved";
	case XJ_SENDING: return "Sending: not saved";
	case XJ_FOREIGN: return "Journal area in use";
	case XJ_TARGET:  return "Not allowed";
	default:         return "Save failed";
	}
}
