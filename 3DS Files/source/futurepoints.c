// futurepoints -- retail's FuturePoint / FuturePoints (Speed.elf 0x801bc72c..0x801c0b40). New for
// NFSUG-3DS (TASKS.md #62); see futurepoints.h. The traffic's parts (the aggregate data,
// IsDrivingLineValid / CanChangeDrivingLine, InterpolateDrivingLineSpeed,
// GetMinForwardSlopeDifference, AllowTeleportation) came with the traffic port
// (docs/retail_traffic.md), and the InvalidLaneChange tables (below). Left out: Dump (debug).
#include "futurepoints.h"

#include <math.h>
#include <string.h>

#include "aiutil.h"

// ---- FuturePoint --------------------------------------------------------------------------------

TrackRoutePoint* fpt_route_point(const FuturePoint* p) {
	if (p->route == -1 || p->point == -1 || p->route < 0)
		return NULL;
	TrackRoute* r = tr_get_route(p->route);
	return r ? &r->points[p->point] : NULL;
}

// GetDrivingLineNumberInCorrectDirection 0x801c055c (forwards: as is) / 0x801c06bc (backwards).
static int line_in_dir(bool backwards, int line) {
	return backwards ? tr_make_driving_line_number_backwards(line) : line;
}

static float line_offset(const TrackRoutePoint* pt, bool backwards, int line) {
	return (float)pt->lineOffset[line_in_dir(backwards, line)] * (1.0f / 256.0f);
}

// GetFixup 0x801bf9e4 (GetDrivingLineIndex / GetTrafficLaneIndex).
static int fixup_slot(int line) {
	if (tr_is_forwards_driving_line(line))
		return 0;
	if (tr_is_forwards_traffic_lane(line))
		return 1 + (line - TR_LINE_TRAFFIC_FWD);
	return -1;
}

float fpt_get_fixup(const FuturePoint* p, int line) {
	const int s = fixup_slot(line);
	return s < 0 ? 0.0f : p->fixup[s];
}

float fpt_get_max_l(const FuturePoint* p, int line) {
	const int s = fixup_slot(line);
	return s < 0 ? 0.0f : p->maxL[s];
}

float fpt_get_min_l(const FuturePoint* p, int line) {
	const int s = fixup_slot(line);
	return s < 0 ? 0.0f : p->minL[s];
}

// GetLFromRoutePoint 0x801c05cc (forwards) / 0x801c0748 (backwards): to the right of the heading.
static float l_from_route_point(bool backwards, const TrackRoutePoint* pt, const float p[2]) {
	const float* h = backwards ? pt->bwd : pt->fwd;
	return (p[0] - pt->pos[0]) * h[1] - (p[1] - pt->pos[1]) * h[0];
}

// GetDFromRoutePoint 0x801c0574 / 0x801c06f0: along the heading.
static float d_from_route_point(bool backwards, const TrackRoutePoint* pt, const float p[2]) {
	const float* h = backwards ? pt->bwd : pt->fwd;
	return (p[0] - pt->pos[0]) * h[0] + (p[1] - pt->pos[1]) * h[1];
}

// GetPositionFromRoutePoint(bVector3) 0x801c064c / 0x801c07c8.
static void position_from_route_point3(bool backwards, const TrackRoutePoint* pt, float out[3], float along,
                                       float side) {
	if (backwards)
		tr_point_get_backward_position3(pt, out, along, side);
	else
		tr_point_get_forward_position3(pt, out, along, side);
}

void fpt_get_position3(const FuturePoint* p, float out[3], float dist, float lateral, int line) {
	const TrackRoutePoint* pt = fpt_route_point(p);
	if (!pt) {
		out[0] = out[1] = out[2] = 0.0f;
		return;
	}
	const float fix = fpt_get_fixup(p, line);
	position_from_route_point3(p->backwards, pt, out, dist - p->dist, lateral + (line_offset(pt, p->backwards, line) + fix));
}

void fpt_get_position2(const FuturePoint* p, float out[2], float dist, float lateral, int line) {
	float v[3];
	fpt_get_position3(p, v, dist, lateral, line);
	out[0] = v[0];
	out[1] = v[1];
}

