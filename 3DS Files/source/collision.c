// collision -- retail's collision volumes (GJKPolytope / GJKBoxPoly, Speed.elf physics/GJK*.cpp)
// and the part of the CarCollisionBody ctor that gives a car its bounding volumes
// (DynamicCollisionBody::BuildBoundingVolumes). New for NFSUG-3DS, ported from the GameCube build
// function by function; see collision.h and docs/retail_collision.md.
//
// NFSUG-3DS: the GJK distance test (SCEA_GJKdistance 0x8007B31C, the GetSPImpls, GJKWafer
// 0x8007CD1C) and the CollisionBody / witness / contact machinery (DoTimestepCollisions
// 0x8001F014) for the cars against the track polygons, each other and the world objects'
// bodies (WorldObjectCollisionBody ctor 0x801A282C; worldobj.c) are in collworld.c.
#include "collision.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// The chunk IDs (docs/formats/chunk_ids.md).
#define CHUNK_COLLISION_VOLUMES 0x80034020u  // LoaderCollisionVolumes' container
#define CHUNK_CV_0x34021        0x00034021u  // named in the loader's switch; never seen in PC data
#define CHUNK_CV_POLYTOPE       0x00039200u  // GJKPolytope (0x58)
// 0x39201 the GJKVertex array and 0x39202 the s16 index list follow each 0x39200; the loader
// takes them by position and never reads their IDs.

#define POLYTOPE_RECORD_SIZE 0x58

static uint32_t rd32(const uint8_t* p) {
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}
static float rdf(const uint8_t* p) {
	float v;
	memcpy(&v, p, 4);
	return v;
}
static void wrf(uint8_t* p, float v) {
	memcpy(p, &v, 4);
}

// GJKPolytopeList (0x803C2DC4, r13-0x58fc): a bTList, appended to by the loader.
static CollPolytope* s_head;
static CollPolytope* s_tail;

static void list_add_tail(CollPolytope* p) {
	p->next = NULL;
	p->prev = s_tail;
	if (s_tail)
		s_tail->next = p;
	else
		s_head = p;
	s_tail = p;
	p->listed = true;
}
static void list_remove(CollPolytope* p) {
	if (p->prev)
		p->prev->next = p->next;
	else
		s_head = p->next;
	if (p->next)
		p->next->prev = p->prev;
	else
		s_tail = p->prev;
	p->next = p->prev = NULL;
	p->listed = false;
}

// bChunk data: retail's (chunk + 0x17) & ~0xF, the chunk's payload rounded up to 16 bytes from
// the load address. NFSUG-3DS: rounded from the buffer's start, which is the file's.
static uint32_t chunk_data(uint32_t off) {
	return (off + 8 + 15) & ~15u;
}

// GJKPolytope::__ct 0x8007C53C + MemoryImageLoad 0x8007C778, for a 0x39200 record: the counts
// are the ones the loader works out from the chunk sizes, not the record's own +0x14 / +0x3c.
static CollPolytope* polytope_from_record(uint8_t* buf, uint32_t rec, uint32_t verts, int nverts,
                                          uint32_t idx, int nidx) {
	CollPolytope* p = (CollPolytope*)calloc(1, sizeof *p);
	if (!p)
		return NULL;
	const uint8_t* r = buf + rec;
	p->type = COLL_PRIM_POLYTOPE;     // MemoryImageLoad: +0x10 = 1
	p->numVerts = nverts;             // +0x14
	p->nameHash = rd32(r + 0x18);     // the file's (the GC loader only byte-swaps it)
	memcpy(p->name, r + 0x1c, sizeof p->name);
	p->name[sizeof p->name - 1] = 0;  // NFSUG-3DS: always terminated (the file's are)
	p->numIndices = (int16_t)nidx;    // +0x3c
	p->cogMoved = r[0x3e] != 0;       // 0 in every PC file
	p->cog[0] = p->cog[1] = p->cog[2] = 0.0f;  // NFSUG-3DS: the file's +0x40 is junk, unused
	p->verts = buf + verts;            // +0x54
	p->indices = buf + idx;            // +0x50
	p->owner = buf;
	return p;
}

