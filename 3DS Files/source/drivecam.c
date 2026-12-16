// drivecam -- the in-race chase camera: retail's DriveCameraMover (Speed.elf, the GameCube debug
// build), for the player's car. New for NFSUG-3DS; see drivecam.h and docs/retail_chase_camera.md.
//
// Everything here is read off Speed.elf's disassembly (SpeedPS.elf's decompile only as a guide:
// its paired-singles maths is one lane). The bWare helpers Update calls are ported beside it, as
// static functions, with their own addresses. Float compares keep the Gekko's NaN behaviour where
// it decides a branch (bge / ble are taken for NaN, blt / bgt / beq are not).
#include "drivecam.h"

#include <math.h>
#include <string.h>

typedef float M4[4][4];

// ---------------------------------------------------------------- the bWare maths Update uses

// The inline square root (frsqrte and two Newton steps, times x) every caller here writes, with
// its 5e-11 floor. NFSUG-3DS: sqrtf, not the two-step estimate (the last bits differ).
static float bw_sqrt(float x) {
	return x > 5e-11f ? sqrtf(x) : 0.0f;
}

// fsel: a >= 0 ? b : c (NaN takes c).
static float fsel(float a, float b, float c) {
	return a >= 0.0f ? b : c;
}

// psq_st through GQR3 (0x00050005, InitPlatform 0x800119e8): a float stored as a u16,
// truncated and held to [0, 65535].
static uint16_t gqr3_u16(float f) {
	if (!(f > 0.0f))
		return 0;
	if (f >= 65535.0f)
		return 0xffff;
	return (uint16_t)f;
}

// eSin__Ff 0x8000ddb0: a radian sine, the angle brought into [0, 2pi), then a quadrant and an
// odd polynomial to x^9.
static float e_sin(float x) {
	while (x > 6.28318548f)
		x = x - 6.28318548f;
	while (x < 0.0f)
		x = x + 6.28318548f;
	float s = 1.0f;
	if (3.14159274f <= x) {
		x = x - 3.14159274f;
		s = -1.0f;
	}
	if (1.57079637f <= x)
		x = 3.14159274f - x;
	const float x2 = x * x, x3 = x * x2, x5 = x3 * x2, x7 = x5 * x2, x9 = x7 * x2;
	return (x9 * 2.60188716e-06f + (x7 * -0.000198074203f + (x5 * 0.00833302829f + (x3 * -0.166666567f + x)))) * s;
}

// bSin__FUs 0x80167a28: the u16 sine (its own polynomial); bCos__FUs 0x80167b20 = bSin(a + 0x4000).
static float b_sin(uint16_t a) {
	float x = (float)a * 9.58738e-05f;
	float c = 6.28318548f, s = 1.0f;
	if (x < 4.71238899f) {
		if (x < 1.57079637f)
			goto poly;
		c = 3.14159274f;
		s = -1.0f;
	}
	x = x - c;
poly:;
	const float x2 = x * x, x5 = x * x2 * x2, x7 = x5 * x2;
	return (x7 * x2 * 2.75573188e-06f + ((x5 * 0.00833333377f + (x - x * x2 * 0.166666672f)) - x7 * 0.000198412701f)) * s;
}

static float b_cos(uint16_t a) {
	return b_sin((uint16_t)(a + 0x4000));
}

// bASin__Ff 0x80167c88: a u16 arcsine from bASinTable (0x802c2f38): sixteen steps over [0, 0.5),
// then sixteen over each half of what is left, eleven times; the entry's base plus its slope
// times the distance in. 0x4000 / 0xc000 from |f| >= 1.
// The table is retail's, 209 entries of (u16 base, pad, f32 slope); the last is never reached
// (the eleventh halving leaves j up to 31, so indices run to 207).
// NFSUG-3DS: retail reads outside its table for NaN; this returns 0.
static const uint16_t k_asinBase[209] = {
	0, 326, 652, 979, 1307, 1636, 1967, 2300, 2635, 2973, 3315, 3660,
	4009, 4363, 4723, 5088, 5461, 5650, 5841, 6035, 6231, 6429, 6630, 6834,
	7041, 7252, 7466, 7684, 7906, 8133, 8365, 8602, 8845, 8969, 9095, 9223,
	9352, 9484, 9617, 9753, 9892, 10033, 10177, 10324, 10474, 10628, 10785, 10946,
	11112, 11197, 11283, 11371, 11460, 11550, 11642, 11736, 11831, 11928, 12028, 12129,
	12233, 12340, 12449, 12561, 12676, 12735, 12795, 12856, 12918, 12981, 13045, 13111,
	13177, 13245, 13315, 13386, 13459, 13533, 13610, 13688, 13769, 13810, 13853, 13895,
	13939, 13983, 14028, 14074, 14121, 14169, 14218, 14267, 14319, 14371, 14425, 14480,
	14537, 14566, 14596, 14626, 14657, 14688, 14720, 14752, 14785, 14819, 14853, 14889,
	14925, 14962, 15000, 15039, 15079, 15099, 15120, 15142, 15163, 15185, 15208, 15231,
	15254, 15278, 15302, 15327, 15352, 15378, 15405, 15433, 15461, 15476, 15491, 15506,
	15521, 15536, 15552, 15568, 15585, 15602, 15619, 15636, 15655, 15673, 15692, 15711,
	15731, 15742, 15752, 15763, 15774, 15785, 15796, 15807, 15819, 15831, 15843, 15855,
	15868, 15881, 15895, 15908, 15923, 15930, 15937, 15945, 15952, 15960, 15968, 15976,
	15984, 15993, 16001, 16010, 16019, 16028, 16038, 16048, 16058, 16063, 16068, 16073,
	16079, 16084, 16090, 16095, 16101, 16107, 16113, 16119, 16126, 16132, 16139, 16146,
	16153, 16160, 16168, 16176, 16184, 16192, 16201, 16211, 16221, 16231, 16242, 16255,
	16268, 16284, 16302, 16326, 16383,
};
static const float k_asinSlope[209] = {
	0.159199998f, 0.159299999f, 0.159600005f, 0.160099998f, 0.160799995f, 0.161599994f,
	0.162499994f, 0.163699999f, 0.165099993f, 0.166700006f, 0.168500006f, 0.170499995f,
	0.172900006f, 0.175600007f, 0.178499997f, 0.181899995f, 0.184799999f, 0.186800003f,
	0.188999996f, 0.191300005f, 0.193800002f, 0.196400002f, 0.199200004f, 0.202299997f,
	0.205599993f, 0.209099993f, 0.212899998f, 0.216999993f, 0.221499994f, 0.226300001f,
	0.231600001f, 0.237499997f, 0.242200002f, 0.245700002f, 0.249200001f, 0.252999991f,
	0.256999999f, 0.261200011f, 0.265700012f, 0.270500004f, 0.275599986f, 0.281100005f,
	0.286900014f, 0.293199986f, 0.300000012f, 0.307399988f, 0.315400004f, 0.324099988f,
	0.331200004f, 0.336199999f, 0.341500014f, 0.34709999f, 0.352999985f, 0.359200001f,
	0.365799993f, 0.372799993f, 0.380299985f, 0.388200015f, 0.396800011f, 0.405900002f,
	0.415800005f, 0.426400006f, 0.437999994f, 0.450700015f, 0.460900009f, 0.468100011f,
	0.475800008f, 0.483799994f, 0.492300004f, 0.50120002f, 0.510699987f, 0.520799994f,
	0.531400025f, 0.542900026f, 0.555100024f, 0.568199992f, 0.582300007f, 0.597500026f,
	0.614000022f, 0.632099986f, 0.646700025f, 0.657000005f, 0.667900026f, 0.67930001f,
	0.691399992f, 0.704200029f, 0.717700005f, 0.731999993f, 0.747200012f, 0.763499975f,
	0.780799985f, 0.799499989f, 0.819500029f, 0.841199994f, 0.864700019f, 0.890299976f,
	0.911000013f, 0.925700009f, 0.941100001f, 0.957400024f, 0.9745f, 0.992600024f,
	1.01170003f, 1.03209996f, 1.05369997f, 1.07669997f, 1.1013f, 1.12769997f,
	1.15620005f, 1.18690002f, 1.22019994f, 1.25650001f, 1.28579998f, 1.30659997f,
	1.32850003f, 1.35150003f, 1.37580001f, 1.40149999f, 1.42859995f, 1.45739996f,
	1.48800004f, 1.52059996f, 1.55550003f, 1.59290004f, 1.63310003f, 1.67659998f,
	1.72370005f, 1.77509999f, 1.81669998f, 1.84609997f, 1.87709999f, 1.90970004f,
	1.94410002f, 1.98039997f, 2.01880002f, 2.05949998f, 2.10279989f, 2.14899993f,
	2.19829988f, 2.2513001f, 2.30819988f, 2.36969995f, 2.43639994f, 2.50909996f,
	2.56789994f, 2.60960007f, 2.65350008f, 2.69959998f, 2.74819994f, 2.79949999f,
	2.85389996f, 2.91149998f, 2.97280002f, 3.0381f, 3.1078999f, 3.18280005f,
	3.26329994f, 3.35039997f, 3.4447f, 3.54760003f, 3.63070011f, 3.68969989f,
	3.75169992f, 3.81699991f, 3.88569999f, 3.95830011f, 4.03520012f, 4.11670017f,
	4.20340014f, 4.29580021f, 4.39449978f, 4.50040007f, 4.61439991f, 4.73740005f,
	4.87090015f, 5.01639986f, 5.13399982f, 5.21750021f, 5.3052001f, 5.3973999f,
	5.49469995f, 5.59740019f, 5.70609999f, 5.82140017f, 5.94390011f, 6.07460022f,
	6.21430016f, 6.36409998f, 6.52519989f, 6.69929981f, 6.88810015f, 7.09380007f,
	7.31920004f, 7.56739998f, 7.8428998f, 8.15069962f, 8.49800014f, 8.89389992f,
	9.35079956f, 9.88640022f, 10.5261002f, 11.3088999f, 12.2976999f, 13.6025f,
	15.4394999f, 18.3139992f, 23.8672009f, 57.6203003f, -0.000300000014f,
};

