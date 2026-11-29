// lanrace -- a race over the local wireless link: the racers' cars, the start
// and each car's state as it races (NFSU2-3DS TASKS #321c; NFSUG-3DS #96c).
//
// UG1's online race (the PC's, over EA's servers) is gone with its servers;
// the port races the consoles of a room (lanlobby.c) the NFSU2-3DS way: state
// sync, not lockstep (a streaming world with the race's own frame timing
// cannot be kept bit-equal on two consoles). Each console drives its own car,
// as in a Quick Race, and sends that car's state every frame. The others'
// cars take the grid's other places. Each is a puppet: carsim drives it on
// its owner's inputs between states, and every state that comes in pulls it
// back onto its owner's pose (racescene.c).
//
// After lanlobby's GO (LAN_EV_GO), a racer's console sends the server its
// car: its FECarConfig (0x348 bytes, the profile's), from which the others
// build and dress it. Once every racer's car is in, the server sends every
// racer the table, in grid order, and each console loads the race
// (LANRACE_EV_CARS). With its race loaded and on the grid, a console says
// so. Once every racer has, the server starts the countdown on all of them
// (LANRACE_EV_START). From then on each state goes to the server,
// unreliable, and the server sends it on to the other racers. Finishes and
// leavers go reliably the same way.
//
// The server is the room's host. Any console in the room creates games, so
// the server need not race: it relays a race it is not in from its room
// screens as well as from its own race (lanrace_frame from both). One race
// runs at a time; lanlobby refuses another game's start while one does
// (lanlobby_set_racing).
//
// A racer lost (its link gone, or the server's patience out while the cars
// or the loads are waited for) leaves the race: the server tells the
// others (LANRACE_EV_LEFT) and its car goes.
//
// No <3ds.h>: the link comes in through LanRaceNet, which main.c fills
// from lannet.c, and the messages through lanlobby's "other" hook, so the
// host check (tools/lanrace_check.py) runs four consoles in one process.

#ifndef LANRACE_H
#define LANRACE_H

#include <stddef.h>
#include <stdint.h>

#include "lanlobby.h"

#define LANRACE_CFG_SIZE     0x348    // carparts.h's CP_CONFIG_SIZE (FECarConfig)
#define LANRACE_CAR_WIRE_MAX (LANRACE_CFG_SIZE + LAN_NAME_MAX)
#define LANRACE_TABLE_MAX    (1 + LAN_CONSOLES + LAN_CONSOLES * (2 + LANRACE_CAR_WIRE_MAX))
#define LANRACE_PATIENCE_MS  60000    // cars and loads waited for at most
#define LANRACE_STATE_WIRE   80
#define LANRACE_EVENTS       16

// Message types: 0x30.. are the race's (lanlobby passes them on).
enum {
    LANRACE_MSG_LOADED = 0x32,  // a racer: its race loaded, on the grid
    LANRACE_MSG_CAR    = 0x33,  // a racer: a piece of its car
    LANRACE_MSG_CARS   = 0x34,  // the server: a piece of the cars' table
    LANRACE_MSG_START  = 0x35,  // the server: the countdown, on every racer
    LANRACE_MSG_STATE  = 0x36,  // unreliable: a car's state, its console's
    LANRACE_MSG_FINISH = 0x37,  // a car finished: console, ms since START, score
    LANRACE_MSG_LEFT   = 0x38,  // a racer left the race: console
};

// What a racer races, for the others to build and dress: its FECarConfig
// (cp_resolve_config's input: the car, its parts, its paint and vinyls, its
// performance upgrades at +0x2e0) and its driver's name.
typedef struct LanRaceCar {
    uint8_t cfg[LANRACE_CFG_SIZE];
    char    name[LAN_NAME_MAX];
} LanRaceCar;

// A car's state as its console last sent it.
#define LANRACE_ST_EBRAKE    0x01
#define LANRACE_ST_NITROUS   0x02
#define LANRACE_ST_BLINKING  0x04   // fresh off a reset: no contact
#define LANRACE_ST_FINISHED  0x08
#define LANRACE_ST_MANUAL    0x10
typedef struct LanRaceState {
    uint16_t seq;           // the sender's frames since START
    uint32_t ms;            // the sender's ms since START
    float    pos[3];        // the rigid body's (CarSim pos, the CG)
    float    fwd[3], up[3]; // its rows 0 and 2
    float    vel[3], w[3];  // world m/s, rad/s
    int16_t  steer;         // the pad's steer, -32767..32767 (left +)
    uint8_t  thr, brake;    // the pad's, 0..255
    uint8_t  flags;         // LANRACE_ST_*
    int8_t   gear;          // carsim_gear: 0 R, 1 N, 2 first ..
    uint16_t rpm;
    uint8_t  lap;           // laps done
    uint8_t  pad_;
    uint32_t score;         // a drift race's points so far
} LanRaceState;