// LoaderCollisionVolumes 0x8007BF90 for one 0x80034020 chunk at `off`.
static int load_container(uint8_t* buf, uint32_t len, uint32_t off) {
	uint32_t size = rd32(buf + off + 4);
	uint32_t end = off + 8 + size;
	if (end > len || end < off)
		end = len;  // NFSUG-3DS: a truncated chunk stops at the buffer
	int n = 0;
	uint32_t c = off + 8;
	while (c + 8 <= end) {
		uint32_t id = rd32(buf + c);
		uint32_t csize = rd32(buf + c + 4);
		if (id != CHUNK_CV_POLYTOPE) {
			// NFSUG-3DS: retail neither advances past 0x34021 nor any other child here
			// (0x8007BFE8 loops back without moving), so such a chunk would hang it; none
			// exists in the PC data. Skip it, as UnloaderCollisionVolumes 0x8007C334 does.
			(void)CHUNK_CV_0x34021;
			c += 8 + csize;
			continue;
		}
		// The record, then by position the vertex chunk and the index chunk.
		uint32_t rec = chunk_data(c);
		uint32_t vc = c + 8 + csize;
		if (vc + 8 > end || rec + POLYTOPE_RECORD_SIZE > vc)
			break;  // NFSUG-3DS: bounds checks; retail trusts the data
		uint32_t vsize = rd32(buf + vc + 4);
		uint32_t verts = chunk_data(vc);
		uint32_t ic = vc + 8 + vsize;
		if (ic + 8 > end || verts > ic)
			break;
		uint32_t isize = rd32(buf + ic + 4);
		uint32_t idx = chunk_data(ic);
		uint32_t next = ic + 8 + isize;
		if (next > end || idx > next)
			break;
		// numVerts = (payload less its alignment pad) / 0x30; numIndices = the same / 2.
		int nverts = (int)((vc + 8 + vsize - verts) / COLL_VERTEX_SIZE);
		int nidx = (int)((next - idx) >> 1);
		CollPolytope* p = polytope_from_record(buf, rec, verts, (int16_t)nverts, idx, (int16_t)nidx);
		if (!p)
			break;
		list_add_tail(p);
		n++;
		c = next;
	}
	return n;
}

// The loaders are registered per chunk ID (bChunkLoader); a container met inside another
// container is handed on the same way, so search nested chunks.
static int load_range(uint8_t* buf, uint32_t len, uint32_t off, uint32_t end) {
	int n = 0;
	while (off + 8 <= end) {
		uint32_t id = rd32(buf + off);
		uint32_t size = rd32(buf + off + 4);
		uint32_t next = off + 8 + size;
		if (next > end || next < off)
			next = end;
		if (id == CHUNK_COLLISION_VOLUMES)
			n += load_container(buf, len, off);
		else if (id & 0x80000000u)
			n += load_range(buf, len, off + 8, next);
		off = next;
	}
	return n;
}

int coll_load(uint8_t* buf, uint32_t len) {
	if (!buf)
		return 0;
	return load_range(buf, len, 0, len);
}

// UnloaderCollisionVolumes 0x8007C334: unlinks each polytope of the chunk.
void coll_unload(const uint8_t* buf) {
	CollPolytope* p = s_head;
	while (p) {
		CollPolytope* next = p->next;
		if (p->owner == buf) {
			list_remove(p);
			free(p);
		}
		p = next;
	}
}

int coll_count(void) {
	int n = 0;
	for (CollPolytope* p = s_head; p; p = p->next)
		n++;
	return n;
}

CollPolytope* coll_get(int i) {
	CollPolytope* p = s_head;
	while (p && i-- > 0)
		p = p->next;
	return p;
}

// FindGJKPolytope 0x8007C3C0.
CollPolytope* coll_find(uint32_t hash, const float cog[3]) {
	for (CollPolytope* p = s_head; p; p = p->next) {
		if (p->nameHash != hash)
			continue;
		if (cog && !p->cogMoved)
			coll_move_cog(p, cog);
		return p;
	}
	return NULL;
}

// GJKPolytope::MoveCenterOfGravity 0x8007C7AC: every vertex position less `cog`, in place.
void coll_move_cog(CollPolytope* p, const float cog[3]) {
	float c0 = cog[0], c1 = cog[1], c2 = cog[2];  // `cog` may be p->cog (ResetCenterOfGravity)
	for (int i = 0; i < p->numVerts; i++) {
		uint8_t* v = p->verts + i * COLL_VERTEX_SIZE + 0x10;
		wrf(v + 0, rdf(v + 0) - c0);
		wrf(v + 4, rdf(v + 4) - c1);
		wrf(v + 8, rdf(v + 8) - c2);
	}
	p->cog[0] = c0;
	p->cog[1] = c1;
	p->cog[2] = c2;
	p->cogMoved = true;
}

// GJKPolytope::ResetCenterOfGravity 0x8007C838: moves by -cog, which puts the vertices back.
void coll_reset_cog(CollPolytope* p) {
	p->cog[0] = -p->cog[0];
	p->cog[1] = -p->cog[1];
	p->cog[2] = -p->cog[2];
	p->cogMoved = false;
	coll_move_cog(p, p->cog);
	p->cogMoved = false;
}

