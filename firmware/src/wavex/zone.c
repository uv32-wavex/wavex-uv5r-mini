/* WaveX Mini / wavexradio.com: zones (zone.h). Our own code, written from the MMZ1 v1 layout as Open UV-5R Mini's
 * store/zones.h and MM9PDY's published zones guide describe it. */
#include "wavex/zone.h"
#include "wavex/wx.h"
#include "wavex/wxj.h"
#include "app/scratch.h"
#include "driver/extflash.h"
#include "store/channels.h"

uint8_t gZone[2];
static uint8_t  s_state, s_count, s_hide;
static uint16_t s_gen;                /* the table's generation: its CRC, 0 -> 1, 0xFFFF -> 0xFFFE */
static bool     s_sets;               /* Codeplug Studio's scan sets (MMZS v1) for this table */
static uint32_t s_kind1;              /* bit z - 1: zone z has a set of its own (kind 1); else every member scans */
static uint8_t  s_sc_zone;            /* the zone whose first bit in the sets is s_sc_off (0: not worked out) */
static uint16_t s_sc_off;

#define STREAM_A   0x040u             /* the scan-set stream: its first 448 bytes here ... */
#define STREAM_B   0x380u             /* ... the last 128 here */
#define STREAM_CUT 448u
#define SET_BITS   ((ZN_STREAM_LEN - 22u) * 8u)

uint16_t ZN_Crc16(uint16_t crc, const uint8_t *p, uint32_t n)     /* CRC-16/XMODEM */
{
	while (n--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++)
			crc = (uint16_t)(crc & 0x8000u ? (uint32_t)crc << 1 ^ 0x1021u : (uint32_t)crc << 1);
	}
	return crc;
}

static uint16_t gen_of(uint16_t crc) { return crc == 0 ? 1u : crc == 0xFFFFu ? 0xFFFEu : crc; }

static bool name_ok(const uint8_t *p)           /* 1-12 printable characters, then zeros (Open's and Studio's rule) */
{
	unsigned n = 0;

	while (n < ZN_NAME_LEN && p[n] >= 0x20 && p[n] <= 0x7E)
		n++;
	if (!n)
		return false;
	for (unsigned i = n; i < ZN_NAME_LEN; i++)
		if (p[i])
			return false;
	return true;
}

static bool pad_ok(const uint8_t *bm)           /* channel 999's bit and the 3 spare bytes: 0 */
{
	return !(bm[124] & 0x80u) && !bm[125] && !bm[126] && !bm[127];
}

static bool head_ok(const uint8_t *h)
{
	return h[0] == 'M' && h[1] == 'M' && h[2] == 'Z' && h[3] == '1' && h[4] == 1 && h[5] <= ZN_MAX && !h[6]
	       && (unsigned)(h[8] | h[9] << 8) == ZN_SLOTS;
}

static uint16_t popcount(const uint8_t *bm)
{
	uint16_t c = 0;

	for (unsigned i = 0; i < ZN_BITS_LEN; i++)
		for (uint8_t v = bm[i]; v; v &= (uint8_t)(v - 1u))
			c++;
	return c;
}

static bool bit(const uint8_t *bm, unsigned n) { return bm[n >> 3] >> (n & 7u) & 1u; }

bool ZN_ImageOk(const uint8_t *s, uint8_t *count)
{
	uint16_t crc;

	if (!head_ok(s))
		return false;
	crc = ZN_Crc16(0, s, 62);
	for (unsigned z = 0; z < s[5]; z++) {
		if (!name_ok(s + ZN_NAMES_OFF + 16u * z))
			return false;
		crc = ZN_Crc16(crc, s + ZN_NAMES_OFF + 16u * z, 16);
	}
	for (unsigned z = 0; z < s[5]; z++) {
		if (!pad_ok(s + ZN_BITS_OFF + ZN_BITS_LEN * z))
			return false;
		crc = ZN_Crc16(crc, s + ZN_BITS_OFF + ZN_BITS_LEN * z, ZN_BITS_LEN);
	}
	if (crc != (uint16_t)(s[62] | s[63] << 8))
		return false;
	if (count)
		*count = s[5];
	return true;
}

