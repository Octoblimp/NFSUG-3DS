/* NFSUG-3DS fescript.c -- new for UG1 (TASKS.md #43): FEng scripts and message responses.
 * See fescript.h for the retail functions (UG1 Speed.elf) each part follows. */
#include "fescript.h"
#include <stdio.h>
#include <string.h>
#include "dbglog.h"

#define FES_SCRIPT_INIT 0x001744B3u // FEHashUpper("INIT")
#define FES_MSG_SET_BUTTON 0x1B3909AAu // an event with this message makes its target the current button

// FEObject::FindScript (0x8010e424): the object's script with this id (FEScript+0x30).
static int find_script(const FngScreen* s, int obj, u32 hash) {
	const FngWidget* w = &s->widgets[obj];
	for (int k = 0; k < w->scriptCount; k++)
		if (s->scripts[w->firstScript + k].hash == hash)
			return w->firstScript + k;
	return -1;
}

// FEPackage::FindObjectByGUID.
static int find_guid(const FngScreen* s, u32 guid) {
	for (int i = 0; i < s->widgetCount; i++)
		if (s->widgets[i].hasGuid && s->widgets[i].guid == guid)
			return i;
	return -1;
}

static void queue_object(FeScripts* f, u32 msg, int target) {
	if (target < 0)
		return;
	if (f->queueCount >= FES_QUEUE) {
		static int s_full;
		if (!s_full++)
			dbglog_line("fescript: ", "the message queue is full -- a message was dropped");
		return;
	}
	f->queue[f->queueCount].msg = msg;
	f->queue[f->queueCount].target = target;
	f->queueCount++;
}

#define FES_MSG_PADS_OFF 0x5D4CE32Du
#define FES_MSG_PADS_ON  0x59BED120u
static bool s_padInput = true;
bool fes_pad_input(void) { return s_padInput; }

static void queue_game(FeScripts* f, u32 msg, int sender) {
	if (f->gameCount >= FES_GAME_QUEUE)
		return;
	f->game[f->gameCount].msg = msg;
	f->game[f->gameCount].target = sender;
	f->gameCount++;
}

// A message for every object that answers it: ProcessMessageQueue's target-0 arm walks
// GetMessageTargets, the package's list of the objects with a response to the message
// (PORT: found from the MsgR tables rather than the package's Targ chunk).
static void queue_broadcast(FeScripts* f, u32 msg) {
	const FngScreen* s = f->screen;
	for (int i = 0; i < s->widgetCount; i++) {
		const FngWidget* w = &s->widgets[i];
		for (int k = 0; k < w->msgCount; k++)
			if (s->msgResps[w->firstMsg + k].msg == msg) {
				queue_object(f, msg, i);
				break;
			}
	}
}

// QueueMessage's targets as IssueScriptMessages and ProcessResponses use them: -1 and -5 go
// to the screen's code; -4 to the objects in this package that answer it; any other value is
// an object GUID.
static void send_to(FeScripts* f, u32 msg, int sender, u32 target) {
	if (target == 0xFFFFFFFFu || target == 0xFFFFFFFBu)
		queue_game(f, msg, sender);
	else if (target == 0xFFFFFFFCu)
		queue_broadcast(f, msg);
	else if (target == 0xFFFFFFFAu) { // FEngine itself: the pad input switch
		if (msg == FES_MSG_PADS_OFF || msg == FES_MSG_PADS_ON) {
			s_padInput = msg == FES_MSG_PADS_ON;
			dbglog_line("fescript: ", s_padInput ? "pad input on (0x59BED120)" : "pad input off (0x5D4CE32D)");
		}
	}
	else
		queue_object(f, msg, find_guid(f->screen, target));
}

static void apply_tracks(FeScripts* f, int obj, int script, s32 t) {
	const FngScript* sc = &f->screen->scripts[script];
	if (sc->flags == 2 || (sc->flags & 3) == 2) {
		if (t > (s32)sc->len)
			t = 2 * (s32)sc->len - t;
	}
	fng_script_color(f->screen, sc, t, f->obj[obj].color);
	for (int k = 0; k < sc->trackCount; k++) {
		const FngTrack* tr = &f->screen->tracks[sc->firstTrack + k];
		float v[4];
		fng_track_value(f->screen, tr, t, v);
		for (int c = 0; c < tr->n && tr->offset + c < FES_DATA; c++)
			f->obj[obj].data[tr->offset + c] = v[c];
	}
}