// GJKPolytope::Clone 0x8007C5DC: own copies of the vertices and the index list, and the rest of
// the record. `dst` is a fresh GJKPolytope (ctor 0x8007C53C), not on the list.
bool coll_clone(CollPolytope* dst, const CollPolytope* src) {
	memset(dst, 0, sizeof *dst);
	dst->type = COLL_PRIM_POLYTOPE;
	dst->numIndices = src->numIndices;
	dst->numVerts = src->numVerts;
	size_t vbytes = (size_t)(src->numVerts > 0 ? src->numVerts : 0) * COLL_VERTEX_SIZE;
	size_t ibytes = (size_t)(src->numIndices > 0 ? src->numIndices : 0) * 2;
	dst->verts = (uint8_t*)malloc(vbytes ? vbytes : 1);
	dst->indices = (uint8_t*)malloc(ibytes ? ibytes : 1);
	if (!dst->verts || !dst->indices) {
		free(dst->verts);
		free(dst->indices);
		memset(dst, 0, sizeof *dst);
		return false;
	}
	dst->heap = true;
	memcpy(dst->verts, src->verts, vbytes);
	memcpy(dst->indices, src->indices, ibytes);
	memcpy(dst->name, src->name, sizeof dst->name);
	dst->nameHash = src->nameHash;
	memcpy(dst->cog, src->cog, sizeof dst->cog);
	dst->cogMoved = src->cogMoved;
	return true;
}

// GJKBoxPoly::__ct 0x8007D5F8 / Init 0x8007D650 (0.5 at 0x8026FAD0).
void coll_box_init(CollPolytope* p, float minX, float minY, float minZ, float maxX, float maxY,
                   float maxZ) {
	memset(p, 0, sizeof *p);
	p->type = COLL_PRIM_BOX;
	p->numVerts = 8;
	p->boxCentre[0] = (maxX + minX) * 0.5f;
	p->boxCentre[1] = (maxY + minY) * 0.5f;
	p->boxCentre[2] = (maxZ + minZ) * 0.5f;
	p->boxHalf[0] = (maxX - minX) * 0.5f;
	p->boxHalf[1] = (maxY - minY) * 0.5f;
	p->boxHalf[2] = (maxZ - minZ) * 0.5f;
}

void coll_free(CollPolytope* p) {
	if (p && p->heap) {
		free(p->verts);
		free(p->indices);
		p->verts = p->indices = NULL;
		p->heap = false;
	}
}

// GJKPolytope::GetPointImpl 0x8007C8B4 / GJKBoxPoly::GetPointImpl 0x8007D6AC (bit 0 of i takes
// -x, bit 1 -y, bit 2 -z).
void coll_point(const CollPolytope* p, int i, float out[3]) {
	if (p->type == COLL_PRIM_BOX) {
		out[0] = p->boxCentre[0] + ((i & 1) ? -p->boxHalf[0] : p->boxHalf[0]);
		out[1] = p->boxCentre[1] + ((i & 2) ? -p->boxHalf[1] : p->boxHalf[1]);
		out[2] = p->boxCentre[2] + ((i & 4) ? -p->boxHalf[2] : p->boxHalf[2]);
		return;
	}
	const uint8_t* v = p->verts + i * COLL_VERTEX_SIZE + 0x10;
	out[0] = rdf(v + 0);
	out[1] = rdf(v + 4);
	out[2] = rdf(v + 8);
}

// GJKPrimitive::GetBoundingBox 0x8007C438: a box's centre -+ half extents; a polytope's
// GetBoundingBox 0x8007CBBC, the min / max over its vertices from vertex 0.
void coll_bounding_box(const CollPolytope* p, float mn[3], float mx[3]) {
	if (p->type == COLL_PRIM_BOX) {
		for (int k = 0; k < 3; k++) {
			mn[k] = p->boxCentre[k] - p->boxHalf[k];
			mx[k] = p->boxCentre[k] + p->boxHalf[k];
		}
		return;
	}
	if (p->numVerts <= 0) {
		mn[0] = mn[1] = mn[2] = mx[0] = mx[1] = mx[2] = 0.0f;  // NFSUG-3DS: retail reads vertex 0
		return;
	}
	float q[3];
	coll_point(p, 0, q);
	for (int k = 0; k < 3; k++)
		mn[k] = mx[k] = q[k];
	for (int i = 1; i < p->numVerts; i++) {
		coll_point(p, i, q);
		for (int k = 0; k < 3; k++) {
			if (q[k] < mn[k])
				mn[k] = q[k];
			if (q[k] > mx[k])
				mx[k] = q[k];
		}
	}
}

// RideInfo::GetDefaultCollisionVolumeNameHash 0x8018A634 ("_CV" at 0x80285DD8).
uint32_t coll_default_cv_hash(const uint8_t* cti) {
	if (!cti)
		return 0;
	char base[0x21];
	memcpy(base, cti + 0x20, 0x20);  // CarTypeInfo +0x20, the base model name
	base[0x20] = 0;
	return cp_hash_seeded("_CV", cp_hash(base));
}