/* the same, on the flash (the reader's rules as Open UV-5R Mini's ZONES_Check and Studio's decoder) */
static bool flash_table(uint8_t *count, uint16_t *crc_out)
{
	uint8_t b[ZN_BITS_LEN];
	uint16_t crc;
	unsigned n;

	EXTFLASH_Read(ZN_ADDR, b, 64);
	if (!head_ok(b))
		return false;
	n = b[5];
	crc = ZN_Crc16(0, b, 62);
	*crc_out = (uint16_t)(b[62] | b[63] << 8);
	for (unsigned z = 0; z < n; z++) {
		EXTFLASH_Read(ZN_ADDR + ZN_NAMES_OFF + 16u * z, b, 16);
		if (!name_ok(b))
			return false;
		crc = ZN_Crc16(crc, b, 16);
	}
	for (unsigned z = 0; z < n; z++) {
		EXTFLASH_Read(ZN_ADDR + ZN_BITS_OFF + ZN_BITS_LEN * z, b, ZN_BITS_LEN);
		if (!pad_ok(b))
			return false;
		crc = ZN_Crc16(crc, b, ZN_BITS_LEN);
	}
	if (crc != *crc_out)
		return false;
	*count = (uint8_t)n;
	return true;
}

bool ZN_SectorIsTable(void)
{
	uint8_t n;
	uint16_t c;
	return flash_table(&n, &c);
}

static bool flash_blank(void)
{
	uint8_t b[64];

	for (uint32_t i = 0; i < 0x1000u; i += sizeof b) {
		EXTFLASH_Read(ZN_ADDR + i, b, sizeof b);
		for (unsigned k = 0; k < sizeof b; k++)
			if (b[k] != 0xFF)
				return false;
	}
	return true;
}

/* ------------------------------------------------------------------------------------------- the scan sets (MMZS v1)
 * stream bytes: 0-3 "MMZS", 4 version 1, 5 the zone count, 6 flags 0, 7 0, 8-9 the table's generation, 10-11 L,
 * 12-13 0, 14-15 CRC-16/XMODEM of bytes 0-13 and 16 on, 16-21 two bits a zone (0: every member scans, 1: a set of its
 * own), 22 on: L bytes, a bit a member of each kind-1 zone in turn, members in channel order; spare bits 0 */
static void stream_of(const uint8_t *sec, uint8_t *st)
{
	for (unsigned i = 0; i < ZN_STREAM_LEN; i++)
		st[i] = sec[i < STREAM_CUT ? STREAM_A + i : STREAM_B + i - STREAM_CUT];
}

static int sets_parse(const uint8_t *st, unsigned n, const uint16_t *counts, uint16_t gen, uint32_t *kinds)
{
	uint32_t used = 0, k1 = 0;
	unsigned len;
	uint16_t crc;

	if (st[0] != 'M' || st[1] != 'M' || st[2] != 'Z' || st[3] != 'S' || st[4] != 1 || st[5] != n || st[6] || st[7]
	    || st[12] || st[13] || (uint16_t)(st[8] | st[9] << 8) != gen)
		return -1;
	len = (unsigned)(st[10] | st[11] << 8);
	if (len > ZN_STREAM_LEN - 22u)
		return -1;
	for (unsigned z = 0; z < ZN_MAX; z++) {
		unsigned k = st[16 + (z >> 2)] >> (2u * (z & 3u)) & 3u;
		if (z < n ? k > 1u : k != 0)
			return -1;
		if (k) {
			k1 |= 1u << z;
			used += counts[z];
		}
	}
	if ((used + 7u) / 8u != len || (used % 8u && st[21 + len] >> (used % 8u)))
		return -1;
	crc = ZN_Crc16(ZN_Crc16(0, st, 14), st + 16, 6u + len);
	if (crc != (uint16_t)(st[14] | st[15] << 8))
		return -1;
	*kinds = k1;
	return (int)len;
}

static void sets_check(void)
{
	uint8_t st[ZN_STREAM_LEN], bm[ZN_BITS_LEN];
	uint16_t counts[ZN_MAX];

	s_sets = false;
	for (unsigned i = 0; i < ZN_STREAM_LEN; i++)
		st[i] = 0;
	EXTFLASH_Read(ZN_ADDR + STREAM_A, st, STREAM_CUT);
	EXTFLASH_Read(ZN_ADDR + STREAM_B, st + STREAM_CUT, ZN_STREAM_LEN - STREAM_CUT);
	for (unsigned z = 0; z < s_count; z++) {
		EXTFLASH_Read(ZN_ADDR + ZN_BITS_OFF + ZN_BITS_LEN * z, bm, ZN_BITS_LEN);
		counts[z] = popcount(bm);
	}
	s_sets = sets_parse(st, s_count, counts, s_gen, &s_kind1) >= 0;
}