static uint16_t b_asin(float f) {
	bool neg = false;
	if (!(f >= 0.0f)) {
		f = -f;
		neg = true;
	}
	if (f >= 1.0f)
		return neg ? 0xc000 : 0x4000;
	if (f != f)
		return 0;
	const int i = (int)(f * 65536.0f);
	int step = 0x8000, upper = 0x8000, lev = 0;
	if (i >= step)
		for (int n = 0; n < 11; n++) {
			step >>= 1;
			lev++;
			upper += step;
			if (i < upper)
				break;
		}
	const int lower = upper - step;
	const int j = (i - lower) >> (11 - lev);
	const int k = lev * 16 + j;
	const float node = (float)(lower + j * (step >> 4)) * 1.52587891e-05f;
	const float d = (f - node) * k_asinSlope[k] * 65536.0f;
	const uint16_t r = (uint16_t)(k_asinBase[k] + (int)d);
	return neg ? (uint16_t)-r : r;
}

// bATan__Fff 0x80167ddc: the u16 angle of (x, y), from bASin of the smaller side over the length.
// NaN counts as >= 0 and as the steep side; bATan(NaN, NaN) = 0x4000.
static uint16_t b_atan(float x, float y) {
	int q = 0;
	if (x < 0.0f)
		q = 1;
	if (y < 0.0f)
		q ^= 3;
	uint16_t a;
	const float r2 = y * y + x * x;
	if (!(fabsf(x) > fabsf(y))) {
		float s = 0.0f;
		if (r2 > 0.0001f && x != 0.0f)
			s = fabsf(x) / bw_sqrt(r2);
		a = (uint16_t)(0x4000 - b_asin(s));
	} else {
		float s = 0.0f;
		if (r2 > 0.0001f && y != 0.0f)
			s = fabsf(y) / bw_sqrt(r2);
		a = b_asin(s);
	}
	if (q == 3)
		a = (uint16_t)-a;
	else if (q == 1)
		a = (uint16_t)(-0x8000 - a);
	else if (q == 2)
		a = (uint16_t)(a - 0x8000);
	return a;
}

// bNormalize__FP8bVector2PC8bVector2f 0x8016b978: v at length len; (1, 0) when |v| / len is 0.
// (0, 0) at length 0 is 0 / 0: NaN, as retail.
static void b_normalize2(float out[2], const float v[2], float len) {
	const float f = bw_sqrt(v[0] * v[0] + v[1] * v[1]) / len;
	if (f == 0.0f) {
		out[0] = 1.0f;
		out[1] = 0.0f;
		return;
	}
	out[1] = v[1] / f;
	out[0] = v[0] / f;
}

// bNormalize__FP8bVector3PC8bVector3f 0x8016bae8: v at length len; (len, 0, 0) when |v| / len is 0.
static void b_normalize3f(float out[3], const float v[3], float len) {
	const float f = bw_sqrt(v[2] * v[2] + v[0] * v[0] + v[1] * v[1]) / len;
	if (f == 0.0f) {
		out[0] = len;
		out[1] = out[2] = 0.0f;
		return;
	}
	const float k = 1.0f / f;
	out[2] = v[2] * k;
	out[0] = v[0] * k;
	out[1] = v[1] * k;
}

// bNormalize__FP8bVector3PC8bVector3 0x8016ba20: unit v; (1, 0, 0) for a zero vector.
static void b_normalize3(float out[3], const float v[3]) {
	const float l = bw_sqrt(v[2] * v[2] + (v[0] * v[0] + v[1] * v[1]));
	if (l == 0.0f) {
		out[0] = 1.0f;
		out[1] = out[2] = 0.0f;
		return;
	}
	const float k = 1.0f / l;
	out[0] = v[0] * k;
	out[1] = v[1] * k;
	out[2] = v[2] * k;
}

// bCross 0x8016bdd0: a x b.
static void b_cross(float out[3], const float a[3], const float b[3]) {
	const float x = a[1] * b[2] - a[2] * b[1];
	const float y = a[2] * b[0] - a[0] * b[2];
	const float z = a[0] * b[1] - a[1] * b[0];
	out[0] = x;
	out[1] = y;
	out[2] = z;
}

// bDistBetween 0x8016b84c.
static float b_dist(const float a[3], const float b[3]) {
	const float dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
	return bw_sqrt(dz * dz + (dx * dx + dy * dy));
}

// eIdentity 0x8000d7a8.
static void m_identity(M4 m) {
	memset(m, 0, sizeof(M4));
	m[0][0] = m[1][1] = m[2][2] = m[3][3] = 1.0f;
}

