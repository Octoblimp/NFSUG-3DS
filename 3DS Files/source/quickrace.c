/* NFSUG-3DS quickrace.c -- new for UG1 (TASKS.md #67): the race a Quick Race starts. See
 * quickrace.h. */
#include "quickrace.h"

#include <stdarg.h>
#include <stdio.h>

#include "dbglog.h"
#include "racescene.h"
#include "trackinfo.h"

static void qlog(const char* fmt, ...) {
	char b[240];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	dbglog_line("RaceStarter: ", b);
}

void qr_log_event(const QrRaceEvent* ev) {
	static const char* const k_type[QR_RACE_TYPES] = { "circuit", "sprint", "lap knockout", "free run",
	                                                   "tournament", "drag", "drift" };
	const char* type = ev->raceType >= 0 && ev->raceType < QR_RACE_TYPES ? k_type[ev->raceType] : "?";
	qlog("race event: type %d (%s), track %d (%s, stream %s) %s, point-to-point %d", ev->raceType, type,
	     ev->track, ev->trackInfo ? ti_name(ev->trackInfo) : "no TrackInfo", ev->stream ? ev->stream : "none",
	     ev->direction ? "reverse" : "forward", ev->pointToPoint);
	qlog("race event: laps %d, players %d, AI opponents %d (skill %d, catch-up %d), traffic %d, drag length %d, "
	     "free run %d", ev->laps, ev->numPlayers, ev->numAI, ev->aiSkill, ev->catchUp, ev->traffic,
	     ev->dragLength, ev->freeRunOpt);
	qlog("race event: +0x20 %d, start positions %d / %d, +0x4c %d; AddAIOpponentCars %s, AddTrafficCars %s",
	     ev->field18, ev->playerStart, ev->player2Start, ev->field44, ev->addAI ? "yes" : "no",
	     ev->addTraffic ? "yes" : "no");
	qlog("race event: player car %s (handle 0x%08lx), %s transmission, driving style %d, camera POV %d",
	     ev->carName ? ev->carName : "none", (unsigned long)ev->carHandle, ev->transmission ? "manual" : "automatic",
	     ev->drivingStyle, ev->cameraPov);
}

bool start_quick_race(const char* gameDir, const QrRaceEvent* ev, const CarBuild* const cars[]) {
	qr_log_event(ev);
	for (int k = 0; k < ev->numOpponents; k++) {
		const QrOpponent* o = &ev->opponents[k];
		qlog("AddAIOpponentCars: driver %d %s, skill %d, start %d, %s (perf %.1f, class %d), paint %s", o->number,
		     o->name, o->skill, k + 1 < ev->numDrivers ? ev->driverStart[k + 1] : o->start, o->car, o->perf,
		     o->carClass, o->parts[0x1e] ? cp_name(o->parts[0x1e]) : "none");
	}
	if (!racescene_load(gameDir, ev, cars)) {
		qlog("race load: the world did not load -- no race");
		return false;
	}
	for (int k = 0; k < ev->numTraffic; k++)
		qlog("AddTrafficCars: driver %d, %s, skin %d, paint %s -- not placed or driven yet (TrafficTeleporter)",
		     ev->trafficCars[k].number, ev->trafficCars[k].car, ev->trafficCars[k].skin,
		     ev->trafficCars[k].parts[0x1e] ? cp_name(ev->trafficCars[k].parts[0x1e]) : "none");
	return true;
}