bool ZN_HasScanSets(void) { return s_sets; }

/* ------------------------------------------------------------------------------------------- reading */
void ZN_Check(void)
{
	uint16_t crc;

	s_count = 0;
	s_sets = false;
	s_kind1 = 0;
	s_sc_zone = 0;
	if (!EXTFLASH_IdOk(EXTFLASH_ReadId())) {
		s_state = ZS_NOCHIP;
		return;
	}
	if (flash_table(&s_count, &crc)) {
		s_state = ZS_TABLE;
		s_gen = gen_of(crc);
		sets_check();
		return;
	}
	s_count = 0;
	s_state = flash_blank() ? ZS_BLANK : ZS_FOREIGN;
}

uint8_t ZN_State(void) { return s_state; }
uint8_t ZN_Count(void) { return s_state == ZS_TABLE ? s_count : 0; }

void ZN_Name(uint8_t z, char name[ZN_NAME_LEN + 1])
{
	name[0] = 0;
	if (!z || z > ZN_Count())
		return;
	EXTFLASH_Read(ZN_ADDR + ZN_NAMES_OFF + 16u * (z - 1u), (uint8_t *)name, ZN_NAME_LEN);
	name[ZN_NAME_LEN] = 0;
}

void ZN_Bits(uint8_t z, uint8_t bits[ZN_BITS_LEN])
{
	if (!z || z > ZN_Count()) {
		for (unsigned i = 0; i < ZN_BITS_LEN; i++)
			bits[i] = 0;
		return;
	}
	EXTFLASH_Read(ZN_ADDR + ZN_BITS_OFF + ZN_BITS_LEN * (z - 1u), bits, ZN_BITS_LEN);
}

bool ZN_Has(uint8_t z, uint16_t ch)
{
	uint8_t b;

	if (!z || z > ZN_Count() || ch >= ZN_SLOTS)
		return false;
	EXTFLASH_Read(ZN_ADDR + ZN_BITS_OFF + ZN_BITS_LEN * (z - 1u) + (ch >> 3), &b, 1);
	return b >> (ch & 7u) & 1u;
}

uint16_t ZN_Live(uint8_t z)
{
	uint8_t bm[ZN_BITS_LEN];
	uint16_t n = 0;

	if (z)
		ZN_Bits(z, bm);
	for (uint16_t m = 0; m < ZN_SLOTS; m++)
		if ((!z || bit(bm, m)) && CHANNEL_Filled(m))
			n++;
	return n;
}

int ZN_First(uint8_t z)
{
	uint8_t bm[ZN_BITS_LEN];

	ZN_Bits(z, bm);
	for (uint16_t m = 0; m < ZN_SLOTS; m++)
		if (bit(bm, m) && CHANNEL_Filled(m))
			return m;
	return -1;
}

int ZN_Next(uint8_t side, int n, int dir)
{
	uint8_t z = side < 2u ? gZone[side] : 0, bm[ZN_BITS_LEN];

	if (!z || z > ZN_Count())
		return CHANNEL_Next(n, dir);
	ZN_Bits(z, bm);
	if (n < 0 && dir < 0)
		n = 0;                           /* "before the first": down starts at the last */
	for (int k = 1; k <= (int)ZN_SLOTS; k++) {
		int m = ((n + dir * k) % (int)ZN_SLOTS + (int)ZN_SLOTS) % (int)ZN_SLOTS;
		if (bit(bm, (unsigned)m) && CHANNEL_Filled((uint16_t)m))
			return m;
	}
	return CHANNEL_Next(n, dir);         /* none left in it: all the channels */
}

static uint8_t stream_byte(unsigned i)
{
	uint8_t b;
	EXTFLASH_Read(ZN_ADDR + (i < STREAM_CUT ? STREAM_A + i : STREAM_B + i - STREAM_CUT), &b, 1);
	return b;
}

