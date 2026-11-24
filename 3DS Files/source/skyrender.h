// skyrender -- SkyRender.cpp: the race's sky dome. See skyrender.c.
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

// NotifySkyLoader 0x80177220: TRACKS/<stream>/SKY_<race>.nfsc (tools/track_pack.py).
bool skyrender_load(const char* gameDir, const char* stream, int race);
// NotifySkyUnloader 0x80177274.
void skyrender_free(void);
// StuffSky 0x801772c0: before the scenery.
void skyrender_draw(const C3D_Mtx* vp);