// eMulMatrix 0x8000d7f4 = PSMTX44Concat(a, b): a x b, full 4x4 (dst may be a or b).
static void m_mul(M4 dst, const M4 a, const M4 b) {
	M4 t;
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
			t[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + a[i][3] * b[3][j];
	memcpy(dst, t, sizeof(M4));
}

// eTransposeMatrix 0x8000e230 (PSMTX44Transpose): all sixteen.
static void m_transpose(M4 dst, const M4 src) {
	M4 t;
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
			t[i][j] = src[j][i];
	memcpy(dst, t, sizeof(M4));
}

// eTranslate 0x8000e14c: src x Tr(v) (Tr: identity, row 3 = v).
static void m_translate(M4 dst, const M4 src, const float v[3]) {
	M4 t;
	m_identity(t);
	t[3][0] = v[0];
	t[3][1] = v[1];
	t[3][2] = v[2];
	m_mul(dst, src, t);
}

// The rotations' sine and cosine: a x 2pi / 0x10000, cos = eSin(90 x 0.0174533 + a).
static void rot_sc(uint16_t a, float* s, float* c) {
	const float r = (float)a * 9.58738e-05f;
	*c = e_sin((float)(90.0 * (double)0.0174533f + (double)r));
	*s = e_sin(r);
}

// eRotateX 0x8000df48: src x [[1,0,0],[0,c,s],[0,-s,c]].
static void m_rotx(M4 dst, const M4 src, uint16_t a) {
	float s, c;
	rot_sc(a, &s, &c);
	M4 r;
	m_identity(r);
	r[1][1] = c;
	r[1][2] = s;
	r[2][1] = -s;
	r[2][2] = c;
	m_mul(dst, src, r);
}

// eRotateY 0x8000e024: src x [[c,0,-s],[0,1,0],[s,0,c]].
static void m_roty(M4 dst, const M4 src, uint16_t a) {
	float s, c;
	rot_sc(a, &s, &c);
	M4 r;
	m_identity(r);
	r[0][0] = c;
	r[0][2] = -s;
	r[2][0] = s;
	r[2][2] = c;
	m_mul(dst, src, r);
}

// eRotateZ 0x8000e100 (eCreateRotationZ 0x8000de84): src x [[c,s,0],[-s,c,0],[0,0,1]].
static void m_rotz(M4 dst, const M4 src, uint16_t a) {
	float s, c;
	rot_sc(a, &s, &c);
	M4 r;
	m_identity(r);
	r[0][0] = c;
	r[0][1] = s;
	r[1][0] = -s;
	r[1][1] = c;
	m_mul(dst, src, r);
}

// eInvertTransformationMatrix 0x8000e2a0: Tr(-row 3) x (the 3x3 transposed); column 3 and the
// rest of row 3 are read as 0, 0, 0, 1.
static void m_invert(M4 dst, const M4 src) {
	M4 a, b;
	m_identity(a);
	a[3][0] = -src[3][0];
	a[3][1] = -src[3][1];
	a[3][2] = -src[3][2];
	m_identity(b);
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 3; j++)
			b[i][j] = src[j][i];
	m_mul(dst, a, b);
}

// eMulVector(bVector3) 0x8000d898: v.x R0 + v.y R1 + v.z R2 + R3.
static void m_mulv3(float out[3], const M4 m, const float v[3]) {
	float r[3];
	for (int k = 0; k < 3; k++)
		r[k] = v[0] * m[0][k] + v[1] * m[1][k] + v[2] * m[2][k] + m[3][k];
	memcpy(out, r, sizeof(r));
}

// eMulVector(bVector4) 0x8000d824: v.x R0 + v.y R1 + v.z R2 + v.w R3.
static void m_mulv4(float out[4], const M4 m, const float v[4]) {
	float r[4];
	for (int k = 0; k < 4; k++)
		r[k] = v[0] * m[0][k] + v[1] * m[1][k] + v[2] * m[2][k] + v[3] * m[3][k];
	memcpy(out, r, sizeof(r));
}

// eCreateLookAtMatrix 0x8000dc04: f = unit(target - eye), r = cross(-up, f), u = cross(f, r), both
// then made unit; the columns of the 3x3 are r, u, f, and the matrix is Tr(-eye) x that (world to
// view, x right, y down, z ahead).
static void m_lookat(M4 m, const float eye[3], const float target[3], const float up[3]) {
	float f[3] = { target[0] - eye[0], target[1] - eye[1], target[2] - eye[2] };
	b_normalize3(f, f);
	const float nu[3] = { -up[0], -up[1], -up[2] };
	float r[3], u[3];
	b_cross(r, nu, f);
	b_cross(u, f, r);
	b_normalize3(r, r);
	b_normalize3(u, u);
	M4 rot, tr;
	m_identity(rot);
	for (int i = 0; i < 3; i++) {
		rot[i][0] = r[i];
		rot[i][1] = u[i];
		rot[i][2] = f[i];
	}
	m_identity(tr);
	tr[3][0] = -eye[0];
	tr[3][1] = -eye[1];
	tr[3][2] = -eye[2];
	m_mul(m, tr, rot);
}

// CameraMover::IsoProjectionMatrix 0x80091020: a look-at from eye to target (up (0, 0, 1),
// 0x80271520 / 0x80271524) whose target is moved in view space by off times its depth, then the
// look-at again at the moved target.
static void iso_projection(M4 out, const float eye[3], const float target[3], const float off[2]) {
	static const float up[3] = { 0.0f, 0.0f, 1.0f };
	M4 m, inv;
	m_lookat(m, eye, target, up);
	m_invert(inv, m);
	float p[3];
	m_mulv3(p, m, target);
	p[0] = p[0] - p[2] * off[0];
	p[1] = p[1] - p[2] * off[1];
	float t[3];
	m_mulv3(t, inv, p);
	m_lookat(out, eye, t, up);
}

// GetValue__5Graphf 0x8018fd78 over gDriftSpeed (r13 -0x580c, built in DriveCameraMover's static
// init near 0x800a5090): (8, 0) to (13, 1), level beyond.
static float drift_graph(float x) {
	if (x <= 8.0f)
		return 0.0f;
	if (13.0f <= x)
		return 1.0f;
	return ((x - 8.0f) / 5.0f) * (1.0f - 0.0f) + 0.0f;
}

// GetRoadNoise__FP8bVector211TerrainType 0x8003dc44 with terrain 8 (DIRT: TerrainTypeInfoTable
// +0x18 frequency 1, +0x1c amplitude 0.05): the bilinear blend of GetRoadNoiseGridValue 0x8003dc14
// (RoadNoiseTable[(i j 11 + (i + 1)(j + 1) 13) & 15]) around p.
static float road_noise_grid(int i, int j) {
	static const float k_roadNoise[16] = { -0.5f, -0.2f, 0.5f, 0.2f, -0.4f, -0.1f, 0.2f, 0.5f,
	                                       -0.2f, -0.5f, 0.4f, -0.3f, 0.3f, 0.0f, -0.2f, 0.1f };
	const uint32_t h = (uint32_t)i * (uint32_t)j * 11u + (uint32_t)(i + 1) * (uint32_t)(j + 1) * 13u;
	return k_roadNoise[h & 15];
}

static float road_noise_dirt(const float p[2]) {
	const float freq = 1.0f, amp = 0.05f;
	float x = p[0] * freq, y = p[1] * freq;
	float fx = (float)(int)x;
	if (x < fx)
		fx = fx - 1.0f;
	float fy = (float)(int)y;
	if (y < fy)
		fy = fy - 1.0f;
	const int i = (int)fx, j = (int)fy;
	x = x - fx;
	y = y - fy;
	const float g00 = road_noise_grid(i, j), g10 = road_noise_grid(i + 1, j);
	const float g01 = road_noise_grid(i, j + 1), g11 = road_noise_grid(i + 1, j + 1);
	const float ox = 1.0f - x, oy = 1.0f - y;
	return (x * y * g11 + (ox * y * g01 + (x * oy * g10 + ox * oy * g00))) * amp;
}

