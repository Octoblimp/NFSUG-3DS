/* NFSUG-3DS mix3d.h -- new for UG1: EAXS_3DMixer's distance roll-off and EAXS_SoundShape's curves
 * (TASKS.md #75; docs/audio_inventory.md "The 3D mixer's roll-off").
 *
 * Retail (SpeedPS.elf): Update3DMix 0x80145944 runs GenerateDistanceRolloff 0x80145c68 every frame
 * for a placed sound. Its mix control (EAXS_3DMixer +0xbc, the st3DMCTL_* records at 0x802c2100..,
 * 0x6c bytes each) gives the roll-off kind (+0), the azimuth the quadrant comes from (+4), each
 * quadrant's curve (+0x18[4], e3DMixTableSelect) and mode (+0x28[4]: 0 linear, else inverse) and
 * its min / max distances (+0x38[4][2]). GenerateQuadrant 0x80145b2c splits the azimuth (0 ahead,
 * clockwise) into a quadrant and the angle inside it; the distance, normalised against this
 * quadrant's pair and the next one's, goes through each quadrant's curve
 * (GetCurveOutput 0x80144cc4, on g_nArrayQ15PowerTable) and the two are blended by the angle
 * (GetAzimShapeOutput 0x8014509c). The result (+0x54, Q15) scales the sound's volume (+0x50 =
 * +0xa8 x +0x54 >> 15).
 */
#pragma once
#include <stdint.h>

typedef struct {
	int   kind;       // +0: 0 no roll-off (0x7fff), 1 / 3 the distance projected by the angle, 2 / 4 plain
	int   quadSrc;    // +4: 1 / 2 the azimuth to reference 1 / 2 picks the quadrant; 0 none (quadrant 0)
	uint8_t sel[4];   // +0x18[q]: the curve (GetCurveOutput's e3DMixTableSelect, 0..8)
	uint8_t inv[4];   // +0x28[q]: the inverse mode (none of UG1's records uses it)
	float mn[4], mx[4];  // +0x38[q]: the near and far distances
	int   dopRef;     // +8: the references GenerateDopplerFactor measures against (1 / 2); 0 none
	float dop;        // +0x64: the Doppler's scale on the closing speed (0: no shift)
} Mix3dCtl;

// The records the port's placed sounds use (values read from SpeedPS.elf).
extern const Mix3dCtl k_mc_AIEngines, k_mc_TrafficCar, k_mc_TrolleySndObj, k_mc_BridgeWarningySndObj,
	k_mc_FountainSndObj, k_mc_PlaneSndObj_0, k_mc_NormalCollisionsObj, k_mc_SmokableCollisionObj,
	k_mc_MonoPointStreamObj, k_mc_Lamppost, k_mc_Wind;

// GenerateDistanceRolloff's volume (Q15, 0..0x7fff) for a source `dist` metres from the listener at
// azimuth `azim` (0 ahead, clockwise; 0x10000 a turn).
int mix3d_rolloff(const Mix3dCtl* c, float dist, uint16_t azim);
// The same with every quadrant's distances set to mn..mx (the ambience's point source: its mix
// control takes gfAmbMCMinMaxDist's pair).
int mix3d_rolloff_mm(const Mix3dCtl* c, float dist, uint16_t azim, float mn, float mx);
// GenerateDopplerFactor 0x80145fb0: c / (dop x the distance's rate of change + c), c = 343 m/s
// (retail: 1000 x the per-frame distance change over the frame's ms). `rate` is in m/s, positive
// as the source draws away; 1 for a record without a reference.
float mix3d_doppler(const Mix3dCtl* c, float rate);
// The same rate from positions and velocities (the source's and the listener's, m and m/s).
float mix3d_range_rate(const float src[3], const float srcVel[3], const float lis[3], const float lisVel[3]);
// GetCurveOutput: curve `sel` at x (0 near .. 1 far), Q15.
int mix3d_curve(int sel, float x);