bool ZN_InScan(uint8_t side, uint16_t ch)
{
	uint8_t z = side < 2u ? gZone[side] : 0, bm[ZN_BITS_LEN], b15;
	unsigned at;

	if (z && z <= ZN_Count() && s_sets && ZN_Has(z, ch)) {
		if (!(s_kind1 >> (z - 1u) & 1u))
			return true;                 /* this zone's set is all of it */
		if (s_sc_zone != z) {            /* where its bits start: after the sets of the zones before it */
			s_sc_off = 0;
			for (uint8_t k = 1; k < z; k++)
				if (s_kind1 >> (k - 1u) & 1u) {
					ZN_Bits(k, bm);
					s_sc_off = (uint16_t)(s_sc_off + popcount(bm));
				}
			s_sc_zone = z;
		}
		ZN_Bits(z, bm);
		at = s_sc_off;
		for (unsigned m = 0; m < ch; m++)
			at += bit(bm, m);
		return stream_byte(22u + (at >> 3)) >> (at & 7u) & 1u;
	}
	EXTFLASH_Read((uint32_t)ch * CHANNEL_SIZE + 15u, &b15, 1);
	return (b15 & 0x04u) != 0;           /* the channel's own scan mark */
}

/* ------------------------------------------------------------------------------------------- the sides */
bool ZN_Use(uint8_t side, uint8_t z)
{
	WxSide *d = &gSide[side & 1u];
	int n;

	if (z > ZN_Count())
		return false;
	if (z) {
		if (d->mode == MODE_CH && ZN_Has(z, d->ch) && CHANNEL_Filled(d->ch))
			n = d->ch;                   /* on a channel of the zone: it stays */
		else if ((n = ZN_First(z)) < 0)
			return false;
	} else {
		n = CHANNEL_Filled(d->ch) ? d->ch : CHANNEL_Next(d->ch, 1);
		if (n < 0)
			return false;
	}
	gZone[side & 1u] = z;
	d->mode = MODE_CH;
	d->ch = (uint16_t)n;
	APP_SideChanged(side & 1u);
	return true;
}

bool ZN_Show(void) { return !s_hide; }
void ZN_SetShow(bool on) { s_hide = !on; APP_SaveSoon(); }

bool ZN_Label(uint8_t side, char name[ZN_NAME_LEN + 1])
{
	uint8_t z = gZone[side & 1u];

	if (s_hide || !z || z > ZN_Count() || gSide[side & 1u].mode != MODE_CH)
		return false;
	ZN_Name(z, name);
	return name[0] != 0;
}

void ZN_Load(const uint8_t *ext)
{
	XJ_Recover();                        /* a write a power cut stopped, finished first */
	ZN_Check();
	gZone[0] = ext ? (uint8_t)(ext[2] >> 1 & 31u) : 0;
	gZone[1] = ext ? (uint8_t)(ext[5] >> 1 & 31u) : 0;
	s_hide = ext ? (uint8_t)(ext[8] >> 1 & 1u) : 0;
	for (int s = 0; s < 2; s++)
		if (gZone[s] > ZN_Count())
			gZone[s] = 0;
}

void ZN_Save(uint8_t *ext)
{
	ext[2] = (uint8_t)((ext[2] & ~0x3Eu) | (gZone[0] & 31u) << 1);
	ext[5] = (uint8_t)((ext[5] & ~0x3Eu) | (gZone[1] & 31u) << 1);
	ext[8] = (uint8_t)((ext[8] & ~0x02u) | (s_hide & 1u) << 1);
}

/* ------------------------------------------------------------------------------------------- writing */
static bool zname_ok(const char *s)
{
	unsigned n = 0;
	bool any = false;

	if (!s)
		return false;
	for (; s[n]; n++) {
		if (n >= ZN_NAME_LEN || (uint8_t)s[n] < 0x20u || (uint8_t)s[n] > 0x7Eu)
			return false;
		any |= s[n] != ' ';
	}
	return any;
}

/* the new scan sets: each zone's members as the old sets had them, a channel new to a zone in its scan; a zone whose
 * members all scan is kind 0; one that doesn't fit the stream's 4,432 bits is kind 0 too (all of it scans), as Studio
 * fills it */
