// brandom -- bWare's random numbers. New for NFSUG-3DS (TASKS.md #67); see brandom.h.
#include "brandom.h"

#ifdef __3DS__
#include <3ds.h>
#endif

static uint32_t s_defaultSeed = 0x12345678u;  // bDefaultSeed 0x803c19bc

int b_random_seeded(int range, uint32_t* seed) {
	const uint32_t s = *seed;
	const uint32_t x = s ^ 0x1d872b41u;
	const uint32_t y = x ^ (x >> 5);
	*seed = y ^ x ^ (y << 27);
	// NFSUG-3DS: range 0 (an empty part list in SyncPartsToPhysicsForAI) is divwu by 0, whose
	// quotient Gekko leaves undefined; mullw by 0 then gives s - 0 = s whatever it is.
	if (range == 0)
		return (int)s;
	return (int)(s % (uint32_t)range);  // divwu / mullw / subf: unsigned
}

int b_random(int range) {
	return b_random_seeded(range, &s_defaultSeed);
}

void b_set_random_seed(uint32_t value, uint32_t* seed) {
	*seed = value;
	b_random_seeded(1, seed);
}

void b_seed_random_number(void) {
#ifdef __3DS__
	// PORT: bGetTicker is OSGetTick (the GameCube's time base); the 3DS's system tick here.
	const uint32_t tick = (uint32_t)svcGetSystemTick();
#else
	const uint32_t tick = 0;
#endif
	b_set_random_seed(tick + 0x12345678u, &s_defaultSeed);
}

float b_random_float_seeded(float range, uint32_t* seed) {
	const float scale = range * 0x1p-31f;  // 0x80281a10: 2^-31 (fmuls)
	const uint32_t u = (uint32_t)b_random_seeded(0x7fffffff, seed);
	return scale * (float)u;  // the unsigned conversion (0x80281a18), frsp, fmuls
}

float b_random_float(float range) {
	return b_random_float_seeded(range, &s_defaultSeed);
}