float fpt_get_l(const FuturePoint* p, const float pos[2], int line) {
	const TrackRoutePoint* pt = fpt_route_point(p);
	if (!pt)
		return 0.0f;
	const float fix = fpt_get_fixup(p, line);
	return l_from_route_point(p->backwards, pt, pos) - (line_offset(pt, p->backwards, line) + fix);
}

float fpt_get_d(const FuturePoint* p, const float pos[2]) {
	const TrackRoutePoint* pt = fpt_route_point(p);
	if (!pt)
		return 0.0f;
	return d_from_route_point(p->backwards, pt, pos) + p->dist;
}

float fpt_get_amount_out_of_bounds(const FuturePoint* p, float l, int line) {
	if (0.0f < l)
		return l - fpt_get_max_l(p, line);
	return -l + fpt_get_min_l(p, line);
}

float fpt_get_driving_line_speed(const FuturePoint* p, int line) {
	const TrackRoutePoint* pt = fpt_route_point(p);
	if (!pt)
		return 0.0f;
	return (float)pt->lineSpeed[line_in_dir(p->backwards, line)];
}

float fpt_get_unadjusted_max_l(const FuturePoint* p, int line) {
	const TrackRoutePoint* pt = fpt_route_point(p);
	if (!pt)
		return 0.0f;
	const float fix = fpt_get_fixup(p, line);
	const float w = p->backwards ? pt->widthLeft : pt->widthRight;
	return w - (line_offset(pt, p->backwards, line) + fix);
}

float fpt_get_unadjusted_min_l(const FuturePoint* p, int line) {
	const TrackRoutePoint* pt = fpt_route_point(p);
	if (!pt)
		return 0.0f;
	const float fix = fpt_get_fixup(p, line);
	const float w = p->backwards ? pt->widthRight : pt->widthLeft;
	return -w - (line_offset(pt, p->backwards, line) + fix);
}

// ---- FuturePoints -------------------------------------------------------------------------------

void fp_init(FuturePoints* f, int dir) {
	memset(f, 0, sizeof *f);
	f->dir = dir;
	fp_clear(f);
}

// ClearAggregateData 0x801bc7c8.
static void clear_aggregate_data(FuturePoints* f) {
	f->lineExtends = true;
	for (int i = 0; i < 6; i++)
		f->laneExtends[i] = true;
	f->firstIntersection = -1;
	f->anySp10 = false;
	f->firstType9 = -1;
}

// Clear 0x801bc72c.
void fp_clear(FuturePoints* f) {
	f->count = 0;
	f->index = -1;
	clear_aggregate_data(f);
}

// The TrackRoute word at +0x34 + line x 0x34 has the line when its high half is set (the
// `& 0xffff0000` test). NFSUG-3DS: read as aidriver.c's choice_is_valid reads it (bytes 0 and 1
// of the word as loaded); the PC data's byte order of that word is unverified.
static bool route_has_driving_line(const TrackRoute* r, int line) {
	const uint8_t* b = (const uint8_t*)r;
	return b[0x34 + line * 0x34] != 0 || b[0x35 + line * 0x34] != 0;
}

// UpdateDrivingLineExtendsAllTheWay 0x801bd8e4: clears what route `r` lacks (the class line in
// the points' direction, lanes 11..16).
static void update_driving_line_extends_all_the_way(FuturePoints* f, const TrackRoute* r) {
	const bool bw = f->dir == 1;
	if (!route_has_driving_line(r, line_in_dir(bw, f->carClass)))
		f->lineExtends = false;
	for (int i = 0; i < 6; i++)
		if (r->hasLine[line_in_dir(bw, TR_LINE_TRAFFIC_FWD + i)] == 0)
			f->laneExtends[i] = false;
}

