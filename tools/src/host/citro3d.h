/* NFSUG-3DS host stub (TASKS.md #63): the citro3d types trackworld.h names, for host tests that
 * include it (tools/src/race_test.c). Nothing that uses them is built on the host. */
#pragma once
#include "3ds.h"
typedef union { float m[16]; } C3D_Mtx;
