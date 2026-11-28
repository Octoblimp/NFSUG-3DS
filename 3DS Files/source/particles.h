/* NFSUG-3DS particles.h -- new for UG1 (#100): the race's particle effects, retail's "Acid FX"
 * (AcidEffectSystem WorldEffects; docs/retail_particles.md has the RE).
 *
 * The effect definitions (AcidEmitterData, chunk 0x35021) and emitters (AcidEmitter, 0x35020)
 * are read in place from GLOBALB (resident: its 90 LIBRARY emitters, the templates every trigger
 * copies) and the race's TRACKB (its always-on auto emitters: chimney smoke, fountains, birds).
 * Their textures are GLOBAL/PARTICLES.NFSC (tools/particle_pack.py).
 *
 * Retail (GC Speed.elf):
 *   afxGetEmitters 0x80014574            a group's library emitters -> copies (here: one set of
 *                                        copies per owner and group, made on first use)
 *   AddAutoEmitter 0x80014718            a track emitter's cycle
 *   TriggerEmitter 0x8001497c            spawns: one-shot (intensity) or a time step
 *   DoTimeStep 0x800158cc                auto emitters, then every particle's motion
 *   RenderEffects 0x80015fb4             camera-facing quads, colour and size on cubic curves
 *   Car::TriggerEffect 0x8016e0a0        a car effect at its positions (wheels, axles, exhaust)
 *   TerrainEffectEmitters::TriggerEffect 0x801ab4e4   a terrain effect at a point
 *   TriggerCarTerrainEffects 0x800271ec  skid smoke, tyre spew, drive-over, nitrous (racescene.c)
 *   Collision::AddImpulse 0x8006cca0     impacts and scrapes by terrain (collworld.c's fx hook)
 */
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

// CarEffect (CarEffectParameters 0x802c42f8).
enum {
	PFX_DRIVE_OVER = 1, PFX_DRIVE_OVER2, PFX_SKID_SMOKE, PFX_TIRE_SPEW, PFX_BOTTOM_OUT,
	PFX_DAM_RADIATOR, PFX_DAM_ENGINE, PFX_BLOWN_TIRE, PFX_DRIVE_ON_FLAT_TIRE, PFX_NITRO,
	PFX_EXHAUST_SMOKE, PFX_EXHAUST_BLOWOFF, PFX_NOS_BLOWOFF,
	PFX_CAR_EFFECTS = 29
};
// TerrainEffect: TerrainTypeInfo's {group, min, max} triples.
enum { PTE_DRIVE_OVER, PTE_DRIVE_OVER2, PTE_SKID_SMOKE, PTE_TIRE_SPEW, PTE_BOTTOM_OUT, PTE_IMPACT, PTE_SCRAPE };
#define PTERRAIN_CAR 28
#define PTERRAIN_COUNT 29
#define PFX_MAX_CARS 12

// TerrainTypeInfoTable 0x802c5964: effect `e`'s threshold min / max for terrain `t`, and whether
// the terrain has a group for it.
bool particles_terrain_range(int t, int e, float* mn, float* mx);
// Collision::GetTerrainType 0x8006da34: the one of a / b with the higher priority (+0x30).
int particles_collision_terrain(int a, int b);

// The library from GLOBALB (once, at boot; GLOBALB stays resident).
bool particles_init(const u8* globalB, u32 len);
// The race: PARTICLES.NFSC and TRACKB's auto emitters (TRACKB must outlive particles_free).
bool particles_load(const char* gameDir, const u8* trackb, u32 len);
void particles_free(void);
// KillAllActiveEffects 0x800148c8: every particle gone (a reset, the race's end).
void particles_kill_all(void);

// A car's frame for its effects this step: its axes in the world as rows (x forward, y left,
// z up), position, wheels' ground points (world; FL, FR, RR, RL) and velocity.
typedef struct {
	float rot[3][3];
	float pos[3];
	float wheel[4][3];
	float vel[3];
} PCarFrame;
void particles_car_frame(int car, const PCarFrame* f);

// Car::TriggerEffect(effect, intensity, param, inheritVel): effects 1..5 take the terrain list
// [param & 0xffff], and param >> 16 (5 + wheel) overrides the data's position. `inheritVel` NULL:
// the car's velocity.
void particles_car_effect(int car, int effect, float intensity, int param, const float* inheritVel);
// TerrainEffectEmitters::TriggerEffect: identity frame at `pos`, inheriting `vel` (NULL: none).
void particles_terrain_effect(int effect, int terrain, float intensity, const float pos[3], const float* vel);

// A smokeable's emitters (the Smokeable ctor's afxGetEmitters copies, AddAutoEmitter when they
// start): `group`'s library emitters as ON auto emitters at `world` (rows; position in row 3),
// stepped by particles_update until detached. Up to `max` ids into `ids`; returns how many.
int particles_attach(u32 group, const float world[4][4], int* ids, int max);
// ServiceEmitters: a new LocalWorld and / or InheritVelocity (NULL: kept).
void particles_attach_set(int id, const float world[4][4], const float vel[3]);
// RemoveAutoEmitter: the emitter stops (its particles live out their lives).
void particles_detach(int id);

// The interest point (the camera's position) for the emitters' far clip.
void particles_set_eye(const float eye[3]);
// The PC's WorldLOD setting (0..3): below 2 every other particle is dropped (0x402d30).
void particles_set_world_lod(int lod);
// DoTimeStep.
void particles_update(float dt);
// RenderEffects: `right` / `down` / `fwd` the camera's axes in the world.
void particles_draw(const C3D_Mtx* vp, const float eye[3], const float right[3], const float down[3],
	const float fwd[3]);

// For the log: live particles, groups, and quads drawn last frame.
void particles_stats(int* parts, int* groups, int* drawn);