// FillInAggregateData 0x801bca88: from the car's point on. Per Update: one pass over the points
// (the signpost loop only until a type-9 one is found).
static void fill_in_aggregate_data(FuturePoints* f) {
	clear_aggregate_data(f);
	for (int i = f->index > 0 ? f->index : 0; i < f->count; i++) {
		const FuturePoint* p = &f->fp[i];
		const TrackRoutePoint* pt = fpt_route_point(p);
		if (!pt)
			continue;  // NFSUG-3DS guard
		if (i == 0 || p->route != f->fp[i - 1].route) {
			const TrackRoute* r = tr_get_route(p->route);
			if (r)
				update_driving_line_extends_all_the_way(f, r);
		}
		if (tr_point_get_traffic_intersection_number(pt) != 0x1f && f->firstIntersection == -1)
			f->firstIntersection = i;
		const int ns = tr_point_get_num_signposts(pt);
		for (int k = 0; k < ns && f->firstType9 == -1; k++) {
			const Signpost* sp = tr_point_get_signpost(pt, k);
			if (!sp)
				continue;
			if (sp->type == 9)
				f->firstType9 = i;
			if (sp->unke[2] != 0)  // +0x10
				f->anySp10 = true;
		}
	}
}

// The lines FillUpArray / FillInFuturePointMinAndMaxL keep: the class line, then lanes 11..16.
static int slot_line(int s, int carClass) {
	return s == 0 ? carClass : TR_LINE_TRAFFIC_FWD + (s - 1);
}

// IncrementPoint 0x801bed90 (forwards) / 0x801beeb4 (backwards), over IncrementPointForwards
// 0x801becb0 / IncrementPointBackwards 0x801becd0.
static bool increment_point(const FuturePoints* f, int* idx, const TrackRoute* r) {
	const bool up = (f->dir == 0) == (r->reversed == 0);
	if (up) {
		(*idx)++;
		return *idx < r->numPoints;
	}
	(*idx)--;
	return *idx >= 0;
}

// AdvancePoint 0x801bc814.
static bool advance_point(const FuturePoints* f, TrackRoute** route, TrackRoutePoint** pt, int* idx, bool* took,
                          const FpCar* car) {
	const int ns = tr_point_get_num_signposts(*pt);
	for (int i = 0; i < ns; i++) {
		const Signpost* sp = tr_point_get_signpost(*pt, i);
		if (!sp)
			continue;
		if (sp->type == 3 && ((sp->backwards == 1) != (f->dir == 0)))
			return false;
		if (car->decide && car->decide(car->user, sp)) {
			*route = tr_signpost_get_new_route(sp);
			*pt = tr_signpost_get_new_route_point(sp);
			if (!*route || !*pt)
				return false;  // NFSUG-3DS: a signpost to a route that is not loaded
			*idx = tr_point_index(*route, *pt);
			*took = true;
			return true;
		}
	}
	const bool ok = increment_point(f, idx, *route);
	if (ok) {
		*pt = &(*route)->points[*idx];
		*took = false;
	}
	return ok;
}

// CreateNewFuturePoint 0x801c086c / 0x801c0adc + SetData 0x801bf1f4 + AddPoint 0x801bc978.
static void add_point(FuturePoints* f, float dist, int route, int point, const float fix[FP_FIXUPS], bool took) {
	if (f->count >= FP_MAX)
		return;
	FuturePoint* p = &f->fp[f->count];
	memset(p, 0, sizeof *p);
	const TrackRoute* r = route >= 0 ? tr_get_route(route) : NULL;
	p->backwards = (f->dir == 1) != (r && r->reversed);
	memcpy(p->fixup, fix, sizeof p->fixup);
	p->dist = dist;
	p->route = (int8_t)route;
	p->point = (int16_t)point;
	p->took = took;
	f->count++;
}

// FuturePointsForwards / Backwards::GetLengthFromRoutePoint 0x801c0a40 / 0x801c0cb0.
static float length_from_route_point(const FuturePoints* f, const TrackRoutePoint* pt) {
	return f->dir == 0 ? pt->lenFwd : pt->lenBwd;
}

// ReduceFixup 0x801bd894: toward 0 by 0.04 per metre.
static void reduce_fixup(float len, float* fix) {
	float v = *fix;
	if (v <= 0.0f) {
		const float t = len * 0.04f + v;
		v = 0.0f;
		if (t - 0.0f < 0.0f)
			v = t;
	} else {
		v = v - len * 0.04f;
		if (v - 0.0f < 0.0f)
			v = 0.0f;
	}
	*fix = v;
}