// IssueScriptMessages (0x8010f704): the events with start <= time < end; an end at the
// script's length also takes the events at the length.
static void issue_events(FeScripts* f, int obj, int script, s32 start, s32 end) {
	const FngScreen* s = f->screen;
	const FngScript* sc = &s->scripts[script];
	if (!sc->eventCount || start > end)
		return;
	if (end == (s32)sc->len)
		end++;
	for (int k = 0; k < sc->eventCount; k++) {
		const FngEvent* e = &s->events[sc->firstEvent + k];
		if (e->t < start || e->t >= end)
			continue;
		if (e->msg == FES_MSG_SET_BUTTON) {
			char b[96];
			snprintf(b, sizeof b, "SetCurrentButton event: object %d script 0x%08lx t %ld -> 0x%08lx", obj,
			         (unsigned long)sc->hash, (long)e->t, (unsigned long)e->target);
			dbglog_line("fescript: ", b);
			fes_set_current_button(f, e->target ? find_guid(s, e->target) : -1);
			continue;
		}
		if (e->target == 0)
			queue_broadcast(f, e->msg);
		else
			send_to(f, e->msg, obj, e->target);
	}
}

static void set_script(FeScripts* f, int obj, int script) {
	f->obj[obj].script = script;
	f->obj[obj].time = 0;
}

// FEPackage::UpdateObject (0x8010f974) for one object.
static void update_object(FeScripts* f, int obj, s32 ms) {
	FesObject* o = &f->obj[obj];
	if (o->script < 0)
		return;
	const FngScreen* s = f->screen;
	const FngScript* sc = &s->scripts[o->script];
	const s32 len = (s32)sc->len, old = o->time;
	s32 t = old + ms;
	if (t < 0)
		t = 0;
	o->time = t;
	if (t < len) {
		issue_events(f, obj, o->script, old, t);
		apply_tracks(f, obj, o->script, t);
		return;
	}
	const int chain = sc->chain ? find_script(s, obj, sc->chain) : -1;
	if (chain >= 0) {
		// The ending script's tracks at its end, then the chain from the time left over.
		apply_tracks(f, obj, o->script, t);
		const s32 over = t - len;
		issue_events(f, obj, o->script, old, len);
		set_script(f, obj, chain);
		o->time = over;
		issue_events(f, obj, chain, 0, over);
		apply_tracks(f, obj, chain, over);
		return;
	}
	switch (sc->flags & 3) {
	case 1: // loop
		if (len < 1) {
			o->time = 0;
		} else {
			issue_events(f, obj, o->script, old, len);
			o->time = t % len;
			issue_events(f, obj, o->script, 0, o->time);
		}
		break;
	case 0: // play once, then hold at length + 1
		if (old != len + 1)
			issue_events(f, obj, o->script, old, len);
		o->time = len + 1;
		break;
	case 2: // ping-pong
		o->time = len < 1 ? 0 : t % (2 * len);
		break;
	default:
		break;
	}
	apply_tracks(f, obj, o->script, o->time);
}

// FindConditionBranchTarget (0x8010db54): from the condition at `u`, the matching else
// (0x500) or end (0x501), nested conditions (0x300 / 0x301) skipped.
static int branch_target(const FngResponse* r, int count, int u) {
	if (u == count - 1)
		return count;
	int depth = 1;
	do {
		u++;
		if (u >= count)
			break;
		const u32 t = r[u].type;
		if (t == 0x500) {
			if (depth == 1)
				depth = 0;
		} else if (t == 0x300 || t == 0x301) {
			depth++;
		} else if (t == 0x501) {
			depth--;
		}
	} while (depth != 0);
	return u;
}

// FEngine::ProcessResponses (0x800fe3e0), the response types these packages use. The ones
// that change packages or buttons (0x100-0x2c2) belong to the screen's code in the port: the PC
// packages use 0x100 SetCurrentButton (Keyboard, MU_PaintScreen, MU_UG_MagazineScreen, the
// PC_*_config screens, the online ones), 0x102 / 0x103 (online only) and 0x200
// QueuePackageSwitch (MU_QuickRaceLapPopup, MU_QuickRaceMod), each done by that screen's code.
static void process_responses(FeScripts* f, int obj, const FngMsgResp* m) {
	const FngScreen* s = f->screen;
	const FngResponse* r = &s->responses[m->first];
	const int count = m->count;
	for (int u = 0; u < count; u++) {
		const u32 cur = f->obj[obj].script >= 0 ? s->scripts[f->obj[obj].script].hash : 0;
		switch (r[u].type) {
		case 0: { // run one of the object's scripts from its start
			const int k = find_script(s, obj, r[u].param);
			if (k >= 0)
				set_script(f, obj, k);
			break;
		}
		case 1: // a message to another object (or -1 / -4)
			send_to(f, r[u].param, obj, r[u].target);
			break;
		case 2: // a message to the screen's code (QueueMessage target -1)
		case 3: // ditto, target -5
			queue_game(f, r[u].param, obj);
			break;
		case 0x300: // if the current script is `param`
			if (cur != r[u].param)
				u = branch_target(r, count, u);
			break;
		case 0x301: // if the current script is not `param`
			if (cur == r[u].param)
				u = branch_target(r, count, u);
			break;
		case 0x500: // else: the if-part ran, skip to the end
			u = branch_target(r, count, u);
			break;
		case 0x501: // end
			break;
		default: {
			char b[96];
			snprintf(b, sizeof(b), "FEng: response type 0x%lx (message 0x%08lX) -- the screen's code",
				(unsigned long)r[u].type, (unsigned long)m->msg);
			dbglog_line("", b);
			break;
		}
		}
	}
}