static void sets_build(const uint8_t *old, const uint8_t *st_old, uint32_t kinds_old, const uint16_t *cnt_old,
                       unsigned n, const uint8_t *src, uint8_t *out, uint8_t *blk)
{
	uint16_t off_old[ZN_MAX], crc;
	uint32_t pos = 0, k1 = 0;
	unsigned len;

	for (unsigned j = 0, o = 0; j < ZN_MAX; j++) {
		off_old[j] = (uint16_t)o;
		if (kinds_old >> j & 1u)
			o += cnt_old[j];
	}
	for (unsigned i = 0; i < ZN_STREAM_LEN; i++)
		blk[i] = 0;
	for (int pass = 0; pass < 2; pass++)
		for (unsigned i = 0; i < n; i++) {
			const uint8_t *bn = out + ZN_BITS_OFF + ZN_BITS_LEN * i;
			const uint8_t *bo = src[i] < ZN_MAX ? old + ZN_BITS_OFF + ZN_BITS_LEN * src[i] : 0;
			bool kind1 = bo && (kinds_old >> src[i] & 1u);
			unsigned rank = 0, cnt = 0, out_n = 0;
			for (unsigned m = 0; m < ZN_SLOTS; m++) {
				bool in_old = bo && bit(bo, m), inc = true;
				if (bit(bn, m)) {
					if (in_old && kind1) {
						unsigned b = off_old[src[i]] + rank;
						inc = st_old[22u + (b >> 3)] >> (b & 7u) & 1u;
					}
					if (pass == 0)
						out_n += !inc;
					else if (k1 >> i & 1u) {
						if (inc)
							blk[22u + (pos >> 3)] |= (uint8_t)(1u << (pos & 7u));
						pos++;
					}
					cnt++;
				}
				rank += in_old;
			}
			if (pass == 0 && out_n && pos + cnt <= SET_BITS) {
				k1 |= 1u << i;
				pos += cnt;              /* (the first pass only counts the room) */
			}
			if (pass == 0 && i == n - 1u)
				pos = 0;
		}
	len = (pos + 7u) / 8u;
	blk[0] = 'M';
	blk[1] = 'M';
	blk[2] = 'Z';
	blk[3] = 'S';
	blk[4] = 1;
	blk[5] = (uint8_t)n;
	blk[8] = (uint8_t)gen_of((uint16_t)(out[62] | out[63] << 8));
	blk[9] = (uint8_t)(gen_of((uint16_t)(out[62] | out[63] << 8)) >> 8);
	blk[10] = (uint8_t)len;
	blk[11] = (uint8_t)(len >> 8);
	for (unsigned i = 0; i < n; i++)
		if (k1 >> i & 1u)
			blk[16 + (i >> 2)] |= (uint8_t)(1u << (2u * (i & 3u)));
	crc = ZN_Crc16(ZN_Crc16(0, blk, 14), blk + 16, 6u + len);
	blk[14] = (uint8_t)crc;
	blk[15] = (uint8_t)(crc >> 8);
	for (unsigned i = 0; i < 22u + len; i++)
		out[i < STREAM_CUT ? STREAM_A + i : STREAM_B + i - STREAM_CUT] = blk[i];
}