// TerrainTypeInfoTable (0x802c5964, 0x94 each) +0xd: the terrains EnforceMinGapToWalls passes
// through (19 GLASS, 21 SEE_THROUGH_WALL, 22 PLANT, 23 POST, 24 PILLAR, 25 METAL_GRATE, 26 METAL,
// 27 CHAINLINK, 28 CAR). NFSUG-3DS: a terrain past the table's 29 counts as solid (retail reads on).
static bool terrain_see_through(int t) {
	return t == 19 || (t >= 21 && t <= 28);
}

// ---------------------------------------------------------------- the topology checks

// TrackPolygon::PointInShaft 0x8003bc8c: p is over (or under) the polygon when every edge's
// (v_k - p) x (v_k+1 - p) is not against the normal; *dist the height along the normal.
static bool point_in_shaft(const TrackPolygon* t, const float p[3], float* dist) {
	float a[4][3];
	for (int k = 0; k < t->nverts; k++)
		for (int e = 0; e < 3; e++)
			a[k][e] = t->v[k][e] - p[e];
	float c[4][3];
	b_cross(c[0], a[0], a[1]);
	b_cross(c[1], a[1], a[2]);
	if (t->nverts == 4) {
		b_cross(c[2], a[2], a[3]);
		b_cross(c[3], a[3], a[0]);
	} else {
		b_cross(c[2], a[2], a[0]);
	}
	for (int k = 0; k < t->nverts; k++)
		if (c[k][2] * t->n[2] + (c[k][0] * t->n[0] + c[k][1] * t->n[1]) < 0.0f)
			return false;
	if (dist)
		*dist = -(a[0][2] * t->n[2] + (a[0][0] * t->n[0] + a[0][1] * t->n[1]));
	return true;
}

// TrackPolygon::SegmentIntersects 0x8003be54: where from-to crosses the polygon's plane, if that
// point is in its shaft.
static bool segment_intersects(const TrackPolygon* t, const float from[3], const float to[3], float hit[3]) {
	const float* v0 = t->v[0];
	const float da = (to[2] - v0[2]) * t->n[2] + ((to[0] - v0[0]) * t->n[0] + (to[1] - v0[1]) * t->n[1]);
	const float db = (from[2] - v0[2]) * t->n[2] + ((from[0] - v0[0]) * t->n[0] + (from[1] - v0[1]) * t->n[1]);
	if (!(db * da < 0.0f))
		return false;
	const float adb = fabsf(db);
	const float s = adb / (adb + fabsf(da));
	float h[3];
	for (int e = 0; e < 3; e++)
		h[e] = (to[e] - from[e]) * s + from[e];  // bScaleAdd 0x8016bca8
	if (!point_in_shaft(t, h, NULL))
		return false;
	memcpy(hit, h, sizeof(h));
	return true;
}

// TrackPolygon::TestSegmentToPoly 0x8003bfb4: the polygon's box (its vertices) against the
// segment's (strict, bBoundingBoxOverlapping 0x8016c298), then the crossing; a nearer crossing
// (any facing with `both`, else only one the segment meets from in front) lowers *best.
static bool test_segment_to_poly(const TrackPolygon* t, float* best, const float from[3], const float to[3],
                                 const float lo[3], const float hi[3], bool both) {
	float plo[3], phi[3];
	memcpy(plo, t->v[0], sizeof(plo));
	memcpy(phi, t->v[0], sizeof(phi));
	for (int k = 1; k < t->nverts; k++)
		for (int e = 0; e < 3; e++) {  // bExpandBoundingBox 0x8016c0a8
			if (t->v[k][e] < plo[e])
				plo[e] = t->v[k][e];
			if (t->v[k][e] > phi[e])
				phi[e] = t->v[k][e];
		}
	for (int e = 0; e < 3; e++)
		if (!(lo[e] < phi[e] && plo[e] < hi[e]))
			return false;
	float hit[3];
	if (!segment_intersects(t, from, to, hit))
		return false;
	const float d[3] = { hit[0] - from[0], hit[1] - from[1], hit[2] - from[2] };
	if (!both && !(d[2] * t->n[2] + (d[0] * t->n[0] + d[1] * t->n[1]) < 0.0f))
		return false;
	const float dist = bw_sqrt(d[2] * d[2] + d[0] * d[0] + d[1] * d[1]);
	if (dist < *best) {
		*best = dist;
		return true;
	}
	return false;
}

// TopologyCoordinate::ConstrainToTopology 0x8003cccc, constraint type 1 (the only one Update's
// path asks for): `to` pulled back along from-to to `gap` short of the nearest polygon it crosses.
// The box is from, then to +- gap (bInitializeBoundingBox 0x8016c080, bExpandBoundingBox 0x8016c118).
// Left out: type 0 (the plane / vertical handling), which no camera code uses.
static bool constrain_to_topology(const TopoCoord* coord, const float from[3], float to[3], float gap) {
	float lo[3], hi[3];
	for (int e = 0; e < 3; e++) {
		lo[e] = hi[e] = from[e];
		if (to[e] - gap < lo[e])
			lo[e] = to[e] - gap;
		if (to[e] + gap > hi[e])
			hi[e] = to[e] + gap;
	}
	float best = 999999.0f;  // 0x8026b6ac
	for (int i = 0; i < coord->n; i++)
		test_segment_to_poly(&coord->poly[coord->order[i]], &best, from, to, lo, hi, true);
	float d[3] = { to[0] - from[0], to[1] - from[1], to[2] - from[2] };
	const float len = bw_sqrt(d[2] * d[2] + d[0] * d[0] + d[1] * d[1]);
	if (len <= best)
		return false;
	b_normalize3f(d, d, best - gap);
	to[0] = from[0] + d[0];
	to[1] = from[1] + d[1];
	to[2] = from[2] + d[2];
	return true;
}

// ---------------------------------------------------------------- DriveCameraMover

// DriveCameraMover::OutsidePOV 0x800975a8 (vtable +0x54).
static bool outside_pov(const DriveCam* c) {
	return (unsigned)c->povType <= 1 || c->povType == 4 || (c->useBirdsEye && c->lookback > 0.0f);
}

// DriveCameraMover::MinDistToWall 0x80097624 (vtable +0x64): 0.7, opening to 3 with the
// birds-eye look back.
static float min_dist_to_wall(const DriveCam* c) {
	const float f = c->useBirdsEye ? c->lookback : 0.0f;
	return (1.0f - f) * 0.7f + f * 3.0f;
}

// CameraMover::EnforceMinGapToWalls 0x80090dbc: the eye first pulled in front of anything between
// the car and it (ConstrainToTopology(1, true, 0.01, 1)), then, up to three times, pushed out along
// the normal of every polygon whose shaft it is in and closer than the gap (MinDistToWall for a
// flag-2 wall, else 0.7), by the mean of the pushes. out = the total move, w 0.
static void enforce_min_gap(const DriveCam* c, const TopoCoord* coord, const float from[3], const float eye[3],
                            float out[4]) {
	float cp[3] = { eye[0], eye[1], eye[2] };
	constrain_to_topology(coord, from, cp, 0.01f);  // 0x80271508, 0x8027150c
	float delta[3] = { cp[0] - eye[0], cp[1] - eye[1], cp[2] - eye[2] };
	for (int it = 0; it < 3; it++) {
		const float p[3] = { eye[0] + delta[0], eye[1] + delta[1], eye[2] + delta[2] };
		float acc[3] = { 0.0f, 0.0f, 0.0f };
		int cnt = 0;
		for (int i = 0; i < coord->n; i++) {
			const TrackPolygon* t = &coord->poly[coord->order[i]];
			if (terrain_see_through(t->terrain))
				continue;
			float dd;
			if (!point_in_shaft(t, p, &dd))
				continue;
			const float gap = (t->flags & 2) ? min_dist_to_wall(c) : 0.7f;  // 0x80271514
			if (!(dd >= 0.0f) || dd >= gap)
				continue;
			for (int e = 0; e < 3; e++)
				acc[e] = t->n[e] * (gap - dd) + acc[e];
			cnt++;
		}
		if (!cnt)
			break;
		const float k = 1.0f / (float)cnt;
		for (int e = 0; e < 3; e++)
			delta[e] = acc[e] * k + delta[e];
	}
	out[0] = delta[0];
	out[1] = delta[1];
	out[2] = delta[2];
	out[3] = 0.0f;
}