// ClampFixup 0x801bedc4 (forwards) / 0x801beee8 (backwards).
static void clamp_fixup(const FuturePoints* f, float* fix, int line, const TrackRoutePoint* pt) {
	const bool bw = f->dir == 1;
	float v = *fix;
	const float m = tr_is_forwards_driving_line(line) ? 3.0f : 1.0f;
	const float off = line_offset(pt, bw, line);
	const float lo = (-(bw ? pt->widthRight : pt->widthLeft) - off) + m;
	if (v - lo < 0.0f)
		v = lo;
	const float hi = ((bw ? pt->widthLeft : pt->widthRight) - off) - m;
	if (hi - v < 0.0f)
		v = hi;
	*fix = v;
}

// GetDrivingLineFixup 0x801bd77c: the old point's line position, as an L on the new point's line.
static float driving_line_fixup(const FuturePoints* f, const TrackRoutePoint* newPt, const TrackRoutePoint* oldPt,
                                int line) {
	const bool bw = f->dir == 1;
	float pos[3];
	position_from_route_point3(bw, oldPt, pos, 0.0f, line_offset(oldPt, bw, line));
	return l_from_route_point(bw, newPt, pos) - line_offset(newPt, bw, line);
}

// FillUpArray 0x801bce74.
static void fill_up_array(FuturePoints* f, float maxDist, const FpCar* car) {
	if (f->count < 1)
		return;
	const FuturePoint* last = &f->fp[f->count - 1];
	TrackRoute* route = last->route >= 0 ? tr_get_route(last->route) : NULL;
	if (!route || last->point < 0)
		return;
	int idx = last->point;
	TrackRoutePoint* pt = &route->points[idx];
	TrackRoutePoint* prev = pt;
	float dist = last->dist;
	float fix[FP_FIXUPS];
	memcpy(fix, last->fixup, sizeof fix);
	int iter = 0;
	for (;;) {
		if ((maxDist < dist && 9 < f->count) || 0x27 < f->count)
			return;
		bool took = false;
		if (!advance_point(f, &route, &pt, &idx, &took, car))
			return;
		float len;
		if (!took) {
			len = length_from_route_point(f, prev);
			for (int s = 0; s < FP_FIXUPS; s++) {
				reduce_fixup(len, &fix[s]);
				clamp_fixup(f, &fix[s], slot_line(s, car->carClass), pt);
			}
		} else {
			len = d_from_route_point(f->dir == 1, prev, pt->pos);
			while (len < 0.1f) {
				bool t2 = false;
				if (!advance_point(f, &route, &pt, &idx, &t2, car))
					return;
				iter++;
				len = d_from_route_point(f->dir == 1, prev, pt->pos);
				if (100 < iter)
					return;
			}
			for (int s = 0; s < FP_FIXUPS; s++) {
				const int line = slot_line(s, car->carClass);
				fix[s] = fix[s] + driving_line_fixup(f, pt, prev, line);
				clamp_fixup(f, &fix[s], line, pt);
			}
		}
		dist = dist + len;
		iter++;
		add_point(f, dist, route->number, idx, fix, took);
		prev = pt;
		if (100 < iter)
			return;
	}
}

// BuildArray 0x801bcd9c.
static void build_array(FuturePoints* f, const DrivingLocation* loc, const FpCar* car) {
	const float zero[FP_FIXUPS] = {0};
	add_point(f, 0.0f, loc->route ? loc->route->number : -1, loc->route ? tr_point_index(loc->route, loc->point) : -1,
	          zero, false);
	fill_up_array(f, car->lookahead, car);
}

// GetIndex 0x801bd690.
static int get_index(const FuturePoints* f, const DrivingLocation* loc) {
	if (!loc->route || !loc->point)
		return -1;
	const int r = loc->route->number, p = tr_point_index(loc->route, loc->point);
	for (int i = 0; i < f->count; i++)
		if (f->fp[i].route == r && f->fp[i].point == p)
			return i;
	return -1;
}

