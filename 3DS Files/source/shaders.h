// The shared front-end shader blob (TASKS.md #93 stage 3).
//
// Copied from NFSU2-3DS 3DS Files/source/shaders.h (its #352). citro3d uploads a vertex
// program's whole code blob whenever the next program bound comes from another DVLB
// (C3D_BindProgram compares the DVLPs). NFSUG-3DS: the car's three passes as separate blobs
// switched programs three times per blended batch per model, and the first backdrop frame also
// draws all six env faces; the uploads overflowed the GPU command buffer (libctru
// GPUCMD_Add's panic). Every program the backdrop draws with now comes from one blob, worldsh
// (the Makefile's SHADER_GROUP), parsed once here and never freed, so a switch between them only
// reconfigures the entry point, the output map and the program's constants.
//
// The order is the Makefile's SHADER_GROUP order: keep the two the same.
#pragma once
#include <3ds.h>

typedef enum {
	SHADER_SCENE,    // scene.v.pica: the FrontB rooms, the road, the sky
	SHADER_CARSH,    // carsh.v.pica: the car's diffuse (CLR0)
	SHADER_CARSPEC,  // carspec.v.pica: the car's specular (CLR1)
	SHADER_CARENV,   // carenv.v.pica: the car's reflection
	SHADER_ENVMAP,   // envmap.v.pica: the env sphere's fold
	SHADER_HUDMAP,   // hudmap.v.pica: the HUD track map (NFSUG-3DS #63)
	SHADER_WETROAD,  // wetroad.v.pica: the wet road (NFSUG-3DS #56)
	SHADER_POST,     // post.v.pica: the motion blur's quads (smear.c)
	SHADER_HEADLIGHT, // headlight.v.pica: the headlight on the world (NFSUG-3DS #100)
	SHADER_COUNT
} ShaderId;

// The program's DVLE in the shared blob, or NULL if the blob would not parse.
// The blob is never freed.
DVLE_s* shaders_get(ShaderId id);