// DriveCameraMover::GetCorrectionYaw 0x80097010: -1.9088 x bATan(1, |a| x 0.000261) (the u16
// read back as a float through GQR3), with a's sign.
static float correction_yaw(uint16_t a) {
	int s = a;
	if (a & 0x8000)
		s -= 0x10000;
	const int m = s < 0 ? -s : s;
	const float r = (float)b_atan(1.0f, (float)m * 0.000261f) * -1.9088f;
	return s < 0 ? -r : r;
}

// DriveCameraMover::GetCorrectionPitch 0x800970b0: back towards 0, all of it within 7, else an
// eighth (rounded towards 0).
static int correction_pitch(uint16_t a) {
	int s = a;
	if (a > 0x8000)
		s -= 0x10000;
	if ((unsigned)(s + 7) <= 14u)
		return -s;
	return -s / 8;
}

// CarState::GetYaw 0x8006be80 / GetYawAlways 0x8006bec0: the heading against the velocity's
// direction, in (-pi, pi]; 0 under 1 m/s.
static float car_yaw(const DriveCamCar* car) {
	if (car->speed < 1.0f)
		return 0.0f;
	float y = (float)(uint16_t)(car->heading - b_atan(car->vel[0], car->vel[1])) * 9.58738e-05f;
	if (y > 3.14159274f)
		y = y - 6.28318548f;
	return y;
}

bool drivecam_get_pov(const uint8_t* info, int type, DriveCamPov* out) {
	if (!info)
		return false;
	int32_t n;
	memcpy(&n, info, 4);  // view mode 3 (split screen): +4, the POVs at +0x60 (one view here)
	const uint8_t* p = info + 0x10;
	for (int i = 0; i < n; i++, p += 0x10) {
		int16_t t;
		memcpy(&t, p, 2);
		if (t == type) {
			memcpy(&out->type, p, 2);
			memcpy(&out->angle, p + 2, 2);
			memcpy(&out->fwd, p + 4, 4);
			memcpy(&out->height, p + 8, 4);
			memcpy(&out->lat, p + 0xc, 4);
			return true;
		}
	}
	return false;
}

void drivecam_reset(DriveCam* c, const DriveCamCar* car) {
	// DriveCameraMover::ResetState 0x80097300: the ctor's member values again, but +0x34 = 0.
	c->lookbackTarget = 0.0f;
	c->lookback = 0.0f;
	c->lookbackAngle = 0;
	c->prevYaw = car->heading;
	c->yawOffset = 0;
	c->carPitch = b_asin(car->mat[0][2]);
	c->camPitch = 0;
	memset(c->accelRing, 0, sizeof(c->accelRing));
	c->lag = c->lagTarget = c->holdTime = 0.0f;
	c->sampleFrac = 0.0f;
	c->adjustScale = 1.0f;
	c->speedAtReset = car->speed;
	c->correction = 1.0f;  // 0x802718dc
	// Camera::StopUpdating is 0: Camera +0x274 / +0x278 = 0.
	c->carNotToRender = false;
	c->renderDash = false;
}

void drivecam_init(DriveCam* c, const uint8_t* cameraInfo, int povType, const DriveCamCar* car) {
	// DriveCameraMover::__ct 0x800970ec(lookbackSpeed, viewId, car, povType, disableLag, lookingBack,
	// p8) as Player::ChangeCameraMover 0x8002bf0c calls it: 300.9 (0x8026a898), Player +0x24,
	// Player +0x28, Player +0x490, 1.
	memset(c, 0, sizeof(*c));
	c->cameraInfo = cameraInfo;
	c->povType = povType;
	c->disableLag = false;  // Player +0x28 = cPlayerSettings +8, 0 by ResetToDefaults 0x80033b24
	c->lookbackSpeed = 300.9f;
	c->noFocus = true;
	c->useBirdsEye = false;  // Player +0x29 = cPlayerSettings +9, 1 by ResetToDefaults
	c->viewMode = 1;
	topo_coord_init(&c->coord);  // TopologyCoordinate::__ct 0x8003c160
	drivecam_reset(c, car);
	// The ctor's +0x34 is Player +0x490 ? 1 : 0; ResetState (which the caller runs next) clears it.
	c->fov = 0x32dc;
	c->nearZ = 0.5f;
	m_identity(c->view);
	// tShaker::Reset 0x80262770 (CameraShake.cpp's static init; ResetCameraShakers 0x8017c220).
	c->shakeOn = false;
	c->shakeT = 0.0f;
	c->shakeDur = 1.0f;
	c->shakeFreq = 17.0f;
}

// ---- CameraShake.cpp: tShaker and its tEnvelope ----------------------------------------------
// ShakeAmplitudePoints 0x802c4ac0 (5 points, r13 - 0x5580's tEnvelope).
static const float k_shakeEnv[5][2] = { { 0.0f, 1.0f }, { 0.1f, 0.7f }, { 0.3f, 0.5f }, { 0.5f, 0.4f }, { 1.0f, 0.0f } };

// tEnvelope::OutOfRange 0x8017b9a0: before the first point or at / past the last.
static bool shake_env_out(float t) {
	return t < k_shakeEnv[0][0] || k_shakeEnv[4][0] <= t;
}

// tEnvelope::GetValue 0x8017ba2c (GetIndex 0x8017b954, GetSlope 0x8017b9dc): linear between the
// points; out of range 0 (0x80284ddc).
static float shake_env(float t) {
	if (shake_env_out(t))
		return 0.0f;
	int i = 0;
	while (k_shakeEnv[i][0] <= t && ++i < 5) {
	}
	if (i > 0)
		i--;
	const float slope = i <= 3 ? (k_shakeEnv[i + 1][1] - k_shakeEnv[i][1]) / (k_shakeEnv[i + 1][0] - k_shakeEnv[i][0]) : 0.0f;
	return slope * (t - k_shakeEnv[i][0]) + k_shakeEnv[i][1];
}

// tShaker::GetAmplitude 0x8017c02c: the envelope's value now (0 with none).
static float shake_amplitude(const DriveCam* c) {
	return c->shakeOn ? shake_env(c->shakeT) : 0.0f;
}

// tShaker::GetValue 0x8017c110: the direction times the envelope on even flicker counts
// ((int)(t x freq)), 0 on odd ones.
static void shake_value(const DriveCam* c, float out[3]) {
	const float v = (c->shakeOn && ((int)(c->shakeT * c->shakeFreq) & 1) == 0) ? shake_env(c->shakeT) : 0.0f;
	for (int k = 0; k < 3; k++)
		out[k] = c->shakeDir[k] * v;
}