// ShiftLeft 0x801bda34.
static void shift_left(FuturePoints* f, int n) {
	if (!(n < f->count))
		return;
	const float base = f->fp[n].dist;
	for (int i = 0; i < f->count - n; i++) {
		f->fp[i] = f->fp[i + n];
		f->fp[i].dist = f->fp[i].dist - base;
	}
	f->count -= n;
	if (f->count == 0) {
		f->index = -1;
	} else {
		f->index = f->index - n > 0 ? f->index - n : 0;
	}
	fill_in_aggregate_data(f);
}

// FillInFuturePointMinAndMaxL 0x801bd2ec.
static void fill_min_max_l(FuturePoints* f, const FpCar* car) {
	if (f->count < 1)
		return;
	const float curv = fp_calculate_curvature(f, car->carClass, car->pos, -1.0f);
	FuturePoint* last = &f->fp[f->count - 1];
	for (int s = 0; s < FP_FIXUPS; s++) {
		const int line = slot_line(s, car->carClass);
		last->minL[s] = fpt_get_unadjusted_min_l(last, line);
		last->maxL[s] = fpt_get_unadjusted_max_l(last, line);
	}
	for (int i = f->count - 2; i >= 0; i--) {
		FuturePoint* a = &f->fp[i];
		const FuturePoint* b = &f->fp[i + 1];
		const float d = (b->dist - a->dist) * 0.1f;
		{
			float mn = fpt_get_unadjusted_min_l(a, car->carClass);
			float mx = fpt_get_unadjusted_max_l(a, car->carClass);
			const float w = mx - mn;
			float dMin = d, dMax = d;
			if (curv <= -0.12f) {
				if (-4.0f < mn && 15.0f <= w)
					mn = 0.0f;
				dMin = d * 3.0f;
			}
			if (0.12f <= curv) {
				if (mx < 4.0f && 15.0f <= w)
					mx = 0.0f;
				dMax = d * 3.0f;
			}
			const float lo = b->minL[0] - dMax;
			const float hi = b->maxL[0] + dMin;
			if (mn - lo < 0.0f)
				mn = lo;
			a->minL[0] = mn;
			a->maxL[0] = (mx - hi < 0.0f) ? mx : hi;
		}
		for (int s = 1; s < FP_FIXUPS; s++) {
			const int line = slot_line(s, car->carClass);
			float mn = fpt_get_unadjusted_min_l(a, line);
			const float mx = fpt_get_unadjusted_max_l(a, line);
			const float lo = b->minL[s] - d;
			const float hi = b->maxL[s] + d;
			if (mn - lo < 0.0f)
				mn = lo;
			a->minL[s] = mn;
			a->maxL[s] = (mx - hi < 0.0f) ? mx : hi;
		}
	}
}

// Update 0x801bcc78.
void fp_update(FuturePoints* f, const DrivingLocation* loc, const FpCar* car) {
	f->carClass = car->carClass;
	const int i = get_index(f, loc);
	float base = 0.0f;
	if (i == -1) {
		fp_clear(f);
	} else {
		int n = i;
		if (car->keepBehind)
			n = i - 20 > 0 ? i - 20 : 0;
		shift_left(f, n);
		base = f->fp[i - n].dist;
		f->index = i;  // as retail: the index before the shift
	}
	if (loc->route && loc->point) {
		if (f->count == 0)
			build_array(f, loc, car);
		else
			fill_up_array(f, base + car->lookahead, car);
		fill_in_aggregate_data(f);
		fill_min_max_l(f, car);
	}
}

int fp_get_closest_point(const FuturePoints* f, const float pos[2], int flags, int start) {
	int best = -1;
	float bestD = 1e14f;  // DAT_8028ae48
	int i = start > 0 ? start : 0;
	while (i < f->count) {
		const FuturePoint* p = &f->fp[i];
		const TrackRoutePoint* pt = fpt_route_point(p);
		float d = 0.0f;
		if (pt)
			d = ai_dist2(pt->pos, pos);
		if ((!(flags & 1) || fpt_get_d(p, pos) < p->dist) && (!(flags & 2) || p->dist < fpt_get_d(p, pos)) && d < bestD) {
			best = i;
			bestD = d;
		}
		const int skip = (int)(d / 24.0f) - 2;
		if (0 < skip)
			i += skip;
		i++;
	}
	return best;
}