// RideInfo::GetCollisionVolumeNameHash 0x8018A540 ("CV" at 0x80285DDC; GetPart = RideInfo +0x44c,
// IsPartEnabled = the s8 at RideInfo +0x6a4).
uint32_t coll_cv_hash(const uint8_t* cti, const CarPart* const parts[CP_NUM_SLOTS],
                      const uint8_t enabled[CP_NUM_SLOTS]) {
	if (!cti)
		return 0;
	uint32_t h = coll_default_cv_hash(cti);
	if (!parts)
		return h;
	const CarPart* body = parts[5];     // BODY
	const CarPart* wide = parts[6];     // WIDE_BODY
	const CarPart* part = NULL;
	if (body && enabled && enabled[5])
		part = body;
	else if (wide && enabled && enabled[6])
		part = wide;
	if (part)
		h = cp_attr(part, cp_hash("CV"), h);
	return h;
}

// CarCollisionBody::__ct 0x80071FE4, from the volume lookup on.
bool coll_car_body_init(CollCarBody* b, uint32_t cvHash, uint32_t defaultHash, const float cog[3],
                        int driverClass) {
	memset(b, 0, sizeof *b);
	CollPolytope* poly = coll_find(cvHash, NULL);
	if (!poly)
		poly = coll_find(defaultHash, NULL);
	if (!poly) {
		// No hull: new GJKBoxPoly from the constants at 0x8026F4F0..0x8026F504, already in
		// car (CG) space, so it is not moved.
		coll_box_init(&b->own, -2.217f, -0.971f, -0.2f, 2.165f, 0.971f, 0.624f);
		b->prim = &b->own;
		b->ownsPrim = true;
	} else {
		b->prim = poly;
		if (poly->cogMoved && driverClass != COLL_DRIVER_TRAFFIC) {
			// Another car moved the shared hull to its CG: work on a copy put back at the
			// model's origin.
			if (!coll_clone(&b->own, poly))
				return false;
			b->ownsPrim = true;
			coll_reset_cog(&b->own);
			poly = b->prim = &b->own;
		}
		// Traffic shares a hull another car has already moved, CG and all.
		if (!poly->cogMoved)
			coll_move_cog(poly, cog);  // Car +0x20: CarPhysicsInfo +0x00
	}
	coll_build_bounding_volumes(b);
	return true;
}

void coll_car_body_free(CollCarBody* b) {
	if (b->ownsPrim)
		coll_free(&b->own);
	memset(b, 0, sizeof *b);
}

// DynamicCollisionBody::BuildBoundingVolumes 0x800707B4. Every accumulator starts at 0, so the
// box always holds the CG. NFSUG-3DS: retail's square roots are frsqrte with two Newton steps
// (and 0 at or below 5e-11); sqrtf here.
static float bbv_len(float sq) {
	return sq > 5e-11f ? sqrtf(sq) : 0.0f;
}

void coll_build_bounding_volumes(CollCarBody* b) {
	const CollPolytope* p = b->prim;
	float maxR = 0.0f, maxRXY = 0.0f;
	float mn[3] = {0.0f, 0.0f, 0.0f}, mx[3] = {0.0f, 0.0f, 0.0f};
	for (int i = 0; i < p->numVerts; i++) {
		float q[3];
		coll_point(p, i, q);
		float xy = q[0] * q[0] + q[1] * q[1];
		float rXY = bbv_len(xy);
		float r = bbv_len(xy + q[2] * q[2]);
		if (r > maxR)
			maxR = r;
		if (rXY > maxRXY)
			maxRXY = rXY;
		for (int k = 0; k < 3; k++) {
			if (q[k] < mn[k])
				mn[k] = q[k];
			if (q[k] > mx[k])
				mx[k] = q[k];
		}
	}
	b->radius = maxR;               // +0xe0
	memcpy(b->bbMin, mn, sizeof mn);  // +0xe4
	memcpy(b->bbMax, mx, sizeof mx);  // +0xf4
	b->radiusXY = maxRXY + 0.05f;   // +0xdc
	b->above = mx[2] + 0.05f;       // +0xd8
	b->below = -mn[2] + 0.05f;      // +0xd4
	float bmn[3], bmx[3];
	coll_bounding_box(p, bmn, bmx);  // +0x114: the primitive's own box, without the origin
	for (int k = 0; k < 3; k++)
		b->centre[k] = (bmn[k] + bmx[k]) * 0.5f;
}

void coll_stock_cog(const uint8_t* cti, float cog[3]) {
	const uint8_t* cpi = cti + 0x110;
	cog[0] = rdf(cpi + 0);
	cog[1] = rdf(cpi + 4);
	cog[2] = rdf(cpi + 8);
}