// MaybeCameraShake(int player, bVector3* accel) 0x8017c3ec, for Car::MaybeCameraShake 0x800283ac
// (World::DoTimestep 0x8001fabc, each car with a Player; the accel is Car +0x7c, which
// FinishMovement 0x80024f3c sets to (velocity - last velocity) / dt). Not in the dash view
// (Player::IsCameraPOVInCar 0x8002dc8c: a drive camera with POV 3). The accel is biased by
// vShakeAccelBias (0.7, 0.5, 2: CameraShake.cpp's static init from 0x80284e40); from 250 to 600
// m/s^2 (fShakeIntensityCoeffs 0x80284ec0) a shake of 0.08 .. 0.16 for 0.3 .. 0.7 s starts
// (StartShaking 0x8017c06c: flicker 17, 0x80284e2c) unless the one running is still stronger.
// PORT: Player +0x60 == 7 (x0.8 amplitude, x1.2 time) is not a quick race's player.
static void shake_maybe(DriveCam* c, const float accel[3]) {
	if (c->povType == 3)
		return;
	const float b[3] = { 0.7f * accel[0], 0.5f * accel[1], 2.0f * accel[2] };
	float mag = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
	if (mag < 250.0f)
		return;
	if (mag > 600.0f)
		mag = 600.0f;
	const float f = (mag - 250.0f) / (600.0f - 250.0f);
	const float amp = f * (0.16f - 0.08f) + 0.08f;
	if (!(shake_amplitude(c) < amp))
		return;
	const float dur = f * (0.7f - 0.3f) + 0.3f;
	const float s = amp / mag;  // bNormalize(out, in, amp)
	for (int k = 0; k < 3; k++)
		c->shakeDir[k] = -(b[k] * s);
	c->shakeOn = true;
	c->shakeT = 0.0f;  // 0x80284df0
	c->shakeDur = dur;
	c->shakeFreq = 17.0f;
}

// tShaker::Update 0x8017c0b0 (UpdateCameraShakers 0x8017c1a0, with the frame's time): the
// envelope time runs at 1 / duration; out of range, the shake ends.
static void shake_update(DriveCam* c, float dt) {
	if (!c->shakeOn)
		return;
	c->shakeT = c->shakeT + dt / c->shakeDur;
	if (shake_env_out(c->shakeT))
		c->shakeOn = false;
}

// ApplyCameraShake(viewId, view) 0x8017c2a4 (view 1: shaker 0): with TheWorld's time scale
// (+0x2e0) at 1 or more, GetShake (0x8017c274) turned into view axes (eMulVector, w 0) and the
// view rotated by it -- x by vShakeRotation.x (z + y) = -1200 (z + y), y by 2000 x, z by
// 0 (x + y) (0x80284e38 / 0x80284e3c / 0x80284e30) -- after the view (eMulMatrix(view, view, R)).
static void shake_apply(DriveCam* c) {
	float s[4];
	shake_value(c, s);
	s[3] = 0.0f;
	float v[4];
	m_mulv4(v, c->view, s);
	M4 r;
	m_identity(r);
	m_rotx(r, r, (uint16_t)(int)(-1200.0f * (v[2] + v[1])));
	m_roty(r, r, (uint16_t)(int)(2000.0f * v[0]));
	m_rotz(r, r, (uint16_t)(int)(0.0f * (v[0] + v[1])));
	m_mul(c->view, c->view, r);
}

void drivecam_set_pov(DriveCam* c, int povType) {
	c->povType = povType;
}

void drivecam_set_disable_lag(DriveCam* c, bool on) {
	c->disableLag = on;
}

void drivecam_set_lookback_speed(DriveCam* c, float s) {
	c->lookbackSpeed = s;
}

