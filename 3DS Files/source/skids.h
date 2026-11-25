/* NFSUG-3DS skids.h -- new for UG1 (Cars): the race's tyre skid marks (Skids.cpp).
 *
 * Retail (GC Speed.elf):
 *   Wheel::MaybeMakeSkids 0x80194f98   each wheel, each step: on the ground and sliding, or its
 *                                      load times its grip use over 8, moving over 1 m/s: a mark
 *                                      across its travel at the ground point, as wide as the tyre
 *                                      (WheelInfo +0x14) times the terrain's skid width, set on
 *                                      the ground at both edges; strength the axle's alignment with
 *                                      that line (a third of it unless sliding), at least 0.3
 *                                      except in a puddle. Otherwise MakeNoSkid.
 *   SkidMaker::MakeSkid 0x80197958     within 4 m of the car: extend the wheel's SkidSet, or end it
 *                                      and start a new one from its last point
 *   SkidSet::AddSegment 0x80197284     up to 8 segments; a bend over 0.2 (1 - cos) ends the set;
 *                                      nearly straight (< 0.002) or short (< 0.25 m) runs under
 *                                      3 m replace the last point instead
 *   CreateNewSkidSet 0x801978a0        a pool of 128 (InitSkids); when full the least recently
 *                                      made or drawn set goes
 *   RenderSkids 0x80197cfc             sets over 4 px (GetPixelSize, radius 1) are drawn, faded out
 *                                      from 4 to 10 px; SkidSet::Render 0x8019773c: a quad per
 *                                      segment pair, 0.05 m up, SkidTextureInfo[terrain]
 * Not ported: the burning-tyre emitters (XEM_TIREFIRE) and Car +0x854's / +0x510's flags.
 */
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "carsim.h"
#include "topology.h"

// SKID_ROAD / SKID_DIRT / SKID_GRASS (InGameB) from carshadow's FRONTEND/FE_FLARES.NFSC; call
// after carshadow_load. Clears every mark.
bool skids_load(void);
void skids_free(void);

// One wheel of car slot `car` after its sim step: MaybeMakeSkids. `coord` follows the car (the
// GetElevation of the mark's edges), `carPos` its position.
void skids_wheel(int car, int wheel, const CarSimSkidIn* in, TopoCoord* coord, const float carPos[3]);

// RenderSkids, between model3d_decal_begin and model3d_decal_end. `fwd` the camera's forward,
// `H` carrender_calc_h's pixel scale.
void skids_draw(const float eye[3], const float fwd[3], float H);

// For the log: live sets, segments, and sets drawn last frame.
void skids_stats(int* sets, int* segs, int* drawn);