// FEngine::ProcessObjectMessage (0x800fe2e8): the object's response to the message, if any.
static void object_message(FeScripts* f, int obj, u32 msg) {
	const FngScreen* s = f->screen;
	const FngWidget* w = &s->widgets[obj];
	for (int k = 0; k < w->msgCount; k++) {
		const FngMsgResp* m = &s->msgResps[w->firstMsg + k];
		if (m->msg == msg) {
			process_responses(f, obj, m);
			return;
		}
	}
}

void fes_start(FeScripts* f, const FngScreen* s) {
	memset(f, 0, sizeof(*f));
	f->screen = s;
	f->button = -1;
	for (int i = 0; i < s->widgetCount; i++) {
		const FngWidget* w = &s->widgets[i];
		FesObject* o = &f->obj[i];
		o->color[0] = w->hasColor ? w->colorB : 255;
		o->color[1] = w->hasColor ? w->colorG : 255;
		o->color[2] = w->hasColor ? w->colorR : 255;
		o->color[3] = w->hasColor ? w->colorA : 255;
		o->data[FES_POS + 0] = w->posX;
		o->data[FES_POS + 1] = w->posY;
		o->data[FES_POS + 2] = w->posDepth;
		for (int c = 0; c < 3; c++)
			o->data[FES_PIVOT + c] = w->pivot[c];
		o->data[FES_ROT + 3] = 1.0f;
		if (w->hasRot)
			for (int c = 0; c < 4; c++)
				o->data[FES_ROT + c] = w->rotQ[c];
		o->data[FES_SIZE + 0] = w->hasSize ? w->sizeW : 1.0f;
		o->data[FES_SIZE + 1] = w->hasSize ? w->sizeH : 1.0f;
		o->data[FES_SIZE + 2] = 1.0f;
		o->script = find_script(s, i, FES_SCRIPT_INIT);
		if (o->script < 0 && w->scriptCount)
			o->script = w->firstScript;
		o->time = 0;
		if (o->script >= 0)
			apply_tracks(f, i, o->script, 0);
	}
}

// FEngine::ProcessMessageQueue (0x800fde2c): until the queue is empty, including the messages
// the responses queue on the way (bounded, in case a package's responses ping-pong).
static void process_queue(FeScripts* f) {
	// The queue is read from a head index and compacted once at the end (a broadcast fills
	// hundreds of entries; shifting the array per message was quadratic).
	int head = 0;
	for (int guard = 0; head < f->queueCount && guard < 4 * FES_QUEUE; guard++) {
		const FesQueued q = f->queue[head++];
		object_message(f, q.target, q.msg);
		if (head == f->queueCount) {
			head = 0;
			f->queueCount = 0;
		}
	}
	if (head > 0) {
		memmove(&f->queue[0], &f->queue[head], (size_t)(f->queueCount - head) * sizeof(f->queue[0]));
		f->queueCount -= head;
	}
}

void fes_update(FeScripts* f, s32 ms) {
	if (!f->screen)
		return;
	process_queue(f);
	for (int i = 0; i < f->screen->widgetCount; i++)
		update_object(f, i, ms);
	process_queue(f);
}

bool fes_set_script(FeScripts* f, int obj, u32 hash, bool force) {
	if (!f->screen || obj < 0 || obj >= f->screen->widgetCount)
		return false;
	const int k = find_script(f->screen, obj, hash);
	if (k < 0)
		return false;
	if (force || f->obj[obj].script != k) {
		set_script(f, obj, k);
		apply_tracks(f, obj, k, 0);
	}
	return true;
}

void fes_set_current_button(FeScripts* f, int obj) {
	const int old = f->button;
	if (old >= 0) {
		queue_object(f, FES_MSG_UNHIGHLIGHT, old);
		queue_game(f, FES_MSG_UNHIGHLIGHT, old);
	}
	if (obj >= 0) {
		queue_object(f, FES_MSG_HIGHLIGHT, obj);
		queue_game(f, FES_MSG_HIGHLIGHT, obj);
	}
	f->button = obj;
	process_queue(f);
}

bool fes_pop_game_message(FeScripts* f, u32* msg, int* sender) {
	if (f->gameCount == 0)
		return false;
	*msg = f->game[0].msg;
	*sender = f->game[0].target;
	memmove(&f->game[0], &f->game[1], (size_t)(f->gameCount - 1) * sizeof(f->game[0]));
	f->gameCount--;
	return true;
}

void fes_color(const FeScripts* f, int obj, u8 out[4]) {
	for (int c = 0; c < 4; c++) {
		const s32 v = f->obj[obj].color[c];
		out[c] = (u8)(v < 0 ? 0 : v > 255 ? 255 : v);
	}
}
