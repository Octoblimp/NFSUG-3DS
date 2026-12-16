// collworld -- the race cars against the track polygons and each other (collworld.h). New for
// NFSUG-3DS: retail's GJK (SCEA_GJKdistance and the primitives' support functions), the
// TrackPolygonCollisionBody / witness / Contact / Collision machinery and
// World::DoTimestepCollisions, ported from the GameCube Speed.elf for up to CW_MAX_CARS dynamic
// car bodies against the static track polygons and against each other (CarCollisionBody vs
// CarCollisionBody: GJK between the two hulls, the impulse on both). Constants carry their
// Speed.elf addresses.
//
// Not ported (each also marked where it would go):
//   * Smokeables (#107) collide with the cars only (smokeable.c keeps them on the ground) and do
//     not Break (no child art in the PC data). World objects (WorldObjectCollisionBody, worldobj.c)
//     are kinematic bodies the cars hit.
//   * FinishMovement's replay events (Collision::IsTwoCarCollision 0x8006dad8): the PC game has
//     no replays.
//   * SCEA_GJKsimplexPair::DistanceSqr 0x800789c8 is not transcribed: distance_sqr below is an
//     equivalent (the distance between the two simplices' hulls and the points that give it).
#include "collworld.h"

#include <math.h>
#include <string.h>

#include "brandom.h"

// ---- small vector helpers ----------------------------------------------------------------------

static float dot3(const float a[3], const float b[3]) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void sub3(float o[3], const float a[3], const float b[3]) {
	o[0] = a[0] - b[0];
	o[1] = a[1] - b[1];
	o[2] = a[2] - b[2];
}

static void cross3(float o[3], const float a[3], const float b[3]) {  // bCross
	const float x = a[1] * b[2] - a[2] * b[1];
	const float y = a[2] * b[0] - a[0] * b[2];
	const float z = a[0] * b[1] - a[1] * b[0];
	o[0] = x;
	o[1] = y;
	o[2] = z;
}

// bLength's form in these functions: sqrt, 0 at or under 5e-11 (0x8026f72c and others).
static float len3(const float a[3]) {
	const float d = dot3(a, a);
	return d > 5e-11f ? sqrtf(d) : 0.0f;
}

static void normalize3(float a[3]) {  // bNormalize
	const float l = sqrtf(dot3(a, a));
	if (l > 0.0f)
		for (int k = 0; k < 3; k++)
			a[k] /= l;
}

// bEqual(a, b, eps).
static bool equal3(const float a[3], const float b[3], float eps) {
	return fabsf(a[0] - b[0]) <= eps && fabsf(a[1] - b[1]) <= eps && fabsf(a[2] - b[2]) <= eps;
}