typedef struct LanRaceNet {
    void *ctx;
    // To a console (the server's own id 0 for a client); 1 when queued, 0
    // when the window is full or there is no such console.
    int  (*send)(void *ctx, int console, uint8_t type, const void *data,
                 size_t n, int reliable);
    int  (*alive)(void *ctx, int console);
} LanRaceNet;

typedef enum LanRaceStage {
    LANRACE_OFF = 0,
    LANRACE_CARS,           // the cars being gathered (the server) or the
                            // table waited for (a racer)
    LANRACE_LOADING,        // the table in: this console loads the race
    LANRACE_HOLD,           // loaded and on the grid, START waited for
    LANRACE_RACING,
} LanRaceStage;

typedef enum LanRaceEvKind {
    LANRACE_EV_NONE = 0,
    LANRACE_EV_CARS,        // the table is in: load the race
    LANRACE_EV_START,       // the countdown
    LANRACE_EV_FINISH,      // `console` finished, finishMs[console]
    LANRACE_EV_LEFT,        // `console` left the race
    LANRACE_EV_ABORT,       // no race: too few racers left before START
} LanRaceEvKind;

typedef struct LanRaceEvent {
    LanRaceEvKind kind;
    uint8_t       console;
} LanRaceEvent;

typedef struct LanRaceOut {     // a reliable message in pieces, under way
    uint8_t  type;
    uint16_t off, n;
    const uint8_t *d;
} LanRaceOut;

typedef struct LanRace {
    const LanRaceNet *net;
    LanLogFn      log;
    LanRaceStage  stage;
    int           server;           // this console is the LAN server
    int           self;             // this console's id
    int           racing;           // this console races
    uint32_t      now, since;       // ms; `since` the stage's start
    int           racers;
    uint8_t       console[LAN_CONSOLES];   // grid order
    uint8_t       in;               // the racers still in, a bit per console

    LanRaceCar    car[LAN_CONSOLES];      // by console id
    uint8_t       carIn;                  // a bit per console
    // The server's: each racer's car as it came; this console's own.
    uint8_t       carWire[LAN_CONSOLES][LANRACE_CAR_WIRE_MAX];
    uint16_t      carWireLen[LAN_CONSOLES];
    uint16_t      carWireGot[LAN_CONSOLES];
    // The table: the server's, built; a racer's, as it comes.
    uint8_t       table[LANRACE_TABLE_MAX];
    uint16_t      tableLen, tableGot;
    LanRaceOut    out[LAN_CONSOLES];      // by console id
    uint8_t       loaded;                 // the server's: a bit per console

    LanRaceState  st[LAN_CONSOLES];       // the cars' last, by console
    uint8_t       stIn;                   // a bit per console: one came
    uint32_t      stAt[LAN_CONSOLES];     // when, ms
    uint32_t      finishMs[LAN_CONSOLES];
    uint32_t      finishScore[LAN_CONSOLES];
    uint8_t       finished;               // a bit per console

    LanRaceEvent  ev[LANRACE_EVENTS];
    int           evHead, evCount;
} LanRace;

void lanrace_init(LanRace *R, const LanRaceNet *net, LanLogFn log);

// lanlobby's GO on this console: `self` its id, `server` whether it is the
// LAN server, `car` its own car when it races (NULL when this console is
// not in the game).
void lanrace_begin(LanRace *R, const LanGo *go, int self, int server,
                   const LanRaceCar *car, uint32_t nowMs);
// lanlobby's "other" hook: a race message from `console`.
void lanrace_message(LanRace *R, int console, uint8_t type,
                     const uint8_t *d, size_t n);
// Once a frame, from the room screens and the race: pieces out, the waits.
void lanrace_frame(LanRace *R, uint32_t nowMs);

// This console's race is loaded and its cars on the grid.
void lanrace_loaded(LanRace *R);
// This console's car this frame, once racing.
void lanrace_put_state(LanRace *R, const LanRaceState *s);
// This console's car finished, `ms` after START (`score` a drift race's).
void lanrace_finished(LanRace *R, uint32_t ms, uint32_t score);
// This console leaves the race (quit, or back to the room).
void lanrace_leave(LanRace *R);

int  lanrace_event(LanRace *R, LanRaceEvent *out);
// A racer's place on the grid (0 pole), -1 not racing.
int  lanrace_grid(const LanRace *R, int console);

void lanrace_encode_car(const LanRaceCar *c, uint8_t *b, uint16_t *n);
int  lanrace_decode_car(LanRaceCar *c, const uint8_t *b, uint16_t n);
void lanrace_encode_state(const LanRaceState *s, int console, uint8_t *b);
int  lanrace_decode_state(LanRaceState *s, int *console, const uint8_t *b,
                          size_t n);

#endif
