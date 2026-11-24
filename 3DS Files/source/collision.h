/* NFSUG-3DS collision.h -- new for UG1: the collision volumes (GJK polytopes) and the car's
 * collision body bounding volumes.
 *
 * Retail (GC Speed.elf, physics/GJK*.cpp and CollisionBody.cpp; symbols only, no DWARF):
 *   LoaderCollisionVolumes   0x8007BF90 (chunk 0x80034020, children 0x39200/0x39201/0x39202)
 *   UnloaderCollisionVolumes 0x8007C334
 *   FindGJKPolytope          0x8007C3C0 (GJKPolytopeList, r13-0x58fc = 0x803C2DC4)
 *   GJKPolytope ctor 0x8007C53C, Clone 0x8007C5DC, MemoryImageLoad 0x8007C778,
 *     MoveCenterOfGravity 0x8007C7AC, ResetCenterOfGravity 0x8007C838,
 *     GetPointImpl 0x8007C8B4, GetBoundingBox 0x8007CBBC
 *   GJKBoxPoly ctor 0x8007D5F8, Init 0x8007D650, GetPointImpl 0x8007D6AC
 *   GJKPrimitive::GetBoundingBox 0x8007C438
 *   RideInfo::GetCollisionVolumeNameHash 0x8018A540, GetDefaultCollisionVolumeNameHash 0x8018A634
 *   CarCollisionBody ctor 0x80071FE4 (Car +0x3c), DynamicCollisionBody::BuildBoundingVolumes
 *     0x800707B4, Car::GetCarSpaceBoundingBox 0x80028B60
 *
 * Where the volumes come from: every car's GEOMETRY.BIN (its <BASE>_CV hull), every TRACKB (the
 * world objects' "CS_"/"ZCS_"/"ZCV_" hulls and an ECLIPSE_CV) and InGameB (CS_RoadBlock_Barrel).
 * They are NOT what keeps cars off walls: that is the topology (TrackPolygons as GJKWafers), see
 * docs/retail_collision.md.
 *
 * Coordinates are the model's (x forward, y left, z up, metres). A car's polytope is moved by its
 * centre of gravity (CarPhysicsInfo +0x00), so its points and bounding box are relative to the
 * CG, which is where the car's position (Car +0x5c, the rigid body's position) is.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "carparts.h"

// GJKPrimitive +0x10: the primitive type GJKPrimitive::GetBoundingBox switches on.
#define COLL_PRIM_POLYTOPE 1  // GJKPolytope
#define COLL_PRIM_WAFER    2  // GJKWafer (a track polygon; NFSUG-3DS: collworld.h's CwWafer)
#define COLL_PRIM_BOX      3  // GJKBoxPoly
#define COLL_PRIM_POINT    4  // GJKPointPrimitive (not ported yet)

// GJKVertex: 0x30 bytes, read in place from chunk 0x39201 (16-byte aligned).
//   +0x00 u32[2]  filler (3, 3) in the file; GetSPImpl links vertices through it
//   +0x08 s16     the number of neighbours
//   +0x0a s16     the first neighbour's place in the polytope's index list (chunk 0x39202)
//   +0x0c s16     the vertex's own index
//   +0x0e s16     GetSPImpl's visit stamp
//   +0x10 float[3] the position; +0x1c 0
//   +0x20 float   GetSPImpl's cached dot product; +0x24..+0x2f 0
#define COLL_VERTEX_SIZE 0x30

// GJKPolytope (0x58 bytes, in place in chunk 0x39200) and GJKBoxPoly (0x38 bytes), as one
// record. The retail offsets are given; the port keeps only these fields.
typedef struct CollPolytope {
	struct CollPolytope* next;  // +0x00 bTNode: GJKPolytopeList, load order
	struct CollPolytope* prev;  // +0x04
	int type;            // +0x10 COLL_PRIM_*
	int numVerts;        // +0x14 (8 for a box)
	uint32_t nameHash;   // +0x18 bStringHash(name)
	char name[0x1c];     // +0x1c (the ctor clears 0x1c bytes)
	int16_t numIndices;  // +0x3c
	bool cogMoved;       // +0x3e MoveCenterOfGravity has run
	float cog[3];        // +0x40 the last MoveCenterOfGravity offset
	uint8_t* indices;    // +0x50 s16 neighbour list
	uint8_t* verts;      // +0x54 GJKVertex[numVerts]
	// GJKBoxPoly: +0x18 the centre, +0x28 the half extents.
	float boxCentre[3];
	float boxHalf[3];
	// NFSUG-3DS: bookkeeping with no retail field.
	const uint8_t* owner;  // the buffer coll_load read it from (NULL: a clone or a box)
	bool heap;             // verts / indices are malloc'd (Clone)
	bool listed;           // on GJKPolytopeList (coll_load's; a clone or box is not)
} CollPolytope;

// LoaderCollisionVolumes over every 0x80034020 chunk in `buf` (searched through nested chunks):
// each polytope joins the list, in file order after the ones already loaded. `buf` must start
// where the file starts (the records are 16-byte aligned from there, as retail's are from the
// load address), and stays the caller's: it must outlive the volumes, and MoveCenterOfGravity
// writes vertex positions into it, as retail's does. Returns the number loaded.
int coll_load(uint8_t* buf, uint32_t len);
// UnloaderCollisionVolumes: drops every polytope coll_load took from `buf`.
void coll_unload(const uint8_t* buf);
int coll_count(void);
CollPolytope* coll_get(int i);

// FindGJKPolytope 0x8007C3C0: the first loaded polytope named `hash`, or NULL. With a CG, moves
// it there the first time (MoveCenterOfGravity, unless +0x3e is already set).
CollPolytope* coll_find(uint32_t hash, const float cog[3]);

// GJKPolytope::MoveCenterOfGravity / ResetCenterOfGravity / Clone, and GJKBoxPoly ctor.
void coll_move_cog(CollPolytope* p, const float cog[3]);
void coll_reset_cog(CollPolytope* p);
bool coll_clone(CollPolytope* dst, const CollPolytope* src);  // false: out of memory
void coll_box_init(CollPolytope* p, float minX, float minY, float minZ, float maxX, float maxY,
                   float maxZ);
void coll_free(CollPolytope* p);  // a clone's vertex copies (nothing for loaded ones)

// GetPointImpl (polytope 0x8007C8B4, box 0x8007D6AC): point i, after any CG move.
void coll_point(const CollPolytope* p, int i, float out[3]);
// GJKPrimitive::GetBoundingBox 0x8007C438 (polytope / box).
void coll_bounding_box(const CollPolytope* p, float mn[3], float mx[3]);

// RideInfo::GetDefaultCollisionVolumeNameHash 0x8018A634: bStringHash(CarTypeInfo +0x20 base name
// + "_CV"). `cti` is GLOBALB's CarTypeInfo record (cp_car_type_info).
uint32_t coll_default_cv_hash(const uint8_t* cti);
// RideInfo::GetCollisionVolumeNameHash 0x8018A540: the BODY part (slot 5) if it is set and
// enabled, else the WIDE_BODY part (slot 6) if set and enabled, gives its "CV" attribute; the
// default hash otherwise (and when the part has no such attribute). `parts` / `enabled` are
// RideInfo +0x44c / +0x6a4 (cp_resolve_* / cp_update_parts_enabled); either may be NULL (stock).
uint32_t coll_cv_hash(const uint8_t* cti, const CarPart* const parts[CP_NUM_SLOTS],
                      const uint8_t enabled[CP_NUM_SLOTS]);

// The retail DriverInfo +4 values the CarCollisionBody ctor tests.
#define COLL_DRIVER_HUMAN   1
#define COLL_DRIVER_AI      2
#define COLL_DRIVER_TRAFFIC 3

// CarCollisionBody (0x17c bytes in retail; the fields BuildBoundingVolumes fills).
typedef struct {
	CollPolytope* prim;  // +0x0c GJKPrimitive*
	bool ownsPrim;       // +0x10 the body made it (the box fallback; a clone)
	float below;         // +0xd4 -(lowest z) + 0.05
	float above;         // +0xd8 highest z + 0.05
	float radiusXY;      // +0xdc largest sqrt(x^2 + y^2) + 0.05 (the 2D broad-phase box radius)
	float radius;        // +0xe0 largest |p|
	float bbMin[3];      // +0xe4 car-space bounding box (what GetCarSpaceBoundingBox returns)
	float bbMax[3];      // +0xf4
	float centre[3];     // +0x114 the primitive's bounding box centre
	CollPolytope own;    // NFSUG-3DS: storage for the box or the clone prim points at
} CollCarBody;

// CarCollisionBody::__ct 0x80071FE4's volume half, then BuildBoundingVolumes: the polytope named
// `cvHash` (coll_cv_hash), else `defaultHash`, else the stock box; moved to the CG `cog`
// (CarPhysicsInfo +0x00, Car +0x20) -- a polytope another car already moved is cloned first,
// except for traffic, which shares it. False only when a clone runs out of memory.
bool coll_car_body_init(CollCarBody* b, uint32_t cvHash, uint32_t defaultHash, const float cog[3],
                        int driverClass);
void coll_car_body_free(CollCarBody* b);

// DynamicCollisionBody::BuildBoundingVolumes 0x800707B4 over b->prim.
void coll_build_bounding_volumes(CollCarBody* b);

// The stock CG: CarTypeInfo +0x110 (CompleatCarPhysicsInfo, whose first 0x2b0 bytes are the base
// CarPhysicsInfo) +0x00. ri_build_cpi's +0x00 is the same unless a body upgrade moves x.
void coll_stock_cog(const uint8_t* cti, float cog[3]);