static const float k_identity[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
static const float k_zero[3] = {0, 0, 0};

// bMulMatrix(out, M, v): v as a row vector times the rows, plus row 3.
static void mat_mul(const CwMatrix* m, const float v[3], float o[3]) {
	const float x = v[0], y = v[1], z = v[2];
	for (int k = 0; k < 3; k++)
		o[k] = x * m->r[0][k] + y * m->r[1][k] + z * m->r[2][k] + m->t[k];
}

// bMulMatrix with the witness's transposed copy (+0x168 / +0x1e8; its row 3 is (0, 0, 0, 1)):
// a world direction into the primitive's frame.
static void mat_tmul(const CwMatrix* m, const float d[3], float o[3]) {
	const float x = dot3(m->r[0], d), y = dot3(m->r[1], d), z = dot3(m->r[2], d);
	o[0] = x;
	o[1] = y;
	o[2] = z;
}

static uint16_t rd16(const uint8_t* p) {
	uint16_t v;
	memcpy(&v, p, 2);
	return v;
}
static void wr16(uint8_t* p, uint16_t v) {
	memcpy(p, &v, 2);
}
static float rdf(const uint8_t* p) {
	float v;
	memcpy(&v, p, 4);
	return v;
}
static void wrf(uint8_t* p, float v) {
	memcpy(p, &v, 4);
}

// ---- GJK primitives ----------------------------------------------------------------------------

#define GJK_INITIAL_BEST (-9.16e36f)  // 0x8026fa94 / 0x8026fac4

// GetPointImpl (polytope 0x8007c8b4, box 0x8007d6ac, wafer 0x8007d4b4): point i in the
// primitive's frame (a wafer's are already world).
static void prim_point(const CwPrim* p, int i, float o[3]) {
	if (p->wafer)
		memcpy(o, p->wafer->p[i], 3 * sizeof(float));
	else
		coll_point(p->poly, i, o);
}

// PORT: GetSPImpl's visit stamp is bRandom(0xffff) + bGetTicker(); a counter never repeats a
// recent one.
static uint16_t s_stamp;

// GJKPolytope::GetSPImpl 0x8007c908: hill-climb from `start` (the previous support), the
// first vertex's higher neighbours queued when the hull has more than 16 vertices
// (AlwaysUseHillClimbing r13-0x7740 = 0 after that), else a linear scan. The vertices' +0xe
// stamp and +0x20 dot are written in place, as retail writes them.
static int sp_polytope(const CollPolytope* p, const float d[3], const CwMatrix* m, int start, float out[3]) {
	float l[3];
	mat_tmul(m, d, l);
	if (++s_stamp == 0)
		s_stamp = 1;
	const uint16_t st = s_stamp;
	uint8_t* V = p->verts;
#define VTX(i) (V + (i) * COLL_VERTEX_SIZE)
#define VDOT(v) (rdf((v) + 0x10) * l[0] + rdf((v) + 0x14) * l[1] + rdf((v) + 0x18) * l[2])
	enum { QMAX = 64 };
	int queue[QMAX], qh = 0, qt = 0;
	int res = -1;
	bool climb = p->numVerts > 16;
	if (start < 0 || start >= p->numVerts)
		start = 0;
	queue[qt++] = start;
	while (qh < qt) {
		uint8_t* v = VTX(queue[qh]);
		const int vi = queue[qh++];
		if (rd16(v + 0xe) != st) {
			wrf(v + 0x20, VDOT(v));
			wr16(v + 0xe, st);
		}
		const float vd = rdf(v + 0x20);
		const int nn = (int16_t)rd16(v + 8);
		if (nn == 0) {
			res = -1;
		} else {
			res = vi;
			const int first = (int16_t)rd16(v + 0xa);
			for (int k = first; k < first + nn; k++) {
				const int ni = (int16_t)rd16(p->indices + 2 * k);
				uint8_t* nv = VTX(ni);
				if (rd16(nv + 0xe) != st)
					wrf(nv + 0x20, VDOT(nv));
				if (vd < rdf(nv + 0x20)) {
					res = -1;
					if (climb && rd16(nv + 0xe) != st && qt < QMAX)
						queue[qt++] = ni;
				}
				wr16(nv + 0xe, st);
			}
			climb = false;  // AlwaysUseHillClimbing (r13-0x7740) = 0
		}
		if (res >= 0)
			break;
	}
	if (res < 0) {
		float best = GJK_INITIAL_BEST;
		for (int i = 0; i < p->numVerts; i++) {
			uint8_t* v = VTX(i);
			if (rd16(v + 0xe) != st) {
				wr16(v + 0xe, st);
				wrf(v + 0x20, VDOT(v));
			}
			const float dv = rdf(v + 0x20);
			if (best < dv || best == GJK_INITIAL_BEST) {
				res = i;
				best = dv;
			}
		}
	}
	const uint8_t* v = VTX(res);
	float lp[3] = {rdf(v + 0x10), rdf(v + 0x14), rdf(v + 0x18)};
	mat_mul(m, lp, out);
	return (int16_t)rd16(v + 0xc);
#undef VTX
#undef VDOT
}

// GJKBoxPoly::GetSPImpl 0x8007d748: per axis the half extent's sign (bits 1 / 2 / 4 for -).
static int sp_box(const CollPolytope* p, const float d[3], const CwMatrix* m, float out[3]) {
	float l[3], q[3];
	mat_tmul(m, d, l);
	int idx = 0;
	for (int k = 0; k < 3; k++) {
		q[k] = p->boxHalf[k];
		if (l[k] < 0.0f) {  // 0x8026fad4
			q[k] = -q[k];
			idx |= 1 << k;
		}
		q[k] += p->boxCentre[k];
	}
	mat_mul(m, q, out);
	return idx;
}

// GJKWafer::GetSPImpl 0x8007d508: the largest dot over the world points (the first half only
// while it has a thickness but is not thick).
static int sp_wafer(const CwWafer* w, const float d[3], float out[3]) {
	int n = w->count;
	if (0.0f < w->thickness && w->thick == 0)  // 0x8026fac8
		n /= 2;
	int best = -1;
	float bd = GJK_INITIAL_BEST;
	for (int i = 0; i < n; i++) {
		const float dv = dot3(w->p[i], d);
		if (bd < dv || bd == GJK_INITIAL_BEST) {
			best = i;
			bd = dv;
		}
	}
	if (best < 0)
		return 0;
	memcpy(out, w->p[best], 3 * sizeof(float));
	return w->idx[best];
}

static int prim_support(const CwPrim* p, const float d[3], const CwMatrix* m, int start, float out[3]) {
	if (p->wafer)
		return sp_wafer(p->wafer, d, out);
	if (p->poly->type == COLL_PRIM_BOX)
		return sp_box(p->poly, d, m, out);
	return sp_polytope(p->poly, d, m, start, out);
}

// GJKWafer::Init 0x8007cd1c (FillGJKWafer r13-0x773c = 0: no centre point).
static void wafer_init(CwWafer* w, const TrackPolygon* t, const float origin[3], float thickness) {
	memset(w, 0, sizeof *w);  // the ctor 0x8007cc40
	w->thickness = thickness;
	const int n = equal3(t->v[2], t->v[3], 0.001f) ? 3 : 4;  // 0x8026faa0
	w->count = n;
	for (int i = 0; i < n; i++) {
		sub3(w->p[i], t->v[i], origin);
		w->idx[i] = (int16_t)i;
		for (int k = 0; k < 3; k++)
			w->centre[k] += w->p[i][k];
	}
	memcpy(w->centreThick, w->centre, sizeof w->centre);
	for (int k = 0; k < 3; k++)
		w->centre[k] *= 1.0f / (float)n;  // 0x8026fab0
	if (0.0f < thickness) {  // 0x8026fa9c
		w->thick = 1;
		for (int i = 0; i < n; i++) {
			for (int k = 0; k < 3; k++) {
				w->p[n + i][k] = w->p[i][k] + t->n[k] * -thickness;
				w->centreThick[k] += w->p[n + i][k];
			}
			w->idx[n + i] = (int16_t)(n + i);
		}
		w->count = 2 * n;
	}
	for (int k = 0; k < 3; k++)
		w->centreThick[k] *= 1.0f / (float)w->count;
}

static bool wafer_thick_state(const CwWafer* w) {  // +0x1c8 && 0 < +0x1cc (0x8026fa84)
	return w->thick != 0 && 0.0f < w->thickness;
}

// ---- SCEA_GJKsimplexPair::DistanceSqr (PORT equivalent) ---------------------------------------
//
// The distance between the hull of the A simplex's points and the hull of the B simplex's: the
// closest point to the origin of the hull of the differences b_j - a_i, found by a small GJK
// over those (at most 16) points with an exact closest-point-on-simplex step. Writes v = closest
// B - closest A, the closest points, and keeps in each simplex only the points that support
// them. Returns |v|^2 (0 when the hulls meet).

// The closest point to the origin on the hull of n <= 4 points `w`: the best over the subsets
// whose affine projection of the origin has every weight >= 0. lam gets the weights.
// PORT: in double -- a track polygon's edges run to tens of metres against the car's few, and the
// Gram system of a long thin triangle loses centimetres in float.
static float closest_on_simplex(const float w[][3], int n, float lam[4]) {
	double best = 3.0e38;
	for (int mask = 1; mask < (1 << n); mask++) {
		int id[4], k = 0;
		for (int i = 0; i < n; i++)
			if (mask & (1 << i))
				id[k++] = i;
		double mu[3] = {0, 0, 0};
		if (k > 1) {
			// Gram system: sum_j (e_i . e_j) mu_j = -(e_i . p0), e_i = p_i - p0.
			double e[3][3], G[3][4];
			for (int i = 1; i < k; i++)
				for (int c = 0; c < 3; c++)
					e[i - 1][c] = (double)w[id[i]][c] - (double)w[id[0]][c];
			const int m = k - 1;
			double scale = 0.0;
			for (int i = 0; i < m; i++) {
				for (int j = 0; j < m; j++)
					G[i][j] = e[i][0] * e[j][0] + e[i][1] * e[j][1] + e[i][2] * e[j][2];
				G[i][m] = -(e[i][0] * w[id[0]][0] + e[i][1] * w[id[0]][1] + e[i][2] * w[id[0]][2]);
				if (G[i][i] > scale)
					scale = G[i][i];
			}
			bool ok = scale > 0.0;
			for (int c = 0; c < m && ok; c++) {  // Gaussian elimination, partial pivoting
				int piv = c;
				for (int r = c + 1; r < m; r++)
					if (fabs(G[r][c]) > fabs(G[piv][c]))
						piv = r;
				if (fabs(G[piv][c]) <= scale * 1e-12) {
					ok = false;
					break;
				}
				if (piv != c)
					for (int j = 0; j <= m; j++) {
						const double tmp = G[c][j];
						G[c][j] = G[piv][j];
						G[piv][j] = tmp;
					}
				for (int r = c + 1; r < m; r++) {
					const double f = G[r][c] / G[c][c];
					for (int j = c; j <= m; j++)
						G[r][j] -= f * G[c][j];
				}
			}
			if (!ok)
				continue;
			for (int c = m - 1; c >= 0; c--) {
				double s = G[c][m];
				for (int j = c + 1; j < m; j++)
					s -= G[c][j] * mu[j];
				mu[c] = s / G[c][c];
			}
		}
		double l0 = 1.0;
		bool inside = true;
		for (int i = 0; i < k - 1; i++) {
			if (mu[i] < 0.0)
				inside = false;
			l0 -= mu[i];
		}
		if (l0 < 0.0 || !inside)
			continue;
		double d2 = 0.0;
		for (int c = 0; c < 3; c++) {
			double p = l0 * w[id[0]][c];
			for (int i = 1; i < k; i++)
				p += mu[i - 1] * w[id[i]][c];
			d2 += p * p;
		}
		if (d2 < best) {
			best = d2;
			for (int i = 0; i < n; i++)
				lam[i] = 0.0f;
			lam[id[0]] = (float)l0;
			for (int i = 1; i < k; i++)
				lam[id[i]] = (float)mu[i - 1];
		}
	}
	return (float)best;
}

static float distance_sqr(CwSimplexPair* s, float v[3]) {
	int S[4][2], n = 1;
	float W[4][3], lam[4];
	S[0][0] = s->na - 1;
	S[0][1] = s->nb - 1;
	sub3(W[0], s->b[S[0][1]], s->a[S[0][0]]);
	float d2 = closest_on_simplex(W, n, lam);
	float c[3];
	for (int it = 0; it < 24; it++) {
		for (int k = 0; k < 3; k++) {
			c[k] = 0.0f;
			for (int i = 0; i < n; i++)
				c[k] += lam[i] * W[i][k];
		}
		d2 = dot3(c, c);
		if (d2 <= 1e-12f || n == 4)
			break;
		// The support of the differences along -c: the A point furthest along c, the B point
		// furthest along -c.
		int bi = 0, bj = 0;
		float ba = dot3(s->a[0], c), bb = dot3(s->b[0], c);
		for (int i = 1; i < s->na; i++)
			if (dot3(s->a[i], c) > ba) {
				ba = dot3(s->a[i], c);
				bi = i;
			}
		for (int j = 1; j < s->nb; j++)
			if (dot3(s->b[j], c) < bb) {
				bb = dot3(s->b[j], c);
				bj = j;
			}
		float wn[3];
		sub3(wn, s->b[bj], s->a[bi]);
		if (d2 - dot3(wn, c) <= d2 * 1e-6f)
			break;
		bool dup = false;
		for (int i = 0; i < n; i++)
			if (S[i][0] == bi && S[i][1] == bj)
				dup = true;
		if (dup)
			break;
		S[n][0] = bi;
		S[n][1] = bj;
		memcpy(W[n], wn, sizeof wn);
		n++;
		closest_on_simplex(W, n, lam);
		int m = 0;  // keep the supporting points only
		for (int i = 0; i < n; i++)
			if (lam[i] > 0.0f) {
				S[m][0] = S[i][0];
				S[m][1] = S[i][1];
				memcpy(W[m], W[i], sizeof W[i]);
				lam[m] = lam[i];
				m++;
			}
		n = m;
	}
	float ca[3] = {0, 0, 0}, cb[3] = {0, 0, 0};
	for (int i = 0; i < n; i++)
		for (int k = 0; k < 3; k++) {
			ca[k] += lam[i] * s->a[S[i][0]][k];
			cb[k] += lam[i] * s->b[S[i][1]][k];
		}
	// Reduce each simplex to the points used, in their old order.
	bool useA[4] = {false, false, false, false}, useB[4] = {false, false, false, false};
	for (int i = 0; i < n; i++) {
		useA[S[i][0]] = true;
		useB[S[i][1]] = true;
	}
	int m = 0;
	for (int i = 0; i < s->na; i++)
		if (useA[i]) {
			memmove(s->a[m], s->a[i], sizeof s->a[i]);
			s->ia[m++] = s->ia[i];
		}
	s->na = m;
	m = 0;
	for (int j = 0; j < s->nb; j++)
		if (useB[j]) {
			memmove(s->b[m], s->b[j], sizeof s->b[j]);
			s->ib[m++] = s->ib[j];
		}
	s->nb = m;
	memcpy(s->ca, ca, sizeof ca);
	memcpy(s->cb, cb, sizeof cb);
	if (d2 <= 1e-12f || n == 4) {  // PORT: the hulls meet
		v[0] = v[1] = v[2] = 0.0f;
		memcpy(s->dir, v, sizeof s->dir);
		return 0.0f;
	}
	sub3(v, cb, ca);
	memcpy(s->dir, v, sizeof s->dir);
	return dot3(v, v);
}

// SCEA_GJKsimplex::AddPoint 0x80078944: 0 when the index is there already.
static int add_point(int* idx, int* n, float pts[4][3], int i, const float p[3]) {
	for (int k = 0; k < *n; k++)
		if (idx[k] == i)
			return 0;
	if (*n >= 4)
		return 0;  // PORT: guard; DistanceSqr's reduction keeps it under 4
	idx[*n] = i;
	memcpy(pts[*n], p, 3 * sizeof(float));
	(*n)++;
	return 1;
}

// GJKWitness::SCEA_GJKdistance 0x8007b31c.
static float gjk_distance(CwGjk* g) {
	CwSimplexPair* s = &g->s;
	float v[3], d2;
	int lastA, lastB;
	float pa[3], pb[3];
	if (g->warm == 0) {
		float a0[3], b0[3];
		prim_point(&g->A, 0, pa);
		mat_mul(&g->mA, pa, a0);
		prim_point(&g->B, 0, pb);
		mat_mul(&g->mB, pb, b0);
		float d[3], nd[3];
		sub3(d, b0, a0);
		nd[0] = -d[0];
		nd[1] = -d[1];
		nd[2] = -d[2];
		lastA = prim_support(&g->A, d, &g->mA, 0, pa);
		lastB = prim_support(&g->B, nd, &g->mB, 0, pb);
		memcpy(s->a[0], pa, sizeof pa);
		memcpy(s->b[0], pb, sizeof pb);
		s->nb = 1;
		s->ia[0] = lastA;
		s->ib[0] = lastB;
		s->na = 1;
		memcpy(s->ca, pa, sizeof pa);
		memcpy(s->cb, pb, sizeof pb);
		sub3(v, s->cb, s->ca);
		d2 = dot3(v, v);
		if (d2 <= 0.001f)  // 0x8026fa34
			return 0.0f;
		g->warm = 1;
	} else {
		for (int i = 0; i < s->na; i++) {
			prim_point(&g->A, s->ia[i], pa);
			if (g->A.wafer)
				memcpy(s->a[i], pa, sizeof pa);
			else
				mat_mul(&g->mA, pa, s->a[i]);
		}
		for (int j = 0; j < s->nb; j++) {
			prim_point(&g->B, s->ib[j], pb);
			if (g->B.wafer)
				memcpy(s->b[j], pb, sizeof pb);
			else
				mat_mul(&g->mB, pb, s->b[j]);
		}
		lastA = s->ia[s->na - 1];  // GetPointImpl left the last one's index in the vertex
		lastB = s->ib[s->nb - 1];
		d2 = distance_sqr(s, v);
		if (d2 <= 0.001f)
			return 0.0f;
	}
	CwSimplexPair saved = *s;
	for (;;) {
		const float nv[3] = {-v[0], -v[1], -v[2]};
		lastA = prim_support(&g->A, v, &g->mA, lastA, pa);
		lastB = prim_support(&g->B, nv, &g->mB, lastB, pb);
		const int addA = add_point(s->ia, &s->na, s->a, lastA, pa);
		const int addB = add_point(s->ib, &s->nb, s->b, lastB, pb);
		if (addA == 0 && addB == 0)
			break;
		const float dn = distance_sqr(s, v);
		if (dn == 0.0f)
			return 0.0f;
		if (d2 <= dn) {
			*s = saved;
			break;
		}
		saved = *s;
		d2 = dn;
	}
	normalize3(s->dir);
	return d2 > 5e-11f ? sqrtf(d2) : 0.0f;  // 0x8026fa38
}

// The CollisionBodyWitness ctor's GJKWitness ctor + Initialize 0x8007bb1c.
static void gjk_init(CwGjk* g, CwPrim A, CwPrim B) {
	memset(g, 0, sizeof *g);
	g->dirty = 1;
	g->A = A;
	g->B = B;
	const CwWafer* w = A.wafer ? A.wafer : B.wafer;
	g->thickState = w && wafer_thick_state(w);  // 0x8026fa50
}

// GJKWitness::UpdateWorldMatrices 0x8007bb9c: dirty when either position moved over 0.001
// (0x8026fa54); the matrices are taken only then.
static void gjk_update_world(CwGjk* g, const float RA[3][3], const float pA[3], const float RB[3][3],
                             const float pB[3]) {
	if (!equal3(pA, g->posA, 0.001f) || !equal3(pB, g->posB, 0.001f))
		g->dirty = 1;
	if (g->dirty) {
		memcpy(g->mA.r, RA, sizeof g->mA.r);
		memcpy(g->mA.t, pA, sizeof g->mA.t);
		memcpy(g->mB.r, RB, sizeof g->mB.r);
		memcpy(g->mB.t, pB, sizeof g->mB.t);
		memcpy(g->posA, pA, sizeof g->posA);
		memcpy(g->posB, pB, sizeof g->posB);
	}
}

// GJKWitness::RecalcDistance 0x8007be04: a wafer's thickness change drops the warm start.
static float gjk_recalc(CwGjk* g) {
	if (!g->dirty)
		return g->dist;
	const CwPrim* ps[2] = {&g->A, &g->B};
	for (int i = 0; i < 2; i++) {
		if (!ps[i]->wafer)
			continue;
		const int st = wafer_thick_state(ps[i]->wafer);
		if (st != g->thickState) {
			g->thickState = st;
			g->warm = 0;
			break;
		}
	}
	g->dist = gjk_distance(g);
	memcpy(g->closestA, g->s.ca, sizeof g->closestA);
	memcpy(g->closestB, g->s.cb, sizeof g->closestB);
	g->dirty = 0;
	g->colliding = g->dist <= 0.0001f;  // 0x8026fa88
	g->near = g->dist <= 0.005f;        // 0x8026fa8c
	return g->dist;
}

// GJKWitness::IsColliding 0x8007bdec: *col = colliding; returns near.
static int gjk_is_colliding(const CwGjk* g, int* col) {
	if (col)
		*col = g->colliding;
	return g->near;
}

// ---- the bodies: retail's CollisionBody virtuals for a car and a track body --------------------
//
// A handle is a track body's index (0 .. CW_MAX_BODIES-1), a car slot's, CW_CAR_HANDLE(slot) =
// -1 - slot, a smokeable's, CW_SMOKE_HANDLE(i), or a world object's, CW_WOBJ_HANDLE(i).

static bool is_smoke(int h) {
	return h >= CW_SMOKE_BASE && h < CW_WOBJ_BASE;
}

static bool is_wobj(int h) {
	return h >= CW_WOBJ_BASE;
}

static CwWobj* hwobj(CollWorld* w, int h) {
	return &w->wobj[h - CW_WOBJ_BASE];
}

static bool is_track(int h) {
	return h >= 0 && h < CW_SMOKE_BASE;
}

static CwTrackBody* tbody(CollWorld* w, int h) {
	return &w->body[h];
}

static CwCar* hcar(CollWorld* w, int h) {
	return &w->car[-1 - h];
}

static CwSmoke* hsmoke(CollWorld* w, int h) {
	return &w->smoke[h - CW_SMOKE_BASE];
}

static int body_type(int h) {  // CollisionBody +0x14: 0 car, 1 smokeable, 3 track polygon, 4 world object
	return h < 0 ? 0 : is_smoke(h) ? 1 : is_wobj(h) ? 4 : 3;
}

static bool body_dynamic(int h) {  // +0x15
	return h < 0 || is_smoke(h) || is_wobj(h);
}

static void body_pos(CollWorld* w, int h, float o[3]) {
	if (h < 0)  // CarCollisionBody::GetPosition 0x8007263c: RigidBody +0x18
		memcpy(o, hcar(w, h)->sim->pos, 3 * sizeof(float));
	else if (is_smoke(h))  // DynamicCollisionBody: the RigidBody's
		memcpy(o, hsmoke(w, h)->pos, 3 * sizeof(float));
	else if (is_wobj(h))  // WorldObjectCollisionBody::GetPosition 0x801a2d4c: the WorldObject's
		memcpy(o, hwobj(w, h)->pos, 3 * sizeof(float));
	else  // TrackPolygonCollisionBody::GetPosition 0x80072e04: ZeroVector
		memcpy(o, k_zero, 3 * sizeof(float));
}

static void body_rot(CollWorld* w, int h, float R[3][3]) {
	if (h < 0)  // GetRotation 0x800726a8: RigidBody +0x28
		memcpy(R, hcar(w, h)->sim->R, 9 * sizeof(float));
	else if (is_smoke(h))
		memcpy(R, hsmoke(w, h)->R, 9 * sizeof(float));
	else if (is_wobj(h))  // GetRotation 0x801a2e00
		memcpy(R, hwobj(w, h)->R, 9 * sizeof(float));
	else
		memcpy(R, k_identity, 9 * sizeof(float));
}

// RigidBody +0x138 for a smokeable: the body-frame inverse inertia turned to world (row vectors:
// a world vector x goes to x R^T invI R).
void coll_smoke_world_inv_inertia(const CwSmoke* s, float o[3][3]) {
	float t[3][3];
	for (int i = 0; i < 3; i++)
		for (int k = 0; k < 3; k++)
			t[i][k] = s->invI[i][0] * s->R[0][k] + s->invI[i][1] * s->R[1][k] + s->invI[i][2] * s->R[2][k];
	for (int i = 0; i < 3; i++)
		for (int k = 0; k < 3; k++)
			o[i][k] = s->R[0][i] * t[0][k] + s->R[1][i] * t[1][k] + s->R[2][i] * t[2][k];
}

// RigidBody::ApplyImpulse: the velocity by J / m, the spin by the world inverse inertia times
// r x J.
void coll_smoke_apply_impulse(CwSmoke* s, const float j[3], const float r[3]) {
	float L[3], M[3][3];
	cross3(L, r, j);
	coll_smoke_world_inv_inertia(s, M);
	for (int k = 0; k < 3; k++) {
		s->v[k] += j[k] * s->massInv;
		s->w[k] += L[0] * M[0][k] + L[1] * M[1][k] + L[2] * M[2][k];
	}
}

// Smokeable::Awaken 0x801aaad4: in physics mode, awake, +0x150 stamped the first time. (The
// break emitters' AddAutoEmitter: smokeable.c's service_emitters.)
static void smoke_awaken(CollWorld* w, CwSmoke* s) {
	s->awake = true;
	if (s->awokeAt < 0.0f)
		s->awokeAt = w->clock;
}

// Smokeable::ConsiderImpulse 0x801aa5f8, with `j` the impulse the contact would give it and `r`
// its arm from the CG. Asleep and anchored (+0x144 over 0): the impulse's moment about the
// model's origin, |(r + offset) x J|, or |J| if larger, under the anchor holds it (1.0: it acts as
// a wall); over it the anchor breaks -- awake, +0x144 = 0, an opposite impulse scaled thr / |J|
// at the origin (-offset) -- and the contact's impulse is scaled the same. Not anchored: Awaken.
// The break strength (+0x148, info +0xc8) needs child art (DoesChildArtExist): no Break here.
static float smoke_consider(CollWorld* w, int h, const float j[3], const float r[3]) {
	CwSmoke* s = hsmoke(w, h);
	if (s->awake)
		return 1.0f;  // DAT_80288bec
	if (s->threshold == 0.0f) {  // DAT_80288bf0
		smoke_awaken(w, s);
		return 1.0f;
	}
	const float ro[3] = {r[0] + s->offset[0], r[1] + s->offset[1], r[2] + s->offset[2]};
	float m[3];
	cross3(m, ro, j);
	float mag = len3(m);
	const float jl = len3(j);
	if (mag < jl)
		mag = jl;
	if (mag < s->threshold)
		return 1.0f;
	const float sc = s->threshold / mag;
	const float jj[3] = {-j[0] * sc, -j[1] * sc, -j[2] * sc};
	const float at[3] = {-s->offset[0], -s->offset[1], -s->offset[2]};
	smoke_awaken(w, s);
	s->threshold = 0.0f;
	coll_smoke_apply_impulse(s, jj, at);  // Smokeable::ApplyImpulse (awake now)
	// ActivateAnchorEmitters: smokeable.c's service_emitters (threshold 0 from here).
	return sc;
}

// GetCurrentVelocities: DynamicCollisionBody 0x8007162c (RigidBody +0x8c / +0xac), static
// 0x80075870 (zero).
static void body_velocities(CollWorld* w, int h, float v[3], float wv[3]) {
	if (h < 0) {
		carsim_rb_velocity(hcar(w, h)->sim, v);
		carsim_angular_velocity(hcar(w, h)->sim, wv);
	} else if (is_smoke(h)) {
		memcpy(v, hsmoke(w, h)->v, 3 * sizeof(float));
		memcpy(wv, hsmoke(w, h)->w, 3 * sizeof(float));
	} else if (is_wobj(h)) {  // 0x801a2d88 / 0x801a2e3c: the WorldObject's
		memcpy(v, hwobj(w, h)->v, 3 * sizeof(float));
		memcpy(wv, hwobj(w, h)->w, 3 * sizeof(float));
	} else {
		memcpy(v, k_zero, 3 * sizeof(float));
		memcpy(wv, k_zero, 3 * sizeof(float));
	}
}

// GetMassInverse: CarCollisionBody 0x800724f8 caps RigidBody +0x134 at 0.540541 (0x8026f53c);
// static 0 (0x8026f788).
static float body_mass_inv(CollWorld* w, int h) {
	if (is_smoke(h)) {  // Smokeable::GetMassInverse 0x801ab218: 0 while anchored
		const CwSmoke* s = hsmoke(w, h);
		return s->threshold != 0.0f ? 0.0f : s->massInv;
	}
	if (h >= 0)
		return 0.0f;
	const float m = carsim_mass(hcar(w, h)->sim);
	const float im = m > 0.0f ? 1.0f / m : 0.0f;
	return im <= 0.540541f ? im : 0.540541f;
}

// The inertia scale: 0.4 (0x8026f544 / 0x8026f55c), 1 in DampeningMode 1 (Car +0x38, after a
// wild collision: the hits turn the car with its whole inertia).
static float car_inertia_scale(const CwCar* k) {
	return k->sim->dampMode == 1 ? 1.0f : 0.4f;
}

// GetInertiaTensorInverse: CarCollisionBody 0x8007252c (the body-frame tensor's rows x the
// scale); StaticCollisionBody the zero matrix (0x80307ce8).
static void body_inv_inertia(CollWorld* w, int h, float o[3][3]) {
	if (is_smoke(h) && hsmoke(w, h)->threshold == 0.0f) {  // Smokeable 0x801ab238: +0x138
		coll_smoke_world_inv_inertia(hsmoke(w, h), o);
		return;
	}
	if (h >= 0) {  // static, or an anchored smokeable: ZeroMatrix
		memset(o, 0, 9 * sizeof(float));
		return;
	}
	carsim_inverse_inertia(hcar(w, h)->sim, o);
	const float s = car_inertia_scale(hcar(w, h));
	for (int r = 0; r < 3; r++)
		for (int k = 0; k < 3; k++)
			o[r][k] *= s;
}

static float body_bounciness(CollWorld* w, int h) {
	if (is_wobj(h))  // WorldObjectCollisionBody::GetBounciness 0x801a3074
		return 0.1f;
	if (is_smoke(h))  // Smokeable::GetBounciness 0x801ab2a0: info +0xcc
		return hsmoke(w, h)->bounce;
	return h < 0 ? 0.1f /* 0x8026f7a0 */ : 0.1f /* 0x8026f78c */;
}

// GetFriction: CarCollisionBody 0x80075aa8 0.3 (0x8026f7a4); TrackPolygonCollisionBody
// 0x80072e20 0.3 (0x8026f5f0) on a flag 2 / 8 polygon, else RoadCollisionFriction 0.6
// (r13-0x7804).
static float body_friction(CollWorld* w, int h) {
	if (h < 0)
		return 0.3f;
	if (is_smoke(h))  // Smokeable::GetFriction 0x801ab2ac: info +0xe0
		return hsmoke(w, h)->friction;
	if (is_wobj(h))  // WorldObjectCollisionBody::GetFriction 0x801a3080
		return 0.3f;
	const uint8_t f = tbody(w, h)->poly.flags;
	return (f & 2) || (f & 8) ? 0.3f : 0.6f;
}

// ConsiderImpulse: CarCollisionBody 0x80075a08 1.0 (0x8026f79c), static 1.0 (0x8026f794),
// Smokeable 0x801aa5f8 (smoke_consider).
static float body_consider(CollWorld* w, int h, const float j[3], const float r[3]) {
	return is_smoke(h) ? smoke_consider(w, h, j, r) : 1.0f;
}

// GetMaxBackupTime: DynamicCollisionBody 0x800759b0 (+0x70), static 1000 (0x8026f784).
// PORT: a smokeable does not move in the cars' step, so it backs up as a static body does.
static float body_max_backup(CollWorld* w, int h) {
	return h < 0 ? hcar(w, h)->dt : 1000.0f;
}

// IsMoveable: CarCollisionBody 0x80075a14 (!Car::IsMovementDoused 0x8002a178), static false.
// Smokeable::IsMoveable 0x801ab278: not anchored.
static bool body_moveable(CollWorld* w, int h) {
	if (is_smoke(h))
		return hsmoke(w, h)->threshold == 0.0f;
	return h < 0 && !carsim_movement_doused(hcar(w, h)->sim);
}

// AreCollisionsEnabled: the car 0x800724d4 (r13-0x7874 == 0 and !+0x19), static !+0x19.
// PORT: a car slot not stepped this frame (or with no hull) has its collisions off.
static bool body_enabled(CollWorld* w, int h) {
	if (is_smoke(h))  // Smokeable::AreCollisionsEnabled 0x801ab208: !+0x19
		return w->enabled && hsmoke(w, h)->used;
	if (is_wobj(h))  // WorldObjectCollisionBody::AreCollisionsEnabled 0x801a2ccc: !+0x19
		return w->enabled && hwobj(w, h)->used && hwobj(w, h)->enabled;
	return w->enabled && (h >= 0 || hcar(w, h)->active);
}

// IsBlinking: CarCollisionBody 0x80075a40 (Car::IsBlinking 0x80026914, the reset flash, carsim's
// flag; or Car::IsPoofed, a knocked-out AI car's poof); CollisionBody 0x8007573c false.
static bool body_blinking(CollWorld* w, int h) {
	return h < 0 && (hcar(w, h)->sim->blinking || hcar(w, h)->sim->poofed);
}

// TrackPolygonCollisionBody::IsWallish 0x80072e48: |n.z| < 0.1 (0x8026f5f4).
static bool body_wallish(CollWorld* w, int h) {
	return is_track(h) && fabsf(tbody(w, h)->poly.n[2]) < 0.1f;
}

// CollisionBody +0x18 / +0x1a: the witness and Collision counts.
static void body_count(CollWorld* w, int h, int witnesses, int collisions) {
	if (h < 0) {
		hcar(w, h)->witnesses += witnesses;
		hcar(w, h)->collisions += collisions;
	} else if (is_smoke(h)) {
		hsmoke(w, h)->witnesses += witnesses;
		hsmoke(w, h)->collisions += collisions;
	} else if (is_wobj(h)) {
		hwobj(w, h)->witnesses += witnesses;
		hwobj(w, h)->collisions += collisions;
	} else {
		tbody(w, h)->witnesses += witnesses;
		tbody(w, h)->collisions += collisions;
	}
}

// DynamicCollisionBody::UpdatePosition 0x80070cb4: the 2D box (position -+ radiusXY) and +0x104,
// the hull's centre through the BeginMove snapshot. (SetBBoxMinMax 0x8007032c re-sorts the body
// list; car_order below sorts it when it is walked.)
static void car_update_position(CwCar* k) {
	const float* p = k->sim->pos;
	const float r = k->vol->radiusXY;
	k->bbMin[0] = p[0] - r;
	k->bbMin[1] = p[1] - r;
	k->bbMax[0] = p[0] + r;
	k->bbMax[1] = p[1] + r;
	const float* c = k->vol->centre;
	for (int i = 0; i < 3; i++)
		k->centre[i] = c[0] * k->snapR[0][i] + c[1] * k->snapR[1][i] + c[2] * k->snapR[2][i] + k->snapPos[i];
}

// DynamicCollisionBody::BeginMove 0x80070d9c: the rotation, position and velocity (GetVelocity,
// the rigid body's) before the move, and its time.
static void car_begin_move(CwCar* k, float dt) {
	memcpy(k->snapR, k->sim->R, sizeof k->snapR);
	memcpy(k->snapPos, k->sim->pos, sizeof k->snapPos);
	carsim_rb_velocity(k->sim, k->snapVel);
	k->dt = dt;
}

// DynamicCollisionBody::Interpolate 0x80070ef0: `t` seconds back from the current pose, the
// position and every rotation element linear between the snapshot and now (dt under 1e-6,
// 0x8026f448: now).
static void body_interpolate(CollWorld* w, int h, float t, float pos[3], float R[3][3]) {
	if (is_smoke(h)) {  // PORT: where it is (it moves outside the step)
		memcpy(pos, hsmoke(w, h)->pos, 3 * sizeof(float));
		memcpy(R, hsmoke(w, h)->R, 9 * sizeof(float));
		return;
	}
	if (is_wobj(h)) {  // PORT: the same
		memcpy(pos, hwobj(w, h)->pos, 3 * sizeof(float));
		memcpy(R, hwobj(w, h)->R, 9 * sizeof(float));
		return;
	}
	if (h >= 0) {  // StaticCollisionBody::Interpolate 0x80075798
		memcpy(pos, k_zero, 3 * sizeof(float));
		memcpy(R, k_identity, 9 * sizeof(float));
		return;
	}
	const CwCar* k = hcar(w, h);
	const CarSim* c = k->sim;
	if (1e-6f <= k->dt) {
		const float f = (k->dt - t) / k->dt;
		for (int i = 0; i < 3; i++) {
			pos[i] = k->snapPos[i] + (c->pos[i] - k->snapPos[i]) * f;
			for (int j = 0; j < 3; j++)
				R[i][j] = k->snapR[i][j] + (c->R[i][j] - k->snapR[i][j]) * f;
		}
	} else {
		memcpy(pos, c->pos, 3 * sizeof(float));
		memcpy(R, c->R, 9 * sizeof(float));
	}
}

// DynamicCollisionBody::Backup 0x80071448 (with InterpolateVelocity 0x80071360, 1e-6 at
// 0x8026f44c): the interpolated pose, P = the interpolated velocity x mass; L is kept.
static void body_backup(CollWorld* w, int h, float t) {
	if (h >= 0)
		return;  // StaticCollisionBody::Backup: nothing
	CwCar* k = hcar(w, h);
	float pos[3], R[3][3], v[3], cur[3];
	body_interpolate(w, h, t, pos, R);
	carsim_rb_velocity(k->sim, cur);
	if (1e-6f <= k->dt) {
		const float f = (k->dt - t) / k->dt;
		for (int i = 0; i < 3; i++)
			v[i] = k->snapVel[i] + (cur[i] - k->snapVel[i]) * f;
	} else {
		memcpy(v, cur, sizeof v);
	}
	carsim_set_state(k->sim, pos, R, v);
}

static void body_set_position(CollWorld* w, int h, const float p[3]) {
	if (h < 0)  // DynamicCollisionBody::SetPosition 0x80075950
		carsim_set_position(hcar(w, h)->sim, p);
	else if (is_smoke(h))
		memcpy(hsmoke(w, h)->pos, p, 3 * sizeof(float));
}

static void body_recompute_aux(CollWorld* w, int h) {
	if (h < 0)  // DynamicCollisionBody::RecomputeAuxilliaries 0x800715e8
		carsim_recompute_auxiliaries(hcar(w, h)->sim);
}

// CarCollisionBody::ApplyImpulse 0x800726f0: J scaled down for a body lighter than 1.85 t
// (inverse mass over 0.540541, 0x8026f54c), into the rigid body with the inertia scale.
static void body_apply_impulse(CollWorld* w, int h, const float j[3], const float r[3]) {
	if (is_smoke(h)) {  // Smokeable::ApplyImpulse 0x801ab1cc: only while awake
		if (hsmoke(w, h)->awake)
			coll_smoke_apply_impulse(hsmoke(w, h), j, r);
		return;
	}
	if (h >= 0)
		return;  // StaticCollisionBody::ApplyImpulse: nothing
	CwCar* k = hcar(w, h);
	const float m = carsim_mass(k->sim);
	const float im = m > 0.0f ? 1.0f / m : 0.0f;
	const float s = 0.540541f < im ? 0.540541f / im : 1.0f;  // 0x8026f548 = 1
	const float J[3] = {j[0] * s, j[1] * s, j[2] * s};
	carsim_apply_impulse_scaled(k->sim, J, r, car_inertia_scale(k));
	// AddDamage 0x80072828 (CarDamage, |J|): the caller's damageHook. AnimateCollisionReaction
	// 0x800728c0 calls Car::StartForceImpact 0x80028b5c, an empty function in retail.
	const float jl = len3(J);
	if (w->damageHook)
		w->damageHook(w->damageCtx, -1 - h, jl, r);
	memcpy(w->stats.lastJ, J, sizeof J);
	if (jl > w->stats.maxJ)
		w->stats.maxJ = jl;
	memcpy(k->stats.lastJ, J, sizeof J);
	if (jl > k->stats.maxJ)
		k->stats.maxJ = jl;
}

// CarCollisionBody::Move 0x8007247c: BeginMove, Car::Move (ResetDampenMode, PhysicsMover::Move;
// Car::Move's gear and reset bookkeeping are racescene.c's), UpdatePosition (PredictiveCollision
// r13-0x7b48 = 0).
static void body_move(CollWorld* w, int h, float dt) {
	if (h >= 0)
		return;
	CwCar* k = hcar(w, h);
	car_begin_move(k, dt);
	carsim_reset_dampen_mode(k->sim, k->collisions);
	carsim_move_physics(k->sim, dt);
	car_update_position(k);
}

// The 2D box test with margin 0 (0x8026f348 / 0x8026f484 / 0x8026f4c8).
static bool boxes_overlap(const float amin[2], const float amax[2], const float bmin[2], const float bmax[2]) {
	return amin[0] <= bmax[0] && bmin[0] <= amax[0] && amin[1] <= bmax[1] && bmin[1] <= amax[1];
}

static void body_box(CollWorld* w, int h, float mn[2], float mx[2]) {
	if (h < 0) {
		memcpy(mn, hcar(w, h)->bbMin, 2 * sizeof(float));
		memcpy(mx, hcar(w, h)->bbMax, 2 * sizeof(float));
	} else if (is_smoke(h)) {
		memcpy(mn, hsmoke(w, h)->bbMin, 2 * sizeof(float));
		memcpy(mx, hsmoke(w, h)->bbMax, 2 * sizeof(float));
	} else if (is_wobj(h)) {
		memcpy(mn, hwobj(w, h)->bbMin, 2 * sizeof(float));
		memcpy(mx, hwobj(w, h)->bbMax, 2 * sizeof(float));
	} else {
		memcpy(mn, tbody(w, h)->bbMin, 2 * sizeof(float));
		memcpy(mx, tbody(w, h)->bbMax, 2 * sizeof(float));
	}
}

static CwPrim body_prim(CollWorld* w, int h) {
	CwPrim p = {NULL, NULL};
	if (h < 0)
		p.poly = hcar(w, h)->vol->prim;
	else if (is_smoke(h))
		p.poly = hsmoke(w, h)->prim;
	else if (is_wobj(h))
		p.poly = hwobj(w, h)->vol.prim;
	else
		p.wafer = &tbody(w, h)->wafer;
	return p;
}

// ---- witnesses and Collisions ------------------------------------------------------------------

// CollisionBodyWitness::__ct 0x8006e224.
static int witness_create(CollWorld* w, int a, int b) {
	int i = 0;
	while (i < CW_MAX_WITNESSES && w->witness[i].used)
		i++;
	if (i == CW_MAX_WITNESSES)
		return -1;
	CwWitness* x = &w->witness[i];
	memset(x, 0, sizeof *x);
	x->used = true;
	x->a = a;
	x->b = b;
	CwPrim pa = body_prim(w, a), pb = body_prim(w, b);
	gjk_init(&x->gjk, pa, pb);
	w->order[w->nOrder++] = i;
	body_count(w, a, 1, 0);
	body_count(w, b, 1, 0);
	return i;
}

// CollisionBodyWitness::EndCollision 0x8006e824.
static void witness_end_collision(CollWorld* w, CwWitness* x) {
	if (!x->collision)
		return;
	x->collision = false;
	body_count(w, x->a, 0, -1);
	body_count(w, x->b, 0, -1);
}

// CollisionBodyWitness::__dt 0x8006e378: a track body goes with its last witness.
static void witness_destroy(CollWorld* w, int i) {
	CwWitness* x = &w->witness[i];
	witness_end_collision(w, x);
	body_count(w, x->a, -1, 0);
	body_count(w, x->b, -1, 0);
	const int hs[2] = {x->a, x->b};
	for (int k = 0; k < 2; k++)
		if (body_type(hs[k]) == 3 && tbody(w, hs[k])->witnesses <= 0)
			tbody(w, hs[k])->used = false;
	x->used = false;
	for (int k = 0; k < w->nOrder; k++)
		if (w->order[k] == i) {
			memmove(&w->order[k], &w->order[k + 1], (size_t)(w->nOrder - k - 1) * sizeof(int));
			w->nOrder--;
			break;
		}
}

// CollisionBodyWitness::HasExpired 0x8006e89c: no Collision, and the boxes apart (or neither in
// physics mode -- a car always is -- or collisions off on either).
static bool witness_expired(CollWorld* w, const CwWitness* x) {
	if (x->collision)
		return false;
	float amin[2], amax[2], bmin[2], bmax[2];
	body_box(w, x->a, amin, amax);
	body_box(w, x->b, bmin, bmax);
	if (boxes_overlap(amin, amax, bmin, bmax) && body_enabled(w, x->a) && body_enabled(w, x->b))
		return false;
	return true;
}

// GetCollision 0x8006e760 -> BeginCollision 0x8006e79c -> Collision::__ct 0x8006c9e8.
static void witness_get_collision(CollWorld* w, CwWitness* x, const float p[3]) {
	if (x->collision)
		return;
	x->collision = true;
	body_count(w, x->a, 0, 1);
	body_count(w, x->b, 0, 1);
	x->collStart = x->collLastImpulse = w->clock;
	memcpy(x->collPoint, p, sizeof x->collPoint);
	memcpy(x->collStartPoint, p, sizeof x->collStartPoint);
	memset(x->collNormal, 0, sizeof x->collNormal);
	memset(x->collImpulse, 0, sizeof x->collImpulse);
	x->collImpulseSum = 0.0f;
	x->collWild = false;
	// EAXSound::CreateCollision: racescene.c's sound pass over the witnesses (ugengine_collision).
	// Left out: IsWallInvolved's smokeable count (+0x124).
}

// CheckForWildCollision 0x8006d204's arm for car body `h` (`sgn` 1 for the Collision's first
// body, -1 for its second: j is the impulse on the first), with the held impulse m (30 .. 50):
// Collision +0x10 and DampeningMode 1, then two kicks through CarCollisionBody::ApplyImpulse.
static void wild_collision(CollWorld* w, CwWitness* x, int h, float sgn, const float p[3], const float j[3], float m) {
	CwCar* k = hcar(w, h);
	CarSim* c = k->sim;
	const int slot = -1 - h;
	x->collWild = true;  // Collision +0x10
	carsim_set_dampen_mode(c, 1);
	if (slot < CW_MAX_CARS)
		w->wild[slot] = true;
	float pos[3], v[3], wv[3], R[3][3];
	body_pos(w, h, pos);
	body_velocities(w, h, v, wv);  // GetVelocity: the rigid body's
	body_rot(w, h, R);
	float r[3] = {p[0] - pos[0], p[1] - pos[1], p[2] - pos[2]};
	float d[3] = {j[0] * sgn, j[1] * sgn, j[2] * sgn};
	normalize3(d);  // bNormalize: a zero vector stays zero
	normalize3(v);
	const float dot = dot3(d, v);
	// A hit against the car's motion (cos under -0.97, 0x8026f0f0): a sideways kick, along the
	// hit's part across the motion, of -cos x m x 0.2 (0x8026f0f4), level.
	if (dot < -0.97f) {
		float s[3] = {d[0] - v[0] * dot, d[1] - v[1] * dot, d[2] - v[2] * dot};
		normalize3(s);
		const float f = -dot * m * 0.2f;
		const float J[3] = {s[0] * f, s[1] * f, 0.0f};
		body_apply_impulse(w, h, J, r);
	}
	// The upward kick's point: the contact in the car's frame, level with the CG.
	float lo[3];
	for (int q = 0; q < 3; q++)
		lo[q] = dot3(r, R[q]);
	lo[2] = 0.0f;
	bool kick = false;
	if (-0.97f <= dot) {
		// Two cars: the point's side pushed out by 1.19 (0x8026f104), held within 0.595
		// (0x8026f100) of the front track (CarPhysicsInfo wheels 0 / 1, y).
		kick = true;
		lo[1] *= 1.19f;
		const float cap = fabsf(c->wheel[0].pos[1] - c->wheel[1].pos[1]) * 0.595f;
		if (cap < lo[1])
			lo[1] = cap;
		else if (lo[1] < -cap)
			lo[1] = -cap;
	} else {
		// Head on: World::Random(100) over 49 moves the point to the other end (x -1.1,
		// 0x8026f0f8); one well off the centre line (0x8026f0fc) comes in to 0.2 of it.
		kick = true;
		const int rn = w->seed ? b_random_seeded(100, w->seed) : b_random(100);
		if (49 < rn)
			lo[0] *= -1.1f;
		if (0.13f < fabsf(lo[1]))
			lo[1] *= 0.2f;
	}
	if (kick) {
		for (int q = 0; q < 3; q++)
			r[q] = lo[0] * R[0][q] + lo[1] * R[1][q] + lo[2] * R[2][q];
		// |cos| x m x 0.0675 (0x8026f10c), x 1.2 in a drag race (0x8026f108), within +-4.1 of that
		// scale (0x8026f110 / 0x8026f114).
		const float sc = w->drag ? 1.2f : 1.0f;
		float up = fabsf(dot) * m * 0.0675f * sc;
		if (up < sc * -4.1f)
			up = sc * -4.1f;
		if (sc * 4.1f < up)
			up = sc * 4.1f;
		const float J[3] = {0.0f, 0.0f, up};
		body_apply_impulse(w, h, J, r);
	}
	// The crash camera (0x8006d874): at 35 or more (DAT_8026f0e0) in a two-car collision. The
	// caller checks the rest (not a drift race, a human's car, IsJumpCamAvailable).
	if (35.0f <= m && slot < CW_MAX_CARS)
		w->crash[slot] = true;
}

// Collision::AddImpulse 0x8006cca0: the sums and the last impulse's time / point / scrape.
static void collision_add_impulse(CollWorld* w, CwWitness* x, const float p[3], const float j[3], float scrape) {
	for (int k = 0; k < 3; k++)
		x->collImpulse[k] += j[k];
	x->collImpulseSum += len3(j);
	x->collLastImpulse = w->clock;
	memcpy(x->collPoint, p, sizeof x->collPoint);
	x->collScrape = scrape;
	// +0x54: bNormalize(J) (0x8006cff4; retail only within the effects' 50 m of a player, which
	// is all that reads it).
	memcpy(x->collNormal, j, sizeof x->collNormal);
	normalize3(x->collNormal);
	// MiscStyleManager::RegisterCollisionImpulse for each colliding car that is a player's
	// (0x8006d090): the hook (style.c) picks the player's.
	if (w->impulseHook)
		w->impulseHook(w->impulseCtx, w, (int)(x - w->witness));
	// The sparks and smoke by terrain (TerrainEffectEmitters::TriggerEffect, particles.c): the
	// scrape inherits the slower body's velocity.
	// Smokeable::IsTouchingACar 0x801ab058 (read by ConsiderSleeping through +0x154).
	if (is_smoke(x->b) && x->a < 0)
		hsmoke(w, x->b)->touchCar = w->clock;
	if (is_smoke(x->a) && x->b < 0)
		hsmoke(w, x->a)->touchCar = w->clock;
	if (w->fxHook) {
		// WorldObjectCollisionBody::GetTerrainType 0x801a306c: 0.
		const int ta = x->a < 0 ? 28 : is_smoke(x->a) ? hsmoke(w, x->a)->terrain : is_wobj(x->a) ? 0 : tbody(w, x->a)->poly.terrain;
		const int tb = x->b < 0 ? 28 : is_smoke(x->b) ? hsmoke(w, x->b)->terrain : is_wobj(x->b) ? 0 : tbody(w, x->b)->poly.terrain;
		float va[3], vb[3], wv[3];
		body_velocities(w, x->a, va, wv);
		body_velocities(w, x->b, vb, wv);
		const float* slow = len3(vb) < len3(va) ? vb : va;
		w->fxHook(w->fxCtx, ta, tb, p, j, scrape, slow);
	}
	// CheckForWildCollision 0x8006d204's drag arm: each car body in the collision (CollisionBody
	// +0x14 == 0) in physics mode (Car +0x28 == 1: every race car here) is totalled when the
	// impulse, held at 50 (DAT_8026f0dc), is 35 or more (DAT_8026f0e0; 15, DAT_8026f0e4, against
	// two world objects, 0x24cebc53 / 0x427a6453: no world-object bodies here).
	float m = len3(j);
	if (m - 50.0f >= 0.0f)
		m = 50.0f;
	if (w->drag) {
		if (35.0f <= m) {
			if (x->a < 0 && -1 - x->a < CW_MAX_CARS)
				w->totalled[-1 - x->a] = true;
			if (x->b < 0 && -1 - x->b < CW_MAX_CARS)
				w->totalled[-1 - x->b] = true;
		}
	}
	// Its other arm, for each car in DampeningMode 0 at an impulse of 30 or more (DAT_8026f0ec)
	// in a two-car collision (or a car / world-object one: no world objects here).
	if (30.0f <= m && x->a < 0 && x->b < 0)
		for (int i = 0; i < 2; i++) {
			const int h = i == 0 ? x->a : x->b;
			if (hcar(w, h)->sim->dampMode == 0)
				wild_collision(w, x, h, i == 0 ? 1.0f : -1.0f, p, j, m);
		}
	// The sounds (StartCollisionSample / PlayScrapeCollision within 100 m of a player): racescene.c
	// scans the live Collisions for ugengine. The rumble for a player's car (TriggerPortRumble):
	// PORT, none on a 3DS.
}

// ResetTrackPolygonThickness 0x8006f858 (SetTrackPolygonThickness 0x8006f6dc acts only between
// a track polygon and a smokeable, so it does nothing for a car).
static void witness_reset_thickness(CollWorld* w, CwWitness* x) {
	if (body_type(x->a) == 3)
		tbody(w, x->a)->wafer.thick = 0;
	else if (body_type(x->b) == 3)
		tbody(w, x->b)->wafer.thick = 0;
}

static void witness_update_world(CollWorld* w, CwWitness* x, const float RA[3][3], const float pA[3],
                                 const float RB[3][3], const float pB[3]) {
	(void)w;
	gjk_update_world(&x->gjk, RA, pA, RB, pB);
}

// ---- Contact -----------------------------------------------------------------------------------

// Contact::FindWaferNormal 0x80073764: the polygon's normal, facing the dynamic body's side of
// the wafer's centre (the thick centre while thick). UseOriginalWaferNormal (r13-0x7798) = 0;
// UseNormalCaching (r13-0x779c) = 1 caches only for a smokeable, so a car's side is worked out
// each time, from its +0x104.
static void find_wafer_normal(CollWorld* w, CwWitness* x, float n[3], int wafer, int dyn) {
	const CwTrackBody* tb = tbody(w, wafer);
	const float* c = wafer_thick_state(&tb->wafer) ? tb->wafer.centreThick : tb->wafer.centre;
	const float* p = hcar(w, dyn)->centre;  // a car (type 0): its +0x104
	const float s = (p[0] - c[0]) * tb->poly.n[0] + (p[1] - c[1]) * tb->poly.n[1] + (p[2] - c[2]) * tb->poly.n[2];
	const float sign = 0.0f <= s ? 1.0f : -1.0f;  // 0x8026f6c4
	for (int k = 0; k < 3; k++)
		n[k] = tb->poly.n[k] * sign;
	x->normalCache = sign > 0.0f ? 1 : 2;
}

// Contact::Crowbar 0x800739d8: from the contact time's poses, push the bodies apart along the
// normal in growing steps (0.005, +0.01 a step to 0.1; z of the push within +-0.15) until the
// witness no longer collides; gives up after 20. Each moveable body takes the whole push (A -,
// B +), so two cars part by twice it.
static void contact_crowbar(CollWorld* w, CwContact* ct, float t) {
	CwWitness* x = &w->witness[ct->witness];
	float pA[3], RA[3][3], pB[3], RB[3][3], n[3];
	body_interpolate(w, ct->a, t, pA, RA);
	body_interpolate(w, ct->b, t, pB, RB);
	if (body_type(ct->a) == 3) {
		find_wafer_normal(w, x, n, ct->a, ct->b);
	} else if (body_type(ct->b) == 3) {
		find_wafer_normal(w, x, n, ct->b, ct->a);
		for (int k = 0; k < 3; k++)
			n[k] = -n[k];
	} else if (body_type(ct->b) == 1 || body_type(ct->a) == 1) {
		// Two dynamic bodies, one a smokeable: the other's velocity direction (A's as it is, B's
		// reversed), so the car backs out the way it came; the positions' B - A if it is still.
		const int other = body_type(ct->b) == 1 ? ct->a : ct->b;
		float v[3], wv[3];
		body_velocities(w, other, v, wv);
		if (other == ct->b)
			for (int k = 0; k < 3; k++)
				v[k] = -v[k];
		if (len3(v) > 1e-3f)
			memcpy(n, v, sizeof v);
		else
			sub3(n, pB, pA);
		normalize3(n);
	} else {
		// Two cars: the interpolated positions' B - A, normalised (bNormalize).
		sub3(n, pB, pA);
		normalize3(n);
	}
	float d = 0.0f, step = 0.005f;  // 0x8026f6d4 / 0x8026f6dc
	float push[3];
	for (int it = 0;;) {
		d += step;
		if (step < 0.1f)  // 0x8026f6e0
			step += 0.01f;  // 0x8026f6e4
		for (int k = 0; k < 3; k++)
			push[k] = n[k] * d;
		if (push[2] > 0.15f)  // 0x8026f6e8
			push[2] = 0.15f;
		else if (push[2] < -0.15f)  // 0x8026f6ec
			push[2] = -0.15f;
		float qa[3], qb[3];
		memcpy(qa, pA, sizeof qa);
		memcpy(qb, pB, sizeof qb);
		if (body_moveable(w, ct->a))
			sub3(qa, qa, push);
		if (body_moveable(w, ct->b))
			for (int k = 0; k < 3; k++)
				qb[k] += push[k];
		witness_update_world(w, x, RA, qa, RB, qb);
		gjk_recalc(&x->gjk);
		int col = 0;
		const int nr = gjk_is_colliding(&x->gjk, &col);
		if (!nr || !col)
			break;
		if (++it > 19) {
			w->stats.crowbarFails++;
			return;
		}
	}
	memcpy(ct->sep, push, sizeof push);
}

// Contact::FindContactTime 0x80073554: 8 bisections of how far back the contact began, from 0
// to the shorter GetMaxBackupTime; colliding there goes further back, apart goes nearer, near
// but apart ends it. Still colliding at the last: Crowbar.
static float contact_find_time(CollWorld* w, CwContact* ct) {
	CwWitness* x = &w->witness[ct->witness];
	ct->sep[0] = ct->sep[1] = ct->sep[2] = 0.0f;
	float lo = 0.0f;  // 0x8026f6bc
	float hi = body_max_backup(w, ct->a);
	const float hb = body_max_backup(w, ct->b);
	if (hb < hi)
		hi = hb;
	// SetTrackPolygonThickness(1): nothing for a car.
	float t = 0.0f;
	int col = 0;
	for (int i = 0; i < 8; i++) {
		t = (hi - lo) * 0.5f + lo;  // 0x8026f6c0
		float pA[3], RA[3][3], pB[3], RB[3][3];
		body_interpolate(w, ct->a, t, pA, RA);
		body_interpolate(w, ct->b, t, pB, RB);
		witness_update_world(w, x, RA, pA, RB, pB);
		gjk_recalc(&x->gjk);
		gjk_is_colliding(&x->gjk, &col);
		if (!col) {
			hi = t;
			if (gjk_is_colliding(&x->gjk, NULL)) {
				witness_reset_thickness(w, x);
				return t;
			}
		} else {
			lo = t;
		}
	}
	if (col)
		contact_crowbar(w, ct, t);
	witness_reset_thickness(w, x);
	return t;
}

// Contact::FindContactPointAndNormal 0x800744d0: the closest points' middle; the normal from A
// to B (a wafer's, facing the other body; two dynamic bodies: closest B - closest A, or the
// positions' B - A when those are under 1e-6 apart).
static void contact_point_normal(CollWorld* w, CwContact* ct, float p[3], float n[3]) {
	CwWitness* x = &w->witness[ct->witness];
	for (int k = 0; k < 3; k++)
		p[k] = (x->gjk.closestA[k] + x->gjk.closestB[k]) * 0.5f;  // 0x8026f6f4
	if (!body_dynamic(ct->a)) {
		find_wafer_normal(w, x, n, ct->a, ct->b);
	} else if (!body_dynamic(ct->b)) {
		find_wafer_normal(w, x, n, ct->b, ct->a);
		for (int k = 0; k < 3; k++)
			n[k] = -n[k];
	} else {
		sub3(n, x->gjk.closestB, x->gjk.closestA);
		const float l = len3(n);  // 0x8026f6f8
		if (1e-6f <= l) {  // 0x8026f704
			for (int k = 0; k < 3; k++)
				n[k] *= 1.0f / l;
		} else {
			float pa[3], pb[3];
			body_pos(w, ct->a, pa);
			body_pos(w, ct->b, pb);
			sub3(n, pb, pa);
			normalize3(n);
		}
	}
}

// DenominatorTerm 0x800747e0: n . ((M (r x n)) x r), M the GetInertiaTensorInverse matrix
// applied to the world vector as it is (retail's).
static float denominator_term(const float M[3][3], const float r[3], const float n[3]) {
	float a[3], b[3], c[3];
	cross3(a, r, n);
	for (int k = 0; k < 3; k++)
		b[k] = a[0] * M[0][k] + a[1] * M[1][k] + a[2] * M[2][k];
	cross3(c, b, r);
	return dot3(n, c);
}

// Contact::IsCarSideWallContact 0x80075374: a car against a wallish track body, hit where the
// arm is within 0.9 (0x8026f748) of square to the car's nose. (Never two cars.)
static bool car_side_wall_contact(CollWorld* w, int a, const float ra[3], int b, const float rb[3]) {
	int car = 0;
	const float* r = NULL;
	if (body_type(a) == 0 && body_type(b) == 3 && body_wallish(w, b)) {
		car = a;
		r = ra;
	} else if (body_type(b) == 0 && body_type(a) == 3 && body_wallish(w, a)) {
		car = b;
		r = rb;
	} else {
		return false;
	}
	float u[3] = {r[0], r[1], r[2]}, R[3][3];
	normalize3(u);
	body_rot(w, car, R);
	return fabsf(dot3(R[0], u)) < 0.9f;
}

// Contact::CollisionImpulse 0x80074860. Between two cars: e 0.1, friction 0.3, both inverse
// masses and inertias in the denominator, and the floor 0.3 / the larger inverse mass; the
// static-contact branches (the upright car's 0.1 rub and the over-30 m/s bleed) need one body
// with inverse mass 0, so they never apply.
static void contact_impulse(CollWorld* w, CwContact* ct) {
	CwWitness* x = &w->witness[ct->witness];
	const int A = ct->a, B = ct->b;
	float p[3], n[3];
	contact_point_normal(w, ct, p, n);
	witness_get_collision(w, x, p);
	float pa[3], pb[3], rA[3], rB[3];
	body_pos(w, A, pa);
	body_pos(w, B, pb);
	sub3(rA, p, pa);
	sub3(rB, p, pb);
	memcpy(w->stats.lastNormal, n, sizeof n);
	if (A < 0)
		memcpy(hcar(w, A)->stats.lastNormal, n, sizeof n);
	if (B < 0)
		for (int k = 0; k < 3; k++)
			hcar(w, B)->stats.lastNormal[k] = -n[k];
	for (;;) {
		float vA[3], wA[3], vB[3], wB[3], cA[3], cB[3], rel[3], vt[3];
		body_velocities(w, A, vA, wA);
		body_velocities(w, B, vB, wB);
		cross3(cA, wA, rA);  // GetContactPointVelocity 0x80074764: v + w x r
		cross3(cB, wB, rB);
		for (int k = 0; k < 3; k++) {
			cA[k] += vA[k];
			cB[k] += vB[k];
		}
		sub3(rel, cB, cA);
		const float vn = dot3(rel, n);
		for (int k = 0; k < 3; k++)
			vt[k] = rel[k] + n[k] * -vn;
		if (0.0f <= vn)  // 0x8026f710
			return;
		float e = body_bounciness(w, A) < body_bounciness(w, B) ? body_bounciness(w, B) : body_bounciness(w, A);
		if (car_side_wall_contact(w, A, rA, B, rB))
			e *= 0.5f;  // 0x8026f714
		const float imA = body_mass_inv(w, A), imB = body_mass_inv(w, B);
		float MA[3][3], MB[3][3];
		body_inv_inertia(w, A, MA);
		body_inv_inertia(w, B, MB);
		const float dA = denominator_term(MA, rA, n), dB = denominator_term(MB, rB, n);
		const float imMax = imB < imA ? imA : imB;
		float j = (-(e + 1.0f) * vn) / (imA + imB + dA + dB);  // 0x8026f718 = 1
		const float jmin = 0.3f / imMax;  // MinimumContactImpulseFactor r13-0x778c
		if (j < jmin)
			j = jmin;
		// J = n x j; ConsiderImpulse(J, rB) on B, (-J, rA) on A.
		const float Jn[3] = {n[0] * j, n[1] * j, n[2] * j}, Jm[3] = {-Jn[0], -Jn[1], -Jn[2]};
		float sB = body_consider(w, B, Jn, rB);
		float sA = body_consider(w, A, Jm, rA);
		if (sA == -57575.0f || sB == -57575.0f)  // 0x8026f71c
			return;
		bool stop = true;
		if (0.0f <= sA) {
			if (0.0f <= sB)
				stop = false;
			else
				sB = -sB;
		} else {
			sA = -sA;
		}
		const float s = sB < sA ? sB : sA;
		const float jn = s * j;
		const float fA = body_friction(w, A), fB = body_friction(w, B);
		float mu = fB < fA ? fA : fB;
		// An upright car (up.z over 0.7, 0x8026f724) against an immovable friction-0.3 body
		// rubs at 0.1 (0x8026f728) and loses speed above 30 m/s.
		int car = 0;
		bool upright = false;
		float R[3][3];
		if (imA == 0.0f && fB == 0.3f && body_type(B) == 0) {  // 0x8026f720
			body_rot(w, B, R);
			if (0.7f < R[2][2]) {
				car = B;
				upright = true;
			}
		}
		if (!upright && imB == 0.0f && fA == 0.3f && body_type(A) == 0) {
			body_rot(w, A, R);
			if (0.7f < R[2][2]) {
				car = A;
				upright = true;
			}
		}
		if (upright)
			mu = 0.1f;
		const float vtl = len3(vt);
		float jt = jn * mu;
		if (vtl < 1.0f)  // MaxFrictionScrapeSpeed r13-0x7780
			jt *= vtl / 1.0f;
		float T[3] = {0, 0, 0};
		if (1e-5f < vtl)  // 0x8026f730
			for (int k = 0; k < 3; k++)
				T[k] = vt[k] * (-jt / vtl);
		float JB[3], JA[3];
		for (int k = 0; k < 3; k++) {
			JB[k] = n[k] * jn + T[k];
			JA[k] = -JB[k];
		}
		if (upright) {
			float v[3], wv[3];
			body_velocities(w, car, v, wv);  // GetVelocity: the rigid body's
			const float speed = len3(v);
			if (30.0f < speed) {  // 0x8026f734
				float kk = -0.025f;  // 0x8026f738
				if (speed * kk < -0.4f)  // 0x8026f73c
					kk = -0.4f / speed;
				const float H[3] = {v[0] * kk, v[1] * kk, 0.0f};
				float* Jc = imA == 0.0f ? JB : JA;
				float* rc = imA == 0.0f ? rB : rA;
				const float jl = len3(Jc);
				for (int k = 0; k < 3; k++)
					Jc[k] += H[k];
				if (1.0f < speed + jl) {
					const float f = jl / (speed / 1.75f + jl);  // 0x8026f740
					for (int k = 0; k < 3; k++)
						rc[k] *= f;
				}
			}
		}
		collision_add_impulse(w, x, p, JA, vtl);
		// After a wild collision (Collision +0x10), a car body on four wheels takes the impulse
		// level with its CG: the arm loses its part along the car's up axis (Car +0xac).
		if (x->collWild) {
			for (int i = 0; i < 2; i++) {
				const int h = i == 0 ? A : B;
				float* rr = i == 0 ? rA : rB;
				if (h >= 0 || hcar(w, h)->sim->wheelsDown != 4)
					continue;
				const float* u = hcar(w, h)->sim->R[2];
				const float dd = dot3(rr, u);
				for (int q = 0; q < 3; q++)
					rr[q] -= u[q] * dd;
			}
		}
		// IsCarSmokeableWallContact: a smokeable with witnesses of its own against walls (+0x124)
		// -- none here.
		body_apply_impulse(w, B, JB, rB);
		body_apply_impulse(w, A, JA, rA);
		if (s == 1.0f || stop)
			return;
	}
}

// CarCollisionBody 0x80072414 -> Car::SetToPhysicsMode for a car not in physics mode (+0x1b): a
// traffic car on its TrafficMover (the CwCarStep's toPhysics: TrafficController::SetToPhysicsMode).
// A racer always is in physics mode.
static void body_set_to_physics(CollWorld* w, int h) {
	if (h >= 0)
		return;
	CwCar* k = hcar(w, h);
	if (k->physics)
		return;
	if (k->toPhysics)
		k->toPhysics(k->ctx);
	k->physics = true;
}

// Contact::Resolve 0x80073efc.
static void contact_resolve(CollWorld* w, CwContact* ct) {
	body_set_to_physics(w, ct->a);  // SetToPhysicsMode on both
	body_set_to_physics(w, ct->b);
	body_backup(w, ct->a, ct->t);
	body_backup(w, ct->b, ct->t);
	float pa[3], pb[3];
	body_pos(w, ct->a, pa);
	body_pos(w, ct->b, pb);
	if (body_moveable(w, ct->a))
		sub3(pa, pa, ct->sep);
	if (body_moveable(w, ct->b))
		for (int k = 0; k < 3; k++)
			pb[k] += ct->sep[k];
	body_set_position(w, ct->a, pa);
	body_set_position(w, ct->b, pb);
	body_recompute_aux(w, ct->a);
	body_recompute_aux(w, ct->b);
	contact_impulse(w, ct);
	body_recompute_aux(w, ct->a);
	body_recompute_aux(w, ct->b);
	body_move(w, ct->a, ct->t);
	body_move(w, ct->b, ct->t);
}

// bList::AddSorted 0x80167408 with Contact::ContactTimeSorting 0x80073478: before the first
// contact backed up less (MinimumTimeDifferenceForSimultaneousContact r13-0x77ac is -5.0001, so
// the time always decides): the earliest contact first, ties in arrival order.
static void contact_add_sorted(CollWorld* w, const CwContact* ct) {
	if (w->nContacts >= CW_MAX_CONTACTS)
		return;
	int i = 0;
	while (i < w->nContacts && !(w->contact[i].t < ct->t))
		i++;
	memmove(&w->contact[i + 1], &w->contact[i], (size_t)(w->nContacts - i) * sizeof *ct);
	w->contact[i] = *ct;
	w->nContacts++;
}

// Contact::RemoveContacts 0x80073298: every contact involving body h.
static void contact_remove(CollWorld* w, int h) {
	int m = 0;
	for (int i = 0; i < w->nContacts; i++)
		if (w->contact[i].a != h && w->contact[i].b != h)
			w->contact[m++] = w->contact[i];
	w->nContacts = m;
}

// CollisionBodyWitness::TestForContact 0x8006fbb0.
static void witness_test(CollWorld* w, int wi) {
	CwWitness* x = &w->witness[wi];
	if (!body_enabled(w, x->a) || !body_enabled(w, x->b))
		return;
	const int hs[2] = {x->a, x->b};
	w->stats.tests++;
	for (int k = 0; k < 2; k++)
		if (hs[k] < 0)
			hcar(w, hs[k])->stats.tests++;
	// SetTrackPolygonThickness: nothing for a car.
	float RA[3][3], pA[3], RB[3][3], pB[3];
	body_rot(w, x->a, RA);
	body_pos(w, x->a, pA);
	body_rot(w, x->b, RB);
	body_pos(w, x->b, pB);
	witness_update_world(w, x, RA, pA, RB, pB);
	gjk_recalc(&x->gjk);
	int col = 0;
	gjk_is_colliding(&x->gjk, &col);
	witness_reset_thickness(w, x);
	if (!col)
		return;
	// A Contact unless both bodies are dynamic and either one is blinking (IsBlinking, vtable
	// +0xdc). With a contact every car in the pair gets its +0x12c stamp, and its +0x134 too when
	// the other body IsYawControlInducingCollisionBody 0x8006e9c0 (a car, a smokeable, or a track
	// polygon with flag 2; carsim.c steer_max reads it); a blinking pair's cars get +0x130.
	const bool contact = (!body_blinking(w, x->a) && !body_blinking(w, x->b)) || !body_dynamic(x->a) ||
	                     !body_dynamic(x->b);
	for (int k = 0; k < 2; k++) {
		if (hs[k] >= 0)
			continue;
		if (contact) {
			hcar(w, hs[k])->lastPenetration = w->clock;
			const int o = hs[1 - k];
			if (body_type(o) != 3 || (tbody(w, o)->poly.flags & 2))
				hcar(w, hs[k])->sim->yawHitAt = hcar(w, hs[k])->sim->clock;
		} else
			hcar(w, hs[k])->lastBlinkPass = w->clock;
	}
	if (!contact)
		return;
	CwContact ct;
	memset(&ct, 0, sizeof ct);
	ct.a = x->a;
	ct.b = x->b;
	ct.witness = wi;
	ct.t = contact_find_time(w, &ct);
	w->stats.contacts++;
	for (int k = 0; k < 2; k++)
		if (hs[k] < 0)
			hcar(w, hs[k])->stats.contacts++;
	contact_add_sorted(w, &ct);
}

// ---- the track bodies --------------------------------------------------------------------------

// PORT: a track body keeps a copy of its polygon, found again by the polygon's record.
static int find_body(const CollWorld* w, int rec) {
	for (int i = 0; i < CW_MAX_BODIES; i++)
		if (w->body[i].used && w->body[i].poly.rec == rec)
			return i;
	return -1;
}

// DynamicCollisionBody::TrackPolygonCheck 0x80071e1c: the polygon's plane is within reach of the
// car's volumes -- |distance| < |up . n| x (below, or above when the car is on the back side) +
// sin x radiusXY.
static bool track_polygon_check(const CwCar* k, const TrackPolygon* t) {
	const CarSim* c = k->sim;
	float cs = dot3(c->R[2], t->n);
	if (1.0f < cs)  // 0x8026f4cc
		cs = 1.0f;
	const float s2 = 1.0f - cs * cs;
	const float sn = 5e-11f < s2 ? sqrtf(s2) : 0.0f;  // 0x8026f4d0
	const float dist = dot3(c->pos, t->n) - t->d;
	float h = k->vol->below;
	if (cs * dist < 0.0f)  // 0x8026f4d8
		h = k->vol->above;
	return fabsf(dist) < fabsf(cs) * h + sn * k->vol->radiusXY;
}

// DynamicCollisionBody::CreateTrackPolygonCollisionBodies 0x80071bfc: up to 48 of the car's
// coordinate's polygons with no body yet (any car's: a body is shared), in the car's box and in
// reach, sorted by their record, each a TrackPolygonCollisionBody (ctor 0x80072a14: a 1 m thick
// wafer at origin 0, 0x8026f5b0 / 0x8026f5ac) until the pool is full.
static void create_track_bodies(CollWorld* w, const CwCar* k) {
	const TrackPolygon* cand[48];
	int n = 0;
	const TopoCoord* tc = &k->coord;
	for (int i = 0; i < tc->n && i < TOPO_MAX_POLYS; i++) {
		const TrackPolygon* t = &tc->poly[tc->order[i]];
		if (find_body(w, t->rec) >= 0)
			continue;
		bool dup = false;  // PORT: a polygon the list holds twice (flags 2 and 8) counts once
		for (int j = 0; j < n; j++)
			if (cand[j]->rec == t->rec)
				dup = true;
		if (dup)
			continue;
		if (boxes_overlap(k->bbMin, k->bbMax, t->bbMin, t->bbMax) && track_polygon_check(k, t) && n < 48)
			cand[n++] = t;
	}
	for (bool swapped = n > 1; swapped;) {  // the bubble sort, by the record (retail: its address)
		swapped = false;
		for (int i = 0; i + 1 < n; i++)
			if (cand[i + 1]->rec < cand[i]->rec) {
				const TrackPolygon* tmp = cand[i];
				cand[i] = cand[i + 1];
				cand[i + 1] = tmp;
				swapped = true;
			}
	}
	for (int i = 0; i < n; i++) {
		int b = 0;
		while (b < CW_MAX_BODIES && w->body[b].used)
			b++;
		if (b == CW_MAX_BODIES)
			return;  // bIsSlotPoolFull
		CwTrackBody* tb = &w->body[b];
		memset(tb, 0, sizeof *tb);
		tb->used = true;
		tb->poly = *cand[i];
		wafer_init(&tb->wafer, &tb->poly, k_zero, 1.0f);
		memcpy(tb->bbMin, tb->poly.bbMin, sizeof tb->bbMin);  // SetBBoxMinMax 0x8007032c
		memcpy(tb->bbMax, tb->poly.bbMax, sizeof tb->bbMax);
	}
}

// DoesWitnessExist 0x8006ff44 (retail: a bit per ordered pair of body ids, both orders set).
static bool witness_exists(const CollWorld* w, int a, int b) {
	for (int k = 0; k < w->nOrder; k++) {
		const CwWitness* x = &w->witness[w->order[k]];
		if ((x->a == a && x->b == b) || (x->a == b && x->b == a))
			return true;
	}
	return false;
}

// The body list's order (r13-0x594c, kept sorted by SetBBoxMinMax 0x8007032c with
// CollisionBodyFlipFunction 0x80070264): box max x, then the body id. PORT: the ids are the car
// slots, then CW_MAX_CARS + the track body's index.
static bool body_list_before(CollWorld* w, int a, int b) {
	float amn[2], amx[2], bmn[2], bmx[2];
	body_box(w, a, amn, amx);
	body_box(w, b, bmn, bmx);
	if (amx[0] != bmx[0])
		return amx[0] < bmx[0];
	const int ia = a < 0 ? -1 - a : is_smoke(a) ? CW_MAX_CARS + CW_MAX_BODIES + a - CW_SMOKE_BASE
	             : is_wobj(a) ? CW_MAX_CARS + CW_MAX_BODIES + CW_MAX_SMOKE + a - CW_WOBJ_BASE : CW_MAX_CARS + a;
	const int ib = b < 0 ? -1 - b : is_smoke(b) ? CW_MAX_CARS + CW_MAX_BODIES + b - CW_SMOKE_BASE
	             : is_wobj(b) ? CW_MAX_CARS + CW_MAX_BODIES + CW_MAX_SMOKE + b - CW_WOBJ_BASE : CW_MAX_CARS + b;
	return ia < ib;
}

// DynamicCollisionBody::MaybeCreateWitnesses 0x800717b4 for car `slot`: the track bodies, then a
// witness (this car as A) for every body -- track body or other car -- whose box meets the car's,
// that has collisions on and no witness with it yet, in the body list's order (the sweep over it
// between the car's box -+ the widest body, r13-0x7800, finds the same bodies).
static void maybe_create_witnesses(CollWorld* w, int slot) {
	const int self = CW_CAR_HANDLE(slot);
	CwCar* k = &w->car[slot];
	if (!body_enabled(w, self))
		return;
	if (topo_ready())
		create_track_bodies(w, k);
	int cand[CW_MAX_BODIES + CW_MAX_CARS + CW_MAX_SMOKE + CW_MAX_WOBJ], n = 0;
	for (int j = -CW_MAX_CARS; j < CW_MAX_BODIES + CW_MAX_SMOKE + CW_MAX_WOBJ; j++) {
		// the other cars, then the track bodies, then the smokeables, then the world objects
		const int h = j < 0 ? CW_CAR_HANDLE(-1 - j) : j < CW_MAX_BODIES ? j
		            : j < CW_MAX_BODIES + CW_MAX_SMOKE ? CW_SMOKE_HANDLE(j - CW_MAX_BODIES)
		                                               : CW_WOBJ_HANDLE(j - CW_MAX_BODIES - CW_MAX_SMOKE);
		if (h == self || (is_track(h) && !w->body[h].used) || (h < 0 && !hcar(w, h)->used) ||
		    (h < 0 && (w->ghost[slot] || w->ghost[-1 - j])) ||  // NFSUG-3DS (#96c): a ghost
		    (is_smoke(h) && !hsmoke(w, h)->used) || (is_wobj(h) && !hwobj(w, h)->used))
			continue;
		float mn[2], mx[2];
		body_box(w, h, mn, mx);
		if (!boxes_overlap(k->bbMin, k->bbMax, mn, mx))
			continue;
		if (witness_exists(w, self, h) || !body_enabled(w, h))
			continue;
		int i = n++;
		while (i > 0 && body_list_before(w, h, cand[i - 1])) {
			cand[i] = cand[i - 1];
			i--;
		}
		cand[i] = h;
	}
	for (int i = 0; i < n; i++)
		witness_create(w, self, cand[i]);
	// PORT: a body that got no witness (the witness pool full) would never be freed: drop it.
	for (int i = 0; i < CW_MAX_BODIES; i++)
		if (w->body[i].used && w->body[i].witnesses == 0)
			w->body[i].used = false;
}

// ---- World::DoTimestepCollisions 0x8001f014 ----------------------------------------------------

#define MAX_CONTACT_RESOLUTIONS 20  // r13-0x7b44 (0x803c0b7c)
#define MAX_CONTACTS_PER_FRAME  2   // r13-0x7b40 (0x803c0b80)
#define COLLISION_LIFETIME      0.3f  // r13-0x7814; Collision::Update 0x8006d9b4

// The active cars (dynamic, in physics mode) in the body list's order.
static int car_order(CollWorld* w, int out[CW_MAX_CARS]) {
	int n = 0;
	for (int s = 0; s < CW_MAX_CARS; s++) {
		if (!w->car[s].active || !w->car[s].physics)
			continue;
		int i = n++;
		while (i > 0 && body_list_before(w, CW_CAR_HANDLE(s), CW_CAR_HANDLE(out[i - 1]))) {
			out[i] = out[i - 1];
			i--;
		}
		out[i] = s;
	}
	return n;
}

// The stats of a resolved contact.
static void resolve_stats(CollWorld* w, const CwContact* ct) {
	const bool twoCars = ct->a < 0 && ct->b < 0;
	const int rec = is_track(ct->b) ? tbody(w, ct->b)->poly.rec : is_track(ct->a) ? tbody(w, ct->a)->poly.rec : -1;
	w->stats.lastT = ct->t;
	w->stats.lastRec = rec;
	w->stats.carHits += twoCars;
	const int hs[2] = {ct->a, ct->b};
	for (int k = 0; k < 2; k++) {
		if (hs[k] >= 0)
			continue;
		CwStats* s = &hcar(w, hs[k])->stats;
		const int other = hs[1 - k];
		s->resolutions++;
		s->carHits += twoCars;
		s->lastT = ct->t;
		s->lastRec = rec;
		s->lastOther = other < 0 ? -1 - other : -1;
	}
}

static void do_timestep_collisions(CollWorld* w) {
	for (int k = 0; k < w->nOrder;) {
		const int i = w->order[k];
		if (witness_expired(w, &w->witness[i]))
			witness_destroy(w, i);
		else
			k++;
	}
	int cars[CW_MAX_CARS];
	const int nc = car_order(w, cars);
	for (int i = 0; i < nc; i++)  // every dynamic body in physics mode, in the list's order
		maybe_create_witnesses(w, cars[i]);
	w->nContacts = 0;
	for (int k = 0; k < w->nOrder; k++) {
		const int i = w->order[k];
		w->witness[i].resolved = 0;
		witness_test(w, i);
	}
	int res = 0;
	while (w->nContacts > 0 && res < MAX_CONTACT_RESOLUTIONS) {
		CwContact ct = w->contact[0];
		contact_resolve(w, &ct);
		w->witness[ct.witness].resolved++;
		resolve_stats(w, &ct);
		if (body_dynamic(ct.a))
			contact_remove(w, ct.a);
		if (body_dynamic(ct.b))
			contact_remove(w, ct.b);
		// Smokeable::Break 0x801aab8c for a smokeable just resolved: left out -- it swaps in the
		// info's pieces (+0x8c), and no PC SmokeableInfo has any. The bodies to look at again:
		// each dynamic one in physics mode (a car always is).
		int moved[2], nm = 0;
		if (body_dynamic(ct.a))
			moved[nm++] = ct.a;
		if (body_dynamic(ct.b))
			moved[nm++] = ct.b;
		res++;
		for (int m = 0; m < nm; m++)
			if (moved[m] < 0)  // PORT: a smokeable or world object makes no witnesses of its own
				maybe_create_witnesses(w, -1 - moved[m]);
		// Every witness of either body with fewer than 2 resolutions this frame is tested again --
		// once per moved body it involves, so a car-vs-car witness twice (retail's nested loop; the
		// second test queues the same contact, which the next resolution's RemoveContacts drops).
		for (int k = 0; k < w->nOrder; k++) {
			const int i = w->order[k];
			for (int m = 0; m < nm; m++) {
				const CwWitness* x = &w->witness[i];
				if ((x->a == moved[m] || x->b == moved[m]) && x->resolved < MAX_CONTACTS_PER_FRAME)
					witness_test(w, i);
			}
		}
	}
	w->stats.resolutions = res;
	for (int k = 0; k < w->nOrder; k++) {  // Collision::Update / End
		CwWitness* x = &w->witness[w->order[k]];
		if (x->collision && !(w->clock - x->collLastImpulse < COLLISION_LIFETIME))
			witness_end_collision(w, x);
	}
	w->nContacts = 0;
}

// ---- the API -----------------------------------------------------------------------------------

// PORT: the CollWorld stands in for World and the cars' CollisionBody setup (collworld.h).
void coll_world_init(CollWorld* w, CollCarBody* body) {
	memset(w, 0, sizeof *w);
	w->enabled = true;
	for (int s = 0; s < CW_MAX_CARS; s++)
		topo_coord_init(&w->car[s].coord);
	if (body)
		coll_world_set_car(w, 0, body);
}

// PORT: every witness and Collision of car `slot` dropped (track bodies left with none go too).
void coll_world_reset_car(CollWorld* w, int slot) {
	if (slot < 0 || slot >= CW_MAX_CARS)
		return;
	const int h = CW_CAR_HANDLE(slot);
	for (int k = w->nOrder - 1; k >= 0; k--) {
		const int i = w->order[k];
		if (w->witness[i].a == h || w->witness[i].b == h)
			witness_destroy(w, i);
	}
	CwCar* k = &w->car[slot];
	k->witnesses = k->collisions = 0;
	memset(&k->total, 0, sizeof k->total);
	topo_coord_init(&k->coord);
}

bool coll_world_set_car(CollWorld* w, int slot, CollCarBody* body) {
	if (slot < 0 || slot >= CW_MAX_CARS)
		return false;
	coll_world_reset_car(w, slot);
	CwCar* k = &w->car[slot];
	memset(k, 0, sizeof *k);
	topo_coord_init(&k->coord);
	k->used = body != NULL;
	k->vol = body;
	k->lastPenetration = k->lastBlinkPass = -1.0f;
	return true;
}

void coll_world_wobj_moved(CollWorld* w, int i) {
	if (i < 0 || i >= CW_MAX_WOBJ)
		return;
	CwWobj* o = &w->wobj[i];
	const float r = o->vol.radiusXY;
	o->bbMin[0] = o->pos[0] - r;
	o->bbMin[1] = o->pos[1] - r;
	o->bbMax[0] = o->pos[0] + r;
	o->bbMax[1] = o->pos[1] + r;
}

void coll_world_wobj_free(CollWorld* w, int i) {
	if (i < 0 || i >= CW_MAX_WOBJ)
		return;
	const int h = CW_WOBJ_HANDLE(i);
	for (int k = w->nOrder - 1; k >= 0; k--) {
		const int x = w->order[k];
		if (w->witness[x].a == h || w->witness[x].b == h)
			witness_destroy(w, x);
	}
	contact_remove(w, h);
	memset(&w->wobj[i], 0, sizeof w->wobj[i]);
}

void coll_world_smoke_free(CollWorld* w, int i) {
	if (i < 0 || i >= CW_MAX_SMOKE)
		return;
	const int h = CW_SMOKE_HANDLE(i);
	for (int k = w->nOrder - 1; k >= 0; k--) {
		const int x = w->order[k];
		if (w->witness[x].a == h || w->witness[x].b == h)
			witness_destroy(w, x);
	}
	contact_remove(w, h);
	memset(&w->smoke[i], 0, sizeof w->smoke[i]);
}

// PORT: every witness, Collision and track body dropped.
void coll_world_reset(CollWorld* w) {
	while (w->nOrder > 0)
		witness_destroy(w, w->order[w->nOrder - 1]);
	for (int i = 0; i < CW_MAX_BODIES; i++)
		w->body[i].used = false;
	for (int s = 0; s < CW_MAX_CARS; s++) {
		CwCar* k = &w->car[s];
		k->witnesses = k->collisions = 0;
		memset(&k->total, 0, sizeof k->total);
		topo_coord_init(&k->coord);
	}
	w->nContacts = 0;
	memset(&w->total, 0, sizeof w->total);
}

// PORT: the test / debug counters.
static void add_stats(CwStats* t, const CwStats* s) {
	t->tests += s->tests;
	t->contacts += s->contacts;
	t->resolutions += s->resolutions;
	t->carHits += s->carHits;
	t->crowbarFails += s->crowbarFails;
	if (s->bodies > t->bodies)
		t->bodies = s->bodies;
	if (s->witnesses > t->witnesses)
		t->witnesses = s->witnesses;
	if (s->resolutions) {
		t->lastT = s->lastT;
		t->lastRec = s->lastRec;
		t->lastOther = s->lastOther;
		memcpy(t->lastNormal, s->lastNormal, sizeof t->lastNormal);
		memcpy(t->lastJ, s->lastJ, sizeof t->lastJ);
	}
	if (s->maxJ > t->maxJ)
		t->maxJ = s->maxJ;
}

static bool hull_ok(const CwCar* k) {
	const CollPolytope* hull = k->vol ? k->vol->prim : NULL;
	return hull && (hull->type == COLL_PRIM_POLYTOPE || hull->type == COLL_PRIM_BOX);
}

int coll_world_substeps(const CwCarStep step[CW_MAX_CARS], float dt) {
	if (!(dt > 0.0f))
		return 1;
	if (dt > 0.1f)
		dt = 0.1f;  // as coll_world_multi_step
	float top = 0.0f;
	for (int s = 0; s < CW_MAX_CARS; s++) {
		const CarSim* c = step[s].sim;
		if (!c)
			continue;
		// The CG's speed and the hull's ends' swing (a spun car, its 2.5 m from the CG).
		const float sp = sqrtf(dot3(c->v, c->v)) + sqrtf(dot3(c->w, c->w)) * 2.5f;
		if (sp > top)  // NaN never passes
			top = sp;
	}
	const int n = (int)ceilf(top * dt / CW_STEP_REACH);
	return n < 1 ? 1 : n > CW_MAX_SUBSTEPS ? CW_MAX_SUBSTEPS : n;
}

// PORT: World::DoTimestep's order for every car in `step` (collworld.h).
void coll_world_multi_step(CollWorld* w, const CwCarStep step[CW_MAX_CARS], float dt) {
	if (!(dt > 0.0f))
		return;
	if (dt > 0.1f)
		dt = 0.1f;  // PORT: as carsim_update
	memset(&w->stats, 0, sizeof w->stats);
	w->stats.lastRec = w->stats.lastOther = -1;
	bool any = false;
	for (int s = 0; s < CW_MAX_CARS; s++) {
		CwCar* k = &w->car[s];
		memset(&k->stats, 0, sizeof k->stats);
		k->stats.lastRec = k->stats.lastOther = -1;
		k->active = k->used && step[s].sim && hull_ok(k);
		k->physics = step[s].move == NULL;  // a car on a kinematic mover is not in physics mode
		k->toPhysics = step[s].toPhysics;
		k->ctx = step[s].ctx;
		if (step[s].sim)
			k->sim = step[s].sim;
		any = any || k->active;
	}
	if (any)
		w->clock += dt;  // PORT: the world ticker, seconds
	// Car::BeginMovement 0x80024d68: the interest box, |velocity| x 0.05 + 3 (0x8026a0b4 /
	// 0x8026a0b8; 0 x 0.05 + 3 at rest, 5e-11 at 0x8026a0a8), along the velocity.
	if (topo_ready())
		for (int s = 0; s < CW_MAX_CARS; s++) {
			if (!w->car[s].active)
				continue;
			const CarSim* c = w->car[s].sim;
			const float vv = dot3(c->vel, c->vel);
			const float sp = 5e-11f < vv ? sqrtf(vv) : 0.0f;
			const float p2[2] = {c->pos[0], c->pos[1]}, d2[2] = {c->vel[0], c->vel[1]};
			topo_set_interest(&w->car[s].coord, sp * 0.05f + 3.0f, p2, d2);
		}
	// World::DoTimestepMove 0x8001ef68 -> CarCollisionBody::Move 0x8007247c for each dynamic body
	// (each car's own; the order does not matter). A slot with no collision body just moves.
	for (int s = 0; s < CW_MAX_CARS; s++) {
		if (!step[s].sim)
			continue;
		CwCar* k = &w->car[s];
		if (k->active)
			car_begin_move(k, dt);
		carsim_reset_dampen_mode(step[s].sim, k->active ? k->collisions : 0);  // Car::Move's first call
		if (step[s].move)  // Car::Move's mover: a traffic car's TrafficMover
			step[s].move(step[s].ctx, dt);
		else
			carsim_drive_and_move(step[s].sim, step[s].in, step[s].probe, step[s].user, dt);
		if (k->active)
			car_update_position(k);
	}
	if (any)
		do_timestep_collisions(w);
	for (int s = 0; s < CW_MAX_CARS; s++)  // Car::FinishMovement 0x80024f3c
		if (step[s].sim)
			carsim_finish_movement(step[s].sim, dt);
	if (!any)
		return;
	int nb = 0;
	for (int i = 0; i < CW_MAX_BODIES; i++)
		nb += w->body[i].used;
	w->stats.bodies = nb;
	w->stats.witnesses = w->nOrder;
	add_stats(&w->total, &w->stats);
	for (int s = 0; s < CW_MAX_CARS; s++) {
		CwCar* k = &w->car[s];
		if (!k->active)
			continue;
		k->stats.witnesses = k->witnesses;
		add_stats(&k->total, &k->stats);
	}
}

// NFSUG-3DS: CollisionBody +0x1a and the largest Collision +0x48 among the car's (collworld.h).
void coll_world_car_collisions(const CollWorld* w, int slot, int* count, float* maxImpulseSum) {
	*count = 0;
	*maxImpulseSum = 0.0f;
	if (slot < 0 || slot >= CW_MAX_CARS || !w->car[slot].used)
		return;
	const int h = CW_CAR_HANDLE(slot);
	*count = w->car[slot].collisions;
	for (int k = 0; k < w->nOrder; k++) {
		const CwWitness* x = &w->witness[w->order[k]];
		if (x->collision && (x->a == h || x->b == h) && x->collImpulseSum > *maxImpulseSum)
			*maxImpulseSum = x->collImpulseSum;
	}
}

int coll_world_car_hits(const CollWorld* w, int slot, int other[], float impulseSum[], int max) {
	if (slot < 0 || slot >= CW_MAX_CARS || !w->car[slot].used)
		return 0;
	const int h = CW_CAR_HANDLE(slot);
	int n = 0;
	for (int k = 0; k < w->nOrder && n < max; k++) {
		const CwWitness* x = &w->witness[w->order[k]];
		if (!x->collision || (x->a != h && x->b != h))
			continue;
		const int o = x->a == h ? x->b : x->a;
		if (o >= 0)  // a track body
			continue;
		other[n] = -1 - o;
		impulseSum[n] = x->collImpulseSum;
		n++;
	}
	return n;
}

// AICarController::ShortTermCanUseNitrousRightNow 0x8004d91c's walk of the car's Collisions
// (GetCollision, CollisionBody +0x1a) for Collision::IsWallInvolved 0x8006dd0c: either body a
// track polygon (+0x14 == 3) that IsWallish.
bool coll_world_witness_info(const CollWorld* w, int k, CwWitnessInfo* out) {
	if (k < 0 || k >= CW_MAX_WITNESSES || !w->witness[k].used)
		return false;
	CollWorld* cw = (CollWorld*)w;  // the body reads only
	const CwWitness* x = &w->witness[k];
	if (witness_expired(cw, x))
		return false;
	out->a = x->a < 0 ? -1 - x->a : -1;
	out->b = x->b < 0 ? -1 - x->b : -1;
	out->smoke = is_smoke(x->a) ? x->a - CW_SMOKE_BASE : is_smoke(x->b) ? x->b - CW_SMOKE_BASE : -1;
	out->wall = (body_type(x->a) == 3 && body_wallish(cw, x->a)) || (body_type(x->b) == 3 && body_wallish(cw, x->b));
	out->near = gjk_is_colliding(&x->gjk, NULL) != 0;
	out->collision = x->collision;
	out->dist = x->gjk.dist;
	out->impulseSum = x->collImpulseSum;
	out->start = x->collStart;
	return true;
}

int coll_world_witness_count(const CollWorld* w) {
	return w->nOrder;
}

int coll_world_witness_at(const CollWorld* w, int i) {
	return i >= 0 && i < w->nOrder ? w->order[i] : -1;
}

bool coll_world_car_velocity(const CollWorld* w, int slot, float v[3]) {
	if (slot < 0 || slot >= CW_MAX_CARS || !w->car[slot].used || !w->car[slot].sim)
		return false;
	memcpy(v, w->car[slot].sim->v, 3 * sizeof(float));
	return true;
}

bool coll_world_car_touches_wall(const CollWorld* w, int slot) {
	if (slot < 0 || slot >= CW_MAX_CARS || !w->car[slot].used)
		return false;
	CollWorld* cw = (CollWorld*)w;  // body_wallish reads only
	const int h = CW_CAR_HANDLE(slot);
	for (int k = 0; k < w->nOrder; k++) {
		const CwWitness* x = &w->witness[w->order[k]];
		if (!x->collision || (x->a != h && x->b != h))
			continue;
		if ((body_type(x->a) == 3 && body_wallish(cw, x->a)) || (body_type(x->b) == 3 && body_wallish(cw, x->b)))
			return true;
	}
	return false;
}

bool coll_world_car_hit_wall(const CollWorld* w, int slot, float within, float minSum) {
	if (slot < 0 || slot >= CW_MAX_CARS || !w->car[slot].used)
		return false;
	CollWorld* cw = (CollWorld*)w;  // body_wallish reads only
	const int h = CW_CAR_HANDLE(slot);
	for (int k = 0; k < w->nOrder; k++) {
		const CwWitness* x = &w->witness[w->order[k]];
		if (!x->collision || (x->a != h && x->b != h))
			continue;
		if (!((body_type(x->a) == 3 && body_wallish(cw, x->a)) || (body_type(x->b) == 3 && body_wallish(cw, x->b))))
			continue;
		if (w->clock - x->collLastImpulse < within && minSum < x->collImpulseSum)
			return true;
	}
	return false;
}

int coll_world_car_collision_list(const CollWorld* w, int slot, CwCarColl out[], int max) {
	if (slot < 0 || slot >= CW_MAX_CARS || !w->car[slot].used)
		return 0;
	const int h = CW_CAR_HANDLE(slot);
	int n = 0;
	for (int k = 0; k < w->nOrder && n < max; k++) {
		const CwWitness* x = &w->witness[w->order[k]];
		if (!x->collision || (x->a != h && x->b != h))
			continue;
		out[n].age = w->clock - x->collStart;
		memcpy(out[n].point, x->collPoint, sizeof out[n].point);
		n++;
	}
	return n;
}

// PORT: World::DoTimestep's order for car slot 0 alone (collworld.h).
void coll_car_world_step(CollWorld* w, CarSim* c, const CarSimInput* in, CarSimProbe probe, void* user,
                         float dt) {
	CwCarStep st[CW_MAX_CARS];
	memset(st, 0, sizeof st);
	st[0].sim = c;
	st[0].in = in;
	st[0].probe = probe;
	st[0].user = user;
	coll_world_multi_step(w, st, dt);
}