int fp_get_closest_point_dist(const FuturePoints* f, float d, int flags, int start) {
	int best = -1;
	float bestD = 99999.0f;
	for (int i = start; i < f->count; i++) {
		const float pd = f->fp[i].dist;
		if ((!(flags & 1) || d <= pd) && (!(flags & 2) || pd <= d)) {
			const float a = fabsf(pd - d);
			if (best == -1 || a < bestD) {
				best = i;
				bestD = a;
			}
		}
	}
	return best;
}

int fp_get_dl(const FuturePoints* f, const float pos[2], float* d, float* l, int line) {
	if (f->count < 1) {
		*d = 0.0f;
		*l = 0.0f;
		return 0;
	}
	float dd = 0.0f;
	int idx = -1;
	const FuturePoint* prev = &f->fp[0];
	const FuturePoint* hit = NULL;
	for (int i = 0; i < f->count; i++) {
		const FuturePoint* p = &f->fp[i];
		if (fpt_get_d(p, pos) < p->dist) {
			dd = fpt_get_d(prev, pos);
			idx = i;
			hit = p;
			break;
		}
		prev = p;
	}
	if (!hit) {
		idx = f->count - 1;
		hit = &f->fp[idx];
		dd = fpt_get_d(hit, pos);
	}
	*d = dd;
	*l = fpt_get_l(hit, pos, line);
	return idx;
}

// GetDL(Car*, ...) 0x801be148, with GetL(Car*, float, int) 0x801bf834 / 0x801bf8e0: L off the
// previous point when there is one.
int fp_get_dl_car(const FuturePoints* f, const float pos[2], float* d, float* l, int line) {
	float dd = 0.0f, ll = 0.0f;
	const int idx = fp_get_dl(f, pos, &dd, &ll, line);
	*d = dd;
	if (f->count < 1) {
		*l = 0.0f;
		return idx;
	}
	const FuturePoint* p = &f->fp[idx];
	if (idx > 0)
		p = &f->fp[idx - 1];
	*l = fpt_get_l(p, pos, line);
	return idx;
}

// CalculateCurvature(int, int, float) 0x801be308, for dist < 0 (the only use): the first point,
// the one at (count - idx) / 2 (sic) and the last.
float fp_calculate_curvature_at(const FuturePoints* f, int line, int idx, float dist) {
	const int n = f->count;
	if (n - idx < 2)
		return 0.0f;
	int mid = -1, end = -1;
	if (0.0f <= dist) {
		// PORT: the dist >= 0 search (point pairs dist apart) has no caller in the AI; left out.
	}
	if (end == -1) {
		end = n - 1;
		mid = (n - idx) / 2;
	}
	float a[2], m[2], e[2];
	fpt_get_position2(&f->fp[idx], a, f->fp[idx].dist, 0.0f, line);
	fpt_get_position2(&f->fp[mid], m, f->fp[mid].dist, 0.0f, line);
	fpt_get_position2(&f->fp[end], e, f->fp[end].dist, 0.0f, line);
	float u[2] = {a[0] - m[0], a[1] - m[1]};
	float v[2] = {m[0] - e[0], m[1] - e[1]};
	ai_normalize2(u, u);
	ai_normalize2(v, v);
	const float z = u[0] * v[1] - u[1] * v[0];
	float r = 0.0f;
	if (5e-11f < z * z)
		r = sqrtf(z * z);
	return z < 0.0f ? -r : r;
}

float fp_calculate_curvature(const FuturePoints* f, int line, const float pos[2], float dist) {
	const int idx = fp_get_closest_point(f, pos, 1, 0);
	if (idx == -1)
		return 0.0f;
	return fp_calculate_curvature_at(f, line, idx, dist);
}

