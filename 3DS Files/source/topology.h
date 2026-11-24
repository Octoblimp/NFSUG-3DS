// topology -- the road surface the cars stand on: retail's TopologyTree and TopologyCoordinate
// (Speed.elf, world/Topology*.cpp), what GetElevation and Wheel::CheckTerrain ask. New for
// NFSUG-3DS (TASKS.md #67); see topology.c and docs/formats/track_world.md.
//
// TRACKB<race> carries it: 0x34130 the quadtree's nodes, 0x34131 its 32 m squares, 0x34132 the
// polygons (0x20 bytes, 1/8 m fixed point), 0x34133 each square's polygon list, 0x34134 the
// bounds (TopologyTree::Loader 0x8003d0e0).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define TOPO_MAX_POLYS 160  // SetInterestBBox's local list (0xa0) and TopologyCoordinate +0x20

// TrackPolygon (0x74 bytes in retail's TrackPolygonSlotPool; ctor 0x8003b814), the fields read.
typedef struct {
	float bbMin[2], bbMax[2];  // +0x14..+0x20
	float v[4][3];             // +0x24, stride 0x10
	float n[3], d;             // +0x64 normal (normalised (v1 - v0) x (v2 - v0)), +0x70 n . v0
	uint8_t nverts;            // +0x09: 4 with flag 0x10, else 3
	uint8_t flags;             // +0x0a: the record's +3
	int8_t terrain;            // +0x0b: the record's +2 (TerrainType)
	int rec;                   // NFSUG-3DS: the record's index in 0x34132 (retail keys on the pool
	                           // pointer; CreateTrackPolygonCollisionBodies sorts by it)
} TrackPolygon;

// TopologyCoordinate (0x2c0 bytes; ctor 0x8003c160): one asker's view of the tree -- the polygons
// near its last point and the one it last stood on.
typedef struct {
	float inMin[2], inMax[2];    // +0x00 / +0x08: the point's box (+-8 m)
	float outMin[2], outMax[2];  // +0x10 / +0x18: the box the list was built for
	TrackPolygon poly[TOPO_MAX_POLYS];  // NFSUG-3DS: held here (retail: pointers into the pool)
	int order[TOPO_MAX_POLYS];   // +0x20: the list, an index into poly[]
	int n;                       // +0x2a0
	int nRoad, nFlag2, nFlag8;   // +0x2a4 / +0x2a8 / +0x2ac
	int cached;                  // +0x2b0: the polygon last stood on (an index into poly[]), -1 none
} TopoCoord;

// TopologyTree::Loader over TRACKB's chunks (the buffer stays the caller's and must outlive the
// tree; the polygons' +0 byte is written, as retail writes it). False when TRACKB has none.
bool topo_load(uint8_t* trackb, uint32_t len);
void topo_free(void);
bool topo_ready(void);

// TopologyCoordinate::__ct 0x8003c160 / ClearInterestBBox 0x8003c200.
void topo_coord_init(TopoCoord* c);

// TopologyCoordinate::SetInterestBBox 0x8003c268: the polygons around `p` (+- margin, and along
// `dir` when it is not NULL).
void topo_set_interest(TopoCoord* c, float margin, const float p[2], const float dir[2]);

// TopologyCoordinate::GetElevation 0x8003c598: the road's height under p (x, y), the highest
// polygon below p.z + 1, else the highest at all. *hit false (no polygon there): returns p.z,
// terrain 1, normal (0, 0, -1), as retail. Any out pointer may be NULL.
float topo_get_elevation(TopoCoord* c, const float p[3], int* terrain, float normal[3], bool* hit);

// NFSUG-3DS (PORT: no retail counterpart): the 0x34132 records as TrackPolygons, by index (rec).
int topo_poly_count(void);
bool topo_poly(int rec, TrackPolygon* out);
