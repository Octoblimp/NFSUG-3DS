// CarDamage / BodyDamage, from the GC build (Speed.elf). New for NFSUG-3DS; see cardamage.h and
// docs/retail_car_damage.md. The GC's paired-single loads (psq_l with GQR2 / GQR3) read the
// sector bytes and the total as plain u8 / u16 (OSInitFastCast's unscaled formats).
#include "cardamage.h"

#include <string.h>

const uint32_t cardamage_marker_hash[CARDMG_ITEMS] = {
	0xc4ec23c8u, 0x0bea251bu, 0xaa35c17fu, 0xc805f7e0u, 0x9db90133u, 0xd09091c6u, 0x31a66786u,
	0xbf700a79u, 0x6ec7e79fu, 0x3f68f920u, 0x3df28f69u, 0xe898cfaau, 0x64b0bb1cu, 0x2f96d0fdu,
	0x68100815u,
};

// The table's +0x0c..+0x14: the damage each item's levels 1..3 need (level 0 needs 0).
static const float k_level[CARDMG_ITEMS][3] = {
	{ 0.25f, 0.5f, 0.75f }, { 0.25f, 0.5f, 0.75f }, { 0.25f, 0.5f, 0.75f }, { 0.25f, 0.5f, 0.75f },
	{ 0.25f, 0.35f, 0.5f }, { 0.25f, 0.35f, 0.5f }, { 0.25f, 0.45f, 0.65f }, { 0.25f, 0.45f, 0.65f },
	{ 0.25f, 0.5f, 0.75f }, { 0.25f, 0.5f, 0.75f }, { 0.25f, 0.5f, 0.75f }, { 0.25f, 0.5f, 0.75f },
	{ 0.25f, 0.5f, 0.75f }, { 0.25f, 0.5f, 0.75f }, { 0.7f, 0.85f, 0.95f },
};

static bool s_on;  // DAT_802f571c (.bss: off at boot)

bool cardamage_enabled(void) {
	return s_on;
}

void cardamage_set_enabled(bool on) {
	s_on = on;
}


// BodyDamage::GetSectorNumber 0x8019c910: the hit's x / y across the box, 8 cells a side, then
// one of four 8-sector runs by which side of the box's two diagonals it falls on.
static int sector_of(const CarDamage* d, float x, float y) {
	const float fx = (x - d->box[0]) / (d->box[2] - d->box[0]);  // DAT_80287b94 = 8
	const float fy = (y - d->box[1]) / (d->box[3] - d->box[1]);
	int ix = (int)(fx * 8.0f), iy = (int)(fy * 8.0f);
	ix = ix < 0 ? 0 : ix > 7 ? 7 : ix;
	iy = iy < 0 ? 0 : iy > 7 ? 7 : iy;
	if (fx <= fy)
		return 1.0f - fy < fx ? ix + 24 : iy + 16;  // DAT_80287b98 = 1
	return 1.0f - fy < fx ? 8 - iy : 16 - ix;
}

void cardamage_init(CarDamage* d, const float box[4], const float mark[][2], uint16_t have) {
	memset(d, 0, sizeof *d);
	memcpy(d->box, box, sizeof d->box);
	// The ctor fills +0xe8.. with 0xff; InitSectorPositions puts each marker's sector in.
	for (int i = 0; i < CARDMG_ITEMS; i++)
		d->itemSector[i] = (have >> i & 1) && d->box[2] > d->box[0] && d->box[3] > d->box[1]
		                   ? (int8_t)sector_of(d, mark[i][0], mark[i][1]) : -1;
}

// GetVisibleDamageAmount 0x8019c9ec: sector s, 0..1 (0 while off).
static float visible(const CarDamage* d, int s) {
	return s_on ? d->sector[s] * 0.0078125f : 0.0f;
}

// RecalculateBreakableDamage 0x8019d034: each placed item's level from its sector.
static uint32_t recalc_items(const CarDamage* d) {
	uint32_t bits = 0;
	for (int i = 0; i < CARDMG_ITEMS; i++) {
		if (d->itemSector[i] < 0)
			continue;
		const float v = visible(d, d->itemSector[i]);
		int lv = 3;
		while (lv > 0 && v < k_level[i][lv - 1])
			lv--;
		bits |= (uint32_t)lv << (i * 2);
	}
	return bits;
}

// BodyDamage::SetDamage 0x8019c838: clamped to 0..1, x 128 into the byte, the total kept.
static void set_damage(CarDamage* d, int s, float v) {
	v = v > 1.0f ? 1.0f : v < 0.0f ? 0.0f : v;
	const uint8_t b = (uint8_t)(int)(v * 128.0f);
	d->total = (uint16_t)(d->total + b - d->sector[s]);
	d->sector[s] = b;
}

// AddDamageToSector 0x8019d0d8. A change that breaks an item sticks only on an impulse of 0.2
// (0x80287d48) or more; a lighter one is undone.
static void add_to_sector(CarDamage* d, int s, float add, float impulse) {
	const float cur = d->sector[s] * 0.0078125f;
	float v = cur + add;
	v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
	if (cur == v)
		return;
	set_damage(d, s, v);
	const uint32_t bits = recalc_items(d);
	if (bits == d->items)
		return;
	if (impulse < 0.2f)
		set_damage(d, s, cur);
	else
		d->items = bits;
}

void cardamage_add(CarDamage* d, const float local[3], float impulse) {
	// CarCollisionBody::AddDamage: x ImpactDamageIntensityScale 0x803c0ec4 (0.013).
	const float in = impulse * 0.013f;
	if (!s_on || in < 0.05f)  // 0x80287d34
		return;
	const int s = sector_of(d, local[0], local[1]);
	add_to_sector(d, s, in, in);
	float f = in;
	for (int k = 1; k <= 4; k++) {  // halved a sector further round each way (0x80287d38)
		f *= 0.5f;
		add_to_sector(d, (s + k) & 31, f, in);
		add_to_sector(d, (s - k) & 31, f, in);
	}
}

uint32_t cardamage_apply(CarDamage* d, int level[CARDMG_ITEMS]) {
	if (!d->visible)  // CarDamage +0x08 (SetVisibleDamageEnabled): nothing before
		return 0;
	const uint32_t bits = recalc_items(d);
	d->items = bits;
	uint32_t changed = 0;
	for (int i = 0; i < CARDMG_ITEMS; i++) {
		level[i] = (int)(bits >> (i * 2) & 3);
		if ((uint32_t)level[i] != (d->applied >> (i * 2) & 3))
			changed |= 1u << i;
	}
	d->applied = bits;
	return changed;
}

void cardamage_full(CarDamage* d) {
	for (int s = 0; s < CARDMG_SECTORS; s++)  // SetDamageToFull 0x8019d300: 1 at impulse 9999 (0x80287d4c / d50)
		add_to_sector(d, s, 1.0f, 9999.0f);
}

void cardamage_zero(CarDamage* d) {
	for (int s = 0; s < CARDMG_SECTORS; s++)  // SetDamage(s, 0) (0x80287b90)
		set_damage(d, s, 0.0f);
	d->total = 0;  // BodyDamage +0x28
}

float cardamage_visible_total(const CarDamage* d) {
	return s_on ? d->total * 0.0078125f * 0.03125f : 0.0f;
}

int cardamage_item_level(const CarDamage* d, int item) {
	return (int)(d->items >> (item * 2) & 3);
}