const Signpost* fp_which_signpost_was_taken(const FuturePoints* f, int i) {
	if (i < 0 || i + 1 >= f->count || !f->fp[i + 1].took)
		return NULL;
	const TrackRoutePoint* pt = fpt_route_point(&f->fp[i]);
	if (!pt)
		return NULL;
	const int ns = tr_point_get_num_signposts(pt);
	for (int k = 0; k < ns; k++) {
		const Signpost* sp = tr_point_get_signpost(pt, k);
		if (sp && sp->newRoute == (uint8_t)f->fp[i + 1].route)
			return sp;
	}
	return NULL;
}

// ---- the traffic's ------------------------------------------------------------------------------

float fpt_get_forward_slope(const FuturePoint* p) {
	const TrackRoutePoint* pt = fpt_route_point(p);
	if (!pt)
		return 0.0f;  // DAT_8028af18
	return p->backwards ? pt->bwdSlope : pt->fwdSlope;
}

bool fp_does_driving_line_extend_all_the_way(const FuturePoints* f, int line) {
	if (tr_is_forwards_driving_line(line))
		return f->lineExtends;  // +0xac (the class line's one slot)
	if (tr_is_forwards_traffic_lane(line))
		return f->laneExtends[(unsigned)(line - TR_LINE_TRAFFIC_FWD) % 6u];
	return false;
}

bool fp_is_driving_line_valid(const FuturePoints* f, int i, int line, int carType) {
	const bool dl = tr_is_forwards_driving_line(line), lane = tr_is_forwards_traffic_lane(line);
	if (!dl && !lane)
		return false;
	if (i < 0 || i >= f->count)
		return false;  // NFSUG-3DS guard
	const FuturePoint* p = &f->fp[i];
	const int l = line_in_dir(p->backwards, line);  // vtable +0x2c
	const TrackRoute* r = (p->route == -1 || p->point == -1 || p->route < 0) ? NULL : tr_get_route(p->route);
	if (!r)
		return false;  // NFSUG-3DS: retail reads through NULL
	if (dl ? !route_has_driving_line(r, l) : r->hasLine[l] == 0)
		return false;
	if (carType != 2 && lane && !fp_does_driving_line_extend_all_the_way(f, line))
		return false;
	return true;
}

// InvalidLaneChangesTrack1206 0x802c79b4 / ...1214 0x802c7aa4: twelve { from, to, lo, hi,
// direction } each, a lane change (traffic lanes 11..15) refused while the car's distance is in
// [lo, hi].
typedef struct {
	int from, to;
	float lo, hi;
	int dir;
} InvalidLaneChange;
static const InvalidLaneChange k_invalid1206[12] = {
	{ 11, 12, 895.0f, 1122.0f, 0 }, { 12, 11, 895.0f, 1122.0f, 0 },
	{ 13, 14, 895.0f, 1122.0f, 0 }, { 14, 13, 895.0f, 1122.0f, 0 },
	{ 12, 13, 1277.0f, 1508.0f, 0 }, { 13, 12, 1277.0f, 1508.0f, 0 },
	{ 13, 14, 1046.0f, 1285.0f, 1 }, { 14, 13, 1046.0f, 1285.0f, 1 },
	{ 14, 15, 1434.0f, 1663.0f, 1 }, { 15, 14, 1434.0f, 1663.0f, 1 },
	{ 12, 13, 1434.0f, 1663.0f, 1 }, { 13, 12, 1434.0f, 1663.0f, 1 },
};
static const InvalidLaneChange k_invalid1214[12] = {
	{ 11, 12, 882.0f, 1128.0f, 0 }, { 12, 11, 882.0f, 1128.0f, 0 },
	{ 13, 14, 882.0f, 1128.0f, 0 }, { 14, 13, 882.0f, 1128.0f, 0 },
	{ 12, 13, 1262.0f, 1517.0f, 0 }, { 13, 12, 1262.0f, 1517.0f, 0 },
	{ 13, 14, 1038.0f, 1294.0f, 1 }, { 14, 13, 1038.0f, 1294.0f, 1 },
	{ 14, 15, 1426.0f, 1665.0f, 1 }, { 15, 14, 1426.0f, 1665.0f, 1 },
	{ 12, 13, 1426.0f, 1665.0f, 1 }, { 13, 12, 1426.0f, 1665.0f, 1 },
};
static int s_track;
static unsigned s_refused;  // PORT: a count for the tests and the race log