void drivecam_update(DriveCam* c, const DriveCamCar* car, float dt, bool lookBack) {
	// SetLookBack 0x800a55a4: 1.0 (0x80271f30) or 0 (0x80271f34).
	c->lookbackTarget = lookBack ? 1.0f : 0.0f;

	// PORT: the world's MaybeCameraShake (its timestep) and UpdateCameraShakers, once a frame
	// ahead of the camera.
	shake_maybe(c, car->accel);
	shake_update(c, dt);

	// DriveCameraMover::Update 0x80097698.
	// Left out: CameraFollowDefaultCar (r13 -0x7504, 1) off, which follows the car of
	// CameraFollowThisCarInstead (GetCarByDriverNumber, bRefreshTweaker) -- a debug switch.
	// The birds-eye members +0x3c / +0x40 are zeroed here and read only by dead code.
	const float m = 1.0f;  // CamGlobalMultiplier (r13 -0x7568), set to 1 each update

	// The look back blend (+0x38) runs to +0x34 at lookbackSpeed a second.
	if (c->lookback < c->lookbackTarget) {
		c->lookback = c->lookbackSpeed * dt + c->lookback;
		if (c->lookback > c->lookbackTarget)
			c->lookback = c->lookbackTarget;
	} else if (c->lookback > c->lookbackTarget) {
		c->lookback = c->lookback - c->lookbackSpeed * dt;
		if (c->lookback < c->lookbackTarget)
			c->lookback = c->lookbackTarget;
	}

	// The POV (CameraInfo::GetPov); none of this type: SetPovType(0) (vtable +0x4c) and again.
	DriveCamPov pov;
	if (!drivecam_get_pov(c->cameraInfo, c->povType, &pov)) {
		c->povType = 0;
		if (!drivecam_get_pov(c->cameraInfo, 0, &pov))
			memset(&pov, 0, sizeof(pov));  // PORT: retail reads through NULL here
	}
	const bool outside = (uint16_t)pov.type <= 1 || pov.type == 4;

	// This update's forward acceleration (x of accel through the transposed car matrix: accel .
	// forward, plus the matrix's forward.w), sorted: a braking sample (scaled by
	// CamDecelScaleRatio 0.045) under CamRangeCheckD -0.3, a pulling one (CamAccelScaleRatio 0.6)
	// over CamRangeCheckA 0.7, else none.
	float val;
	int cls;
	{
		M4 t;
		m_transpose(t, car->mat);
		float a[3];
		m_mulv3(a, t, car->accel);
		if (a[0] * 0.045f * m < -0.3f * m) {
			cls = -1;
			val = a[0] * (0.045f * m);
		} else if (a[0] * 0.6f * m > 0.7f * m) {
			cls = 1;
			val = a[0] * (0.6f * m);
		} else {
			cls = 0;
			val = 0.0f;
		}
	}

	// Sixty samples a second (+0x390 the fraction carried) into the 20-sample ring. A run of ten
	// pulling (or braking) samples, with none of the ten before it, sets the lag target (+0x388) to
	// their mean -- less as the car slides (CamYawAdjuster 6), held to [CamDecelCap -1,
	// CamAccelCap 6] -- and a quiet sample among the last nine clears it.
	{
		const float f = dt * 60.0f + c->sampleFrac;  // 0x80271930
		const int n = (int)f;
		c->sampleFrac = f - (float)n;
		float* ring = c->accelRing;
		for (int s = 0; s < n; s++) {
			memmove(&ring[1], &ring[0], 19 * sizeof(float));
			ring[0] = val;
			int ev = 0;
			float sum = 0.0f;
			const float hiT = 0.7f * m, loT = -0.3f * m;  // CamRangeCheckA, CamRangeCheckD
			if (cls == 0) {
				for (int k = 1; k < 10; k++)
					if (ring[k] < hiT && ring[k] > loT)
						c->lagTarget = 0.0f;
			} else if (cls == 1) {
				if (!(c->lag > 0.0f)) {
					sum = val;
					ev = 1;
					for (int k = 1; k < 10; k++) {
						sum = sum + ring[k];
						if (ring[k] < hiT)
							ev = 0;
					}
					if (ev)
						for (int k = 10; k < 20; k++)
							if (ring[k] > hiT)
								ev = 0;
				}
			} else {
				if (!(c->lag < 0.0f)) {
					sum = val;
					ev = -1;
					for (int k = 1; k < 10; k++) {
						sum = sum + ring[k];
						if (ring[k] > loT)
							ev = 0;
					}
					if (ev)
						for (int k = 10; k < 20; k++)
							if (ring[k] < loT)
								ev = 0;
				}
			}
			if (!ev)
				continue;
			c->lagTarget = sum / 10.0f;  // 0x80271940
			float yaw = car_yaw(car);
			if (yaw < 0.0f)
				yaw = -yaw;
			float k = 1.0f - yaw * 6.0f;  // CamYawAdjuster
			if (k < 0.0f)
				k = 0.0f;
			c->lagTarget = c->lagTarget * k;
			if (c->lagTarget > 6.0f * m)  // CamAccelCap
				c->lagTarget = 6.0f * m;
			if (c->lagTarget < -1.0f * m)  // CamDecelCap
				c->lagTarget = -1.0f * m;
			c->holdTime = 0.0f;
			if (c->disableLag && car->speed > 5.0f) {  // 0x80271944
				if (car->driverMode == 1)
					c->lagTarget = c->lagTarget * 0.75f;  // 0x80271948
				c->adjustScale = 0.4f;                    // CamDisableAdjust
				c->lagTarget = c->lagTarget * 0.4f;
			} else {
				c->adjustScale = 1.0f;
			}
		}
	}

	// The lag (+0x384) towards its target: with none, back to 0 at CamBackAdjust 0.012 a 60th
	// (twice that over CamBackAdjustQuicker 3); out at CamAdjustment 0.03 a 60th (0.3 / 0.6 of it
	// near the target); in (braking) at 0.03, the target dropped under 5 mph. Past the target it
	// holds, up to CamHoldTimeout 2 s or a quiet sample.
	{
		const float s60 = dt * 60.0f;
		bool hold = false;
		if (c->lagTarget == 0.0f) {
			const float b = 0.012f * s60 * c->adjustScale;
			if (c->lag > 3.0f)
				c->lag = c->lag - (b + b);
			else if (c->lag > 0.0f)
				c->lag = c->lag > b ? c->lag - b : 0.0f;
			else if (c->lag < 0.0f)
				c->lag = c->lag < -b ? c->lag + b : 0.0f;
		} else if (c->lagTarget > 0.0f) {
			const float d = c->lag - c->lagTarget;
			if (d > 0.0f)
				hold = true;
			else if (d > -0.4f)  // 0x8027194c
				c->lag = 0.03f * c->adjustScale * s60 * 0.3f + c->lag;
			else if (d > -1.0f)  // 0x80271954
				c->lag = 0.03f * c->adjustScale * s60 * 0.6f + c->lag;
			else
				c->lag = 0.03f * c->adjustScale * s60 + c->lag;
		} else {
			if (car->speed * 2.237f < 5.0f)  // 0x8027195c m/s to mph
				c->lagTarget = 0.0f;
			else if (c->lag >= c->lagTarget)
				c->lag = -0.03f * c->adjustScale * s60 + c->lag;
			else
				hold = true;
		}
		if (hold) {
			c->holdTime = c->holdTime + dt;
			if (c->holdTime > 2.0f || cls == 0)
				c->lagTarget = 0.0f;
		}
	}

	// The lag as an offset (CamLagMultiplier 1, fading out to CamSpeedAdjust 500 mph), and the look
	// back as a 0..1 half-cosine.
	float k = 500.0f - car->speed * 2.237f;
	if (k < 0.0f)
		k = 0.0f;
	k = k / 500.0f;
	const float lagOff = c->disableLag ? 0.0f : c->lag * 1.0f * k;
	const float lb = 1.0f - (b_cos((uint16_t)(int)(c->lookback * 32768.0f)) + 1.0f) * 0.5f;

	// The boom: along, height, across, pitch. Left out: UseTweakables (r13 -0x7610, 0), whose Lag
	// 7.3, Height 2.3, LatOffset 0, Angle 10000 and MaxAngle stand in for the POV's.
	float fwd = outside ? lagOff * (1.0f - lb) + -pov.fwd : -pov.fwd;
	float height = pov.height;
	const int maxAngle = 10000;
	float lat = pov.lat;
	const int angle = pov.angle;
	if (outside && lagOff < 0.0f)
		height = lagOff * 0.2f + height;  // CamHeightMultiplierD

	// H: the world about the car's target (Car +0x4c) turned to the car -- inside, the car's own
	// axes (and the look back about z); outside, a yaw between its nose and where it is going.
	M4 I0, H;
	m_identity(I0);
	I0[3][0] = -car->target[0];
	I0[3][1] = -car->target[1];
	I0[3][2] = -car->target[2];
	c->lookbackAngle = (uint16_t)(int)(lb * 32768.0f);
	uint16_t yaw = 0;
	if (!outside) {
		M4 t;
		m_transpose(t, car->mat);
		// (CalculateLookbackAngle 0x800973d0 towards a second car sits behind a flag Update never
		// sets.)
		if (!c->useBirdsEye)
			m_rotz(t, t, c->lookbackAngle);
		m_mul(H, I0, t);
	} else {
		// The velocity, folded forward when it points back; at gDriftSpeed's length (none under
		// 8 m/s, all from 13) added to the nose.
		const float* fw = car->mat[0];
		float v[2] = { car->vel[0], car->vel[1] };
		const float d = v[0] * fw[0] + v[1] * fw[1];
		if (d < 0.0f) {
			const float s = d * -2.0f;  // 0x80271968
			const float ax = fw[0] * s, ay = fw[1] * s;
			v[1] = v[1] + ay;
			v[0] = v[0] + ax;
		}
		const float len = bw_sqrt(v[0] * v[0] + v[1] * v[1]);
		const float drift = drift_graph(len);
		// PORT: under 8 m/s the velocity's weight is 0, so it adds nothing -- except that a car at
		// exactly zero velocity (the port's grid: the sim holds it still through the countdown)
		// makes 0 / 0 here and bATan(NaN) = 0x4000, a fixed side-on view until the car moves
		// (the hardware test, 2026-11-24). Retail's grid car is never exactly still.
		if (drift == 0.0f)
			v[0] = v[1] = 0.0f;
		else
			b_normalize2(v, v, drift);
		const float w = 1.0f - drift;
		const float dir[2] = { fw[0] * w + v[0], fw[1] * w + v[1] };
		yaw = b_atan(dir[0], dir[1]);
		m_rotz(H, I0, (uint16_t)-yaw);
	}

	// M: the boom's turns. Outside, the yaw lags its change and is corrected back
	// (GetCorrectionYaw, by +0x68, which builds up with more than two wheels down); the pitch
	// follows the car's (bASin of forward.z, a ninth / third more or less by +0x68) through
	// GetCorrectionPitch, with RoadNoiseAmplitude 250 of dirt's road noise on top.
	M4 M;
	m_identity(M);
	const bool wasOutside = outside_pov(c);
	if (outside) {
		const uint16_t dyaw = (uint16_t)(yaw - c->prevYaw);
		const float wsign = car->wheelsOnGround > 2 ? 1.0f : -1.0f;
		c->correction = wsign * 0.24316f + c->correction;  // 0x80271980, a frame, not dt-scaled
		if (c->correction > 1.0f)
			c->correction = 1.0f;
		else if (c->correction < 0.0f)
			c->correction = 0.0f;
		const float corr = correction_yaw((uint16_t)(dyaw + c->yawOffset));
		const uint16_t off = (uint16_t)(dyaw + c->yawOffset + (int)(c->correction * corr * dt));
		m_rotz(M, M, off);
		c->prevYaw = yaw;
		c->yawOffset = off;
		const int p = b_asin(car->mat[0][2]);
		const int cam = c->camPitch;
		int e;
		if (c->lookbackAngle != 0)
			e = cam - p;
		else if (c->correction == 0.0f)
			e = p <= 0x7fff ? cam - (p - p / 9) : cam - (p + (0xffff - p) / 3);
		else
			e = p <= 0x7fff ? cam - (p + p / 9) : cam - (p - (0xffff - p) / 3);
		// (Update skips the step when wsign is 0; it is always +-1.)
		const int step = wsign == 0.0f ? 0 : (int)((float)correction_pitch((uint16_t)e) * dt * 25.0f);
		const uint16_t cp = (uint16_t)(cam + step);
		const uint16_t noisy = gqr3_u16(250.0f * road_noise_dirt(car->pos) + (float)cp);
		m_roty(M, M, noisy);
		if (!c->useBirdsEye)
			m_rotz(M, M, c->lookbackAngle);
		c->carPitch = (uint16_t)p;
		c->camPitch = cp;
	} else {
		c->yawOffset = 0;
		c->prevYaw = car->heading;
		c->camPitch = 0;
		c->carPitch = b_asin(car->mat[0][2]);
	}

	// The birds-eye look back: up and over the car (split screen: 16 along, 1 up, 3540 pitch).
	// Left out: view mode 3 (split screen)'s POV table (CameraInfo +0x60); one view on a 3DS.
	if (c->useBirdsEye && c->lookback > 0.0f) {
		const float look = c->lookback, w = 1.0f - look;
		const bool split = c->viewMode == 3;
		height = split ? w * height + -look : look * -3.0f + w * height;
		fwd = look * (split ? 16.0f : 18.0f) + w * fwd;
		m_roty(M, M, (uint16_t)-(uint16_t)(int)(look * (split ? 3540.0f : 5200.0f) + w * (float)angle));
	}

	// Outside: the eye where the boom puts it, kept off the walls (EnforceMinGapToWalls) and out of
	// the car's bounding circle (lifted over it; `ratio` then opens the pitch towards MaxAngle), the
	// moves taken back into the boom; and the off-centre the target needs in view (off2).
	float eye2[3] = { 0.0f, 0.0f, 0.0f }, off2[2] = { 0.0f, 0.0f }, ratio = 0.0f;
	if (wasOutside) {
		M4 T, inv;
		const float tv[3] = { fwd + 0.0f, lat, -height };
		m_translate(T, M, tv);
		m_mul(T, H, T);
		m_invert(inv, T);
		const float* eye = inv[3];
		const float mid[2] = { (eye[0] + car->pos[0]) * 0.5f, (eye[1] + car->pos[1]) * 0.5f };
		topo_set_interest(&c->coord, b_dist(car->pos, eye) * 0.5f + 1.0f, mid, car->vel);
		float q[3];
		m_mulv3(q, T, car->pos);
		float r = 1.0f / q[0];
		r = fsel(r - -1000.0f, r, -1000.0f);  // 0x802719a0
		r = fsel(1000.0f - r, r, 1000.0f);    // 0x802719a4
		r = -r;
		off2[0] = r * q[1];
		off2[1] = r * q[2];
		float push[4];
		enforce_min_gap(c, &c->coord, car->pos, eye, push);
		eye2[0] = eye[0] + push[0];
		eye2[1] = eye[1] + push[1];
		eye2[2] = eye[2] + push[2];
		const float dv[3] = { car->pos[0] - eye2[0], car->pos[1] - eye2[1], car->pos[2] - eye2[2] };
		const float len = bw_sqrt(dv[2] * dv[2] + (dv[0] * dv[0] + dv[1] * dv[1]));
		const float amin = fabsf(car->bbMin[0]);
		const float rad = fsel(car->bbMax[0] - amin, car->bbMax[0], amin) + 0.7f;  // 0x802719a8
		if (len < rad) {
			const float h = bw_sqrt(rad * rad - (dv[0] * dv[0] + dv[1] * dv[1]));
			const float dz = eye2[2] - car->pos[2];
			ratio = dz / h;
			const float lift = h - dz;
			eye2[2] = eye2[2] + lift;
			push[2] = push[2] + lift;
		}
		float pv[4];
		m_mulv4(pv, T, push);
		height = height + pv[2];
		lat = lat - pv[1];
		fwd = fwd - pv[0];
	}

	// The boom itself, then its pitch (angle, opened by ratio towards maxAngle). Only the inside
	// branch below reads M after this: an outside view is IsoProjectionMatrix's, which looks along
	// the boom as it was before the pitch (off2 puts the car where T saw it), so the POV's angle and
	// `ratio` never reach it -- as retail (0x80098c48, then 0x80098c68 with eye2, pos, off2).
	{
		const float tv[3] = { fwd, lat, -height };
		m_translate(M, M, tv);
		const uint16_t open = gqr3_u16(ratio * (float)(maxAngle - angle));
		m_roty(M, M, (uint16_t)-(angle + open));
	}
	if (wasOutside) {
		iso_projection(c->view, eye2, car->pos, off2);
	} else {
		// Inside: the eye no lower than 0.7 over the road under it, then turned to view axes.
		M4 t;
		m_mul(t, H, M);
		m_invert(t, t);
		const float g = topo_get_elevation(&c->coord, t[3], NULL, NULL, NULL);
		if (t[3][2] < g + 0.7f) {
			t[3][2] = g + 0.7f;
			m_invert(c->view, t);
		} else {
			m_mul(c->view, H, M);
		}
		m_rotx(c->view, c->view, 0x4000);
		m_roty(c->view, c->view, 0xc000);
	}

	// What goes to the Camera.
	c->renderDash = false;
	if (!wasOutside) {
		c->carNotToRender = true;
		if (pov.type == 3 && c->lookbackTarget != 1.0f)
			c->renderDash = true;
	} else {
		c->carNotToRender = false;
	}
	static const uint16_t k_fovTable[5] = { 0x32dc, 0x32dc, 0x4000, 0x4000, 0x32dc };  // 0x802ba974
	c->fov = (pov.type >= 0 && pov.type < 5) ? k_fovTable[pov.type] : 0x32dc;  // PORT: guarded
	c->nearZ = pov.type == 3 ? 0.4f : 0.5f;  // NearClipInCar (r13 -0x74fc), 0x80271964
	shake_apply(c);  // ApplyCameraShake(viewId 1, view) 0x8017c2a4
	// Left out: Camera +0xb0 (TargetDistance = bDistBetween(the camera's last position, car pos)),
	// and +0xb4 = 15 / +0xb8 = 65 (focal distance, depth of field) when +0x398 is 0 (the player's
	// is 1). SetCameraMatrix(view, RealTimeElapsed) 0x800886cc is the caller's (c->view).
	if (c->useBirdsEye)
		c->lookbackAngle = 0;
}

void drivecam_eye(const DriveCam* c, float eye[3]) {
	// PORT: the eye of the world-to-view matrix, -row 3 through the transposed 3x3.
	for (int i = 0; i < 3; i++)
		eye[i] = -(c->view[3][0] * c->view[i][0] + c->view[3][1] * c->view[i][1] + c->view[3][2] * c->view[i][2]);
}

void drivecam_look(const DriveCam* c, float eye[3], float at[3], float up[3]) {
	// PORT: view z (ahead) and -y (up) are the 3x3's columns 2 and 1.
	drivecam_eye(c, eye);
	for (int i = 0; i < 3; i++) {
		at[i] = eye[i] + c->view[i][2];
		up[i] = -c->view[i][1];
	}
}

uint16_t drivecam_fov(const DriveCam* c) {
	return c->fov;
}

// NFSUG-3DS (#63): b_atan and rot_sc for trackmap.c (TrackMap::GetAngle's bATan, and its
// eRotateX / eRotateZ in MapToScreen and GetBoxOnMap).
uint16_t drivecam_batan(float x, float y) {
	return b_atan(x, y);
}

void drivecam_rot_sc(uint16_t a, float* s, float* c) {
	rot_sc(a, s, c);
}
