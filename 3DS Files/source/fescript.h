/* NFSUG-3DS fescript.h -- new for UG1 (TASKS.md #43): FEng scripts and message responses.
 *
 * Plays a package's object scripts the way the retail FEng does (UG1 Speed.elf):
 *   FEPackage::UpdateObject (0x8010f974)       -- each object's current script advances by the
 *                                                frame time; at its end it chains, loops,
 *                                                ping-pongs or holds;
 *   FEPackage::UpdateObjectTracks (0x8010fde0) -- the script's tracks set the object's data:
 *                                                the Color track, and (FEKeyInterp 0x8010a768,
 *                                                FEInterpLinear 0x8010a894) the pivot,
 *                                                position, rotation and size tracks;
 *   FEPackage::IssueScriptMessages (0x8010f704) -- the script's events as its time passes them;
 *   FEngine::ProcessMessageQueue (0x800fde2c), ProcessObjectMessage (0x800fe2e8),
 *   ProcessResponses (0x800fe3e0)              -- MsgR responses to object messages;
 *   FEPackage::SetCurrentButton (0x80110014)   -- the highlight/unhighlight messages.
 * Messages for the screen's own code (target -1 / -5, response types 2 and 3) are queued for
 * the caller (fes_pop_game_message), which stands in for the screen's NotificationMessage.
 */
#pragma once
#include <3ds.h>
#include "fng.h"

#define FES_MSG_HIGHLIGHT   0xABC08912u // SetCurrentButton: to the new button
#define FES_MSG_UNHIGHLIGHT 0x55D1E635u // SetCurrentButton: to the old one

// FEObjData past its FEColor, by LongOffset (dwords): pivot 4-6, position 7-9, rotation
// quaternion 10-13 (x, y, z, w), size 14-16.
#define FES_DATA 17
#define FES_PIVOT 4
#define FES_POS   7
#define FES_ROT   10
#define FES_SIZE  14

typedef struct {
	int script;      // index into FngScreen.scripts, or -1
	s32 time;        // FEScript+0x10
	s32 color[4];    // FEObjData's FEColor, B,G,R,A
	float data[FES_DATA]; // the rest of FEObjData (FES_*), from SA, then as the tracks set it
} FesObject;

typedef struct {
	u32 msg;
	int target;      // widget index
} FesQueued;

// The objects' queue holds a broadcast to every object of a package (FNG_MAX_WIDGETS) and the
// messages their responses queue; PC_customize_graphics.fng's 0x033C9547 at 500 ms reaches 73
// labels, and a 64-entry queue dropped the last rows' fade-in (Animated Texture, Particle System,
// Motion Blur stayed hidden until highlighted; hardware test 2026-11-26).
#define FES_QUEUE (2 * FNG_MAX_WIDGETS)
#define FES_GAME_QUEUE 64

typedef struct {
	const FngScreen* screen;
	FesObject obj[FNG_MAX_WIDGETS];
	FesQueued queue[FES_QUEUE];
	int queueCount;
	FesQueued game[FES_GAME_QUEUE]; // msg + sender widget (-1 none)
	int gameCount;
	int button;      // FEPackage+0x8c, the current button, or -1
} FeScripts;

// Every object starts in its INIT script (else its first) at time 0, with its SA colour.
void fes_start(FeScripts* f, const FngScreen* s);
// One FEng tick of `ms` milliseconds: UpdateObject on every object, then the message queue.
void fes_update(FeScripts* f, s32 ms);
// FEObject::SetScript (0x8010ef58) by script id; `force` restarts a script already running.
// False when the object has no such script.
bool fes_set_script(FeScripts* f, int obj, u32 hash, bool force);
// FEPackage::SetCurrentButton: unhighlight to the old button, highlight to the new, each also
// to the screen's code.
void fes_set_current_button(FeScripts* f, int obj);
// FEngine+4, the pad input switch: FEngine::Update (Speed.elf 0x800fc200) runs
// ProcessPadsForPackage only while it is set; ProcessMessageQueue (0x800fe0dc) clears it on
// 0x5D4CE32D and sets it on 0x59BED120 (script events to target -6). One for the whole front
// end, as FEngine's is; set at start (FEngine ctor 0x800fb7e4).
bool fes_pad_input(void);
// Takes the oldest message meant for the screen's code. False when there is none.
bool fes_pop_game_message(FeScripts* f, u32* msg, int* sender);
// The object's current FEObjData words past the colour (FES_*).
static inline const float* fes_data(const FeScripts* f, int obj) { return f->obj[obj].data; }
// The object's current colour, B,G,R,A clamped to 0..255.
void fes_color(const FeScripts* f, int obj, u8 out[4]);
