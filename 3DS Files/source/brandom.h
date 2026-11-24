// brandom -- bWare's random numbers (Speed.elf bWare/bMath: bRandom 0x801678dc, bSetRandomSeed
// 0x801678b4, SeedRandomNumber 0x800475fc). New for NFSUG-3DS (TASKS.md #67).
#pragma once
#include <stdint.h>

// bRandom(int range, unsigned* seed) 0x801678dc: the seed's value mod `range` (0 .. range - 1),
// then the seed steps (x = s ^ 0x1d872b41; y = x ^ (x >> 5); s = y ^ x ^ (y << 27)).
int b_random_seeded(int range, uint32_t* seed);
// bRandom(int) 0x80167978: on the default seed (bDefaultSeed, r13 - 0x6d04, 0x12345678).
int b_random(int range);
// bSetRandomSeed 0x801678b4: stores the seed, then one bRandom(1) on it.
void b_set_random_seed(uint32_t value, uint32_t* seed);
// SeedRandomNumber 0x800475fc (InitializeEverything 0x800476e8): the default seed from the
// ticker, bGetTicker() + 0x12345678 (the Joylog replay's recorded value is not ported).
void b_seed_random_number(void);
// bRandom(float range, unsigned* seed) 0x80167910: range * 2^-31 * bRandom(0x7fffffff, seed)
// (0 .. just under `range`).
float b_random_float_seeded(float range, uint32_t* seed);
// bRandom(float) 0x8016799c: on the default seed.
float b_random_float(float range);