int ZN_Build(const ZnEdit *e, const uint8_t *old, bool old_table, uint8_t *out, uint8_t *work)
{
	unsigned n_old = old_table ? old[5] : 0, n = 0;
	uint8_t src[ZN_MAX];
	uint16_t cnt_old[ZN_MAX], crc;
	uint32_t kinds_old = 0;
	int sets = -1;

	switch (e->op) {
	case ZE_NEW:
		if (n_old >= ZN_MAX)
			return ZN_ERR_FULL;
		if (!zname_ok(e->name))
			return ZN_ERR_NAME;
		break;
	case ZE_RENAME:
		if (!zname_ok(e->name))
			return ZN_ERR_NAME;
		/* fall through */
	case ZE_DELETE:
	case ZE_MEMBERS:
		if (!e->z || e->z > n_old || (e->op == ZE_MEMBERS && !e->bits))
			return ZN_ERR_ZONE;
		break;
	case ZE_CHANNEL:
		if (e->ch >= ZN_SLOTS)
			return ZN_ERR_ZONE;
		break;
	default:
		return ZN_ERR_ZONE;
	}
	for (unsigned i = 0; i < n_old; i++)
		if (!(e->op == ZE_DELETE && i == e->z - 1u))
			src[n++] = (uint8_t)i;
	if (e->op == ZE_NEW)
		src[n++] = 0xFF;
	if (old_table) {                     /* the old scan sets, if good (work: their stream) */
		for (unsigned z = 0; z < n_old; z++)
			cnt_old[z] = popcount(old + ZN_BITS_OFF + ZN_BITS_LEN * z);
		stream_of(old, work);
		sets = sets_parse(work, n_old, cnt_old, gen_of((uint16_t)(old[62] | old[63] << 8)), &kinds_old);
	}
	for (unsigned i = 0; i < 0x1000u; i++)
		out[i] = i < 64u ? 0 : 0xFF;
	out[0] = 'M';
	out[1] = 'M';
	out[2] = 'Z';
	out[3] = '1';
	out[4] = 1;
	out[5] = (uint8_t)n;
	out[8] = (uint8_t)ZN_SLOTS;
	out[9] = (uint8_t)(ZN_SLOTS >> 8);
	for (unsigned i = 0; i < n; i++) {
		uint8_t *nm = out + ZN_NAMES_OFF + 16u * i, *bm = out + ZN_BITS_OFF + ZN_BITS_LEN * i;
		unsigned j = src[i];
		const char *name = 0;
		uint16_t c;
		if (j == 0xFF) {
			name = e->name;
			for (unsigned k = 0; k < ZN_BITS_LEN; k++)
				bm[k] = e->bits ? e->bits[k] : 0;
		} else {
			for (unsigned k = 0; k < 16u; k++)
				nm[k] = old[ZN_NAMES_OFF + 16u * j + k];
			for (unsigned k = 0; k < ZN_BITS_LEN; k++)
				bm[k] = e->op == ZE_MEMBERS && j == e->z - 1u ? e->bits[k] : old[ZN_BITS_OFF + ZN_BITS_LEN * j + k];
			if (e->op == ZE_RENAME && j == e->z - 1u)
				name = e->name;
			if (e->op == ZE_CHANNEL && j < 32u && (e->mask >> j & 1u)) {
				uint8_t m = (uint8_t)(1u << (e->ch & 7u));
				bm[e->ch >> 3] = (uint8_t)((e->in >> j & 1u) ? bm[e->ch >> 3] | m : bm[e->ch >> 3] & ~m);
			}
		}
		if (name) {
			bool end = false;
			for (unsigned k = 0; k < ZN_NAME_LEN; k++) {
				end = end || !name[k];   /* stops reading at the name's end (a short name is not read past) */
				nm[k] = end ? 0 : (uint8_t)name[k];
			}
		}
		bm[124] &= 0x7Fu;                /* no channel 999 or past it */
		bm[125] = bm[126] = bm[127] = 0;
		c = popcount(bm);
		nm[12] = (uint8_t)c;
		nm[13] = (uint8_t)(c >> 8);
		nm[14] = nm[15] = 0;
	}
	crc = ZN_Crc16(0, out, 62);
	for (unsigned i = 0; i < n; i++)
		crc = ZN_Crc16(crc, out + ZN_NAMES_OFF + 16u * i, 16);
	for (unsigned i = 0; i < n; i++)
		crc = ZN_Crc16(crc, out + ZN_BITS_OFF + ZN_BITS_LEN * i, ZN_BITS_LEN);
	out[62] = (uint8_t)crc;
	out[63] = (uint8_t)(crc >> 8);
	if (sets >= 0)                       /* Studio's scan sets kept; its zone order is not written (none in ours) */
		sets_build(old, work, kinds_old, cnt_old, n, src, out, work + ZN_STREAM_LEN);
	return 0;
}

int ZN_Edit(const ZnEdit *e)
{
	uint8_t *old = gScratch, *out = gScratch + 0x1000u, *work = gScratch + 0x2000u;
	int r;

	ZN_Check();
	if (s_state == ZS_NOCHIP)
		return XJ_NOCHIP;
	if (s_state == ZS_FOREIGN && !e->fresh)
		return ZN_ERR_FOREIGN;           /* never without the user's "MENU erase" */
	EXTFLASH_Read(ZN_ADDR, old, 0x1000u);
	r = ZN_Build(e, old, s_state == ZS_TABLE && !e->fresh, out, work);
	if (r)
		return r;
	r = XJ_Write(ZN_ADDR, out);
	ZN_Check();
	if (!r && e->op == ZE_DELETE)
		for (int s = 0; s < 2; s++) {
			if (gZone[s] == e->z)
				gZone[s] = 0;
			else if (gZone[s] > e->z)
				gZone[s]--;
		}
	for (int s = 0; s < 2; s++)
		if (gZone[s] > ZN_Count())
			gZone[s] = 0;
	APP_SaveSoon();                      /* the sides' zones are kept with the settings */
	return r;
}

const char *ZN_Why(int err)
{
	switch (err) {
	case ZN_ERR_FOREIGN: return "Zone area in use";
	case ZN_ERR_FULL:    return "24 zones at most";
	case ZN_ERR_NAME:    return "Give it a name";
	case ZN_ERR_ZONE:    return "No such zone";
	default:             return XJ_Why(err);
	}
}