void fp_set_track(int track) {
	s_track = track;
	s_refused = 0;
}

unsigned fp_refused_lane_changes(void) {
	return s_refused;
}

// InvalidLaneChange::IsValidLaneChange 0x801bff90.
static bool is_valid_lane_change(float dist, int from, int to, int dir, int track) {
	const InvalidLaneChange* t = track == 1206 ? k_invalid1206 : track == 1214 ? k_invalid1214 : NULL;
	if (!t)
		return true;
	for (int k = 0; k < 12; k++)
		if (t[k].dir == dir && t[k].from == from && t[k].to == to && t[k].lo <= dist && dist <= t[k].hi) {
			s_refused++;
			return false;
		}
	return true;
}

bool fp_can_change_driving_line(const FuturePoints* f, int i, int from, int to, int carType, float dist,
	int dir) {
	if (!tr_is_forwards_driving_line(to) && !tr_is_forwards_traffic_lane(to))
		return false;
	if (!fp_is_driving_line_valid(f, i, to, carType))
		return false;
	if (!tr_is_forwards_traffic_lane(from) || !tr_is_forwards_traffic_lane(to))
		return true;
	// (Retail also takes this point's GetDistanceAroundTrack 0x8003ec88 here and drops it.)
	if (s_track != 1206 && s_track != 1214)
		return true;
	// One lane at a time from `from` to `to`, each step checked.
	if (to < from) {
		for (int l = from; l > to; l--)
			if (!is_valid_lane_change(dist, l, l - 1, dir, s_track))
				return false;
	} else {
		for (int l = from; l < to; l++)
			if (!is_valid_lane_change(dist, l, l + 1, dir, s_track))
				return false;
	}
	return true;
}

float fp_interpolate_driving_line_speed(const FuturePoints* f, float d, int line) {
	if (f->count <= 0)
		return 0.0f;  // NFSUG-3DS: retail reads fp[-1]
	int idx = 0;
	if (f->fp[0].dist <= d) {
		idx = -1;  // the first point past d, -1 none
		for (int i = 1; i < f->count; i++) {
			if (!(f->fp[i].dist <= d)) {
				idx = i;
				break;
			}
		}
	}
	if (idx == 0)
		return fpt_get_driving_line_speed(&f->fp[0], line);
	if (idx == -1)
		return fpt_get_driving_line_speed(&f->fp[f->count - 1], line);
	const FuturePoint* a = &f->fp[idx - 1];
	const FuturePoint* b = &f->fp[idx];
	const float t = (b->dist - d) / (b->dist - a->dist);
	return (1.0f - t) * fpt_get_driving_line_speed(b, line) + t * fpt_get_driving_line_speed(a, line);  // DAT_8028aeb4
}

bool fp_are_driving_line_speeds_increasing_monotonically(const FuturePoints* f, int line, int start) {
	// NFSUG-3DS: a start below 0 starts at the first point (retail would read before its array).
	for (int i = start < 0 ? 0 : start; i < f->count - 1; i++)
		if (fpt_get_driving_line_speed(&f->fp[i], line) > fpt_get_driving_line_speed(&f->fp[i + 1], line))
			return false;
	return true;
}

float fp_get_min_forward_slope_difference(const FuturePoints* f, int start, float d, float* atD) {
	float mn = 99999.0f;  // DAT_8028aeb8
	*atD = 99999.0f;
	if (start < 0)
		start = 0;  // NFSUG-3DS guard
	for (int i = start; i < f->count - 1 && f->fp[i].dist <= d; i++) {
		const float diff = fpt_get_forward_slope(&f->fp[i + 1]) - fpt_get_forward_slope(&f->fp[i]);
		if (diff < mn) {
			*atD = f->fp[i].dist;
			mn = diff;
		}
	}
	return mn;
}

bool fp_allow_teleportation(const FuturePoints* f, float d) {
	const int c = fp_get_closest_point_dist(f, d, 1, 0);
	const int rem = c == -1 ? 0 : f->count - c;
	return f->anySp10 && rem < 2;
}
