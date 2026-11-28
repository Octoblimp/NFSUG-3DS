#pragma once
// NFSUG-3DS: the remappable controls (TASKS.md #30 / #116; the user, 2026-11-28: "implement custom
// controls like you did on NFSU2-3DS"). From NFSU2-3DS source/controls.h (#447 / #527), re-cut to
// UG1's own remap screen.
//
// UG1's PC remaps its controls on PC_Keyboard_Config.fng (PCControllerConfigScreen, Speed.exe
// ctor 0x4135b0, vtable 0x6cbf14, NotificationMessage 0x414350): thirteen actions, each with two
// keys (the "<Action>_map" and "<Action>_map_2" strings; 0x414010 turns the selected string into
// the action number and the column). Selecting one waits for the next key (0x407b40); the
// default-settings button (message 0xC519BFBF) asks GenericDialog.fng {0xF581CB6D, 0x639} and
// its yes (0xEFEDCBA0, 0x414930) puts the device's defaults back; 0x414680 redraws every key.
// The action numbers (0x414010, 0x414680): 1 Throttle, 2 Brake, 3 Steer left, 4 Steer right,
// 5 E-brake, 6 Nitrous, 7 Shift up, 8 Shift down, 9 Look back, 10 Change camera, 12 Pause,
// 13 HUD, 14 Reset.
//
// PORT: the device is the 3DS's buttons. The Circle Pad always steers (as on NFSU2-3DS, it is no
// button); START is always Pause (as on every retail pad), so the Pause row only shows it. The
// other twelve actions take any of the thirteen other buttons, two each, and the defaults are
// the port's layout from before (README's Controls table): every button used once. No button
// does two things, but an action may have none (NFSU2-3DS #527, the user: "it doesn't auto-swap,
// it just removes the conflicting control instead"): binding a button takes it off whatever had
// it, which is left "Not Used".
//
// The bindings live beside the profile's saves as "<name>.controls", "Action=Button[,Button]"
// lines (the .cfg is the PC's graphics file, display.c): a profile without the file, or with one
// that names a button that is not one or one button twice, gets the defaults.
//
// The menus read the real buttons whatever the binding (NFSU2-3DS, the user 2026-11-09: the
// Controls page "only changes controls for driving etc. and nothing else").

#include <3ds.h>
#include <stdbool.h>

#define CONTROLS_BUTTONS 13  // A B X Y L R ZL ZR SELECT and the D-pad's four
#define CONTROLS_COLS 2      // "<Action>_map" and "<Action>_map_2"

typedef enum {
	CTL_THROTTLE,
	CTL_BRAKE,
	CTL_STEER_LEFT,
	CTL_STEER_RIGHT,
	CTL_EBRAKE,
	CTL_NITROUS,
	CTL_SHIFT_UP,
	CTL_SHIFT_DOWN,
	CTL_LOOK_BACK,
	CTL_CAMERA,
	CTL_HUD,
	CTL_RESET,
	CTL_ACTIONS  // the rebindable ones; Pause (START) is not one
} ControlAction;

// The KEY_ bits of both of the action's buttons (0 when it has none).
u32 controls_keys(ControlAction a);

// The button (0..CONTROLS_BUTTONS-1) on the action's column, -1 for none.
int controls_get(ControlAction a, int col);

// Puts button `b` (-1: none) on the action's column; another action or column that had it loses
// it (logged). Returns the action that lost it, -1 none.
int controls_bind(ControlAction a, int col, int b);

// The button's name ("A", "D-Pad Up", ...), and its KEY_ bit.
const char* controls_button_name(int b);
u32 controls_button_key(int b);

// The first bindable button among `keys` (in the list's order), -1 none.
int controls_button_of(u32 keys);

// The .controls file's name of an action ("Throttle", ...).
const char* controls_action_key(ControlAction a);

void controls_default(void);
bool controls_is_default(void);

// "<GameDir's profile folder>/<name>.controls" (userprofile.c's pcprof_dir). A missing or bad
// file leaves the defaults.
bool controls_load(const char* profileName);
bool controls_save(const char* profileName);

// "Throttle=A Brake=B ..." for the log.
void controls_describe(char* out, int cap);
