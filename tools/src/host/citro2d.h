/* NFSUG-3DS host stub (TASKS.md #93): the citro2d/citro3d types texpack.h names. Nothing that
 * uses them is built on the host (texpack.c keeps the GPU code under __3DS__). */
#pragma once
#include "3ds.h"
typedef struct { int unused; } C3D_Tex;
typedef struct { u16 width, height; float left, top, right, bottom; } Tex3DS_SubTexture;
typedef struct { C3D_Tex* tex; const Tex3DS_SubTexture* subtex; } C2D_Image;
