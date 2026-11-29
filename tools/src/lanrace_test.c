// Builds "3DS Files/source/lanrace.c" and runs up to four consoles of it in
// one process over a fake star (NFSU2-3DS TASKS #321c's, NFSUG-3DS #96c): the server, console 0, and
// its clients, each link a FIFO of reliable messages with a window (as
// wlproto's) and a lossy channel for the unreliable ones. Each scenario
// begins a race (lanlobby's GO), lets each racer load after its own time,
// runs the race with every racer sending its state each frame, and checks:
//
//   - every racer gets the cars' table once, every racer's car in it as it
//     sent it, and in grid order;
//   - START reaches every racer still in, never before the last one in has
//     loaded;
//   - each racer hears every other racer's states, as they were sent, the
//     server racing or not;
//   - finishes reach every racer still in, with their time and score;
//   - a racer lost, or late with its car or its load past the patience,
//     leaves the race on every console; fewer than two before START is no
//     race (LANRACE_EV_ABORT); a racer's own leave is told to the rest;
//   - nothing goes over a link that is down, and no message is longer than
//     WL_MSG_MAX;
//
// Prints "faults N" at the end; tools/lanrace_check.py runs it.

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lanrace.h"

#define MAXC   LAN_CONSOLES
#define STEP   16          // ms a frame
#define QMAX   4096

static int g_faults, g_verbose;
static const char *g_scen;

static void fault(const char *fmt, ...)
{
    va_list ap;
    printf("  FAULT [%s] ", g_scen);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    g_faults++;
}

typedef struct Msg {
    int      from, to, reliable;
    uint32_t at;           // delivered from this time on
    uint8_t  type;
    uint16_t n;
    uint8_t  d[WL_MSG_MAX];
} Msg;

static Msg      g_q[QMAX];
static int      g_qn;
static uint32_t g_now;
static int      g_up[MAXC];        // client c's link to the server
static int      g_window = 8;       // reliable in flight on a link, at most
static int      g_lossPct;
static int      g_latency = STEP;
static uint32_t g_rng = 1;

static uint32_t lcg(void)
{
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng >> 8;
}

typedef struct Con {
    LanRace      R;
    LanRaceNet   net;
    int          id;
    int          racing;
    LanRaceCar   car;
    // what it saw
    int          cars, starts, aborts;
    uint32_t     startAt;
    uint8_t      leftSeen, finSeen;
    uint32_t     finMs[MAXC], finScore[MAXC];
    int          loadAt;           // ms after its table that it loads, -1 never
    uint32_t     tableAt;
    int          loadedSaid;
    uint16_t     lastSeq[MAXC];
    int          stSeen[MAXC];
    int          finishAfter;      // frames racing before it finishes, 0 never
    int          leaveAfter;       // frames racing before it leaves, 0 never
    int          racedFrames;
    int          gone;             // left, or lost
    int          injected;         // the scenario's stray messages, a bit each
} Con;

static Con C[MAXC];
static int g_cons;

static int in_flight(int from, int to)
{
    int i, n = 0;
    for (i = 0; i < g_qn; i++)
        if (g_q[i].reliable && g_q[i].from == from && g_q[i].to == to) n++;
    return n;
}

static int link_up(int a, int b)
{
    const int client = a == 0 ? b : a;
    return client > 0 && client < g_cons && g_up[client];
}

static int fake_send(void *ctx, int console, uint8_t type, const void *data,
                     size_t n, int reliable)
{
    const int from = *(int *)ctx;
    Msg      *m;

    if (from != 0 && console != 0) {
        fault("console %d sends to console %d, not the server", from, console);
        return 0;
    }
    if (console < 0 || console >= g_cons || console == from) {
        fault("console %d sends to no console %d", from, console);
        return 0;
    }
    if (n > WL_MSG_MAX) {
        fault("console %d sends %u bytes", from, (unsigned)n);
        return 0;
    }
    if (from == 0 && n >= 1 && ((const uint8_t *)data)[0] == console &&
        (type == LANRACE_MSG_STATE || type == LANRACE_MSG_FINISH))
        fault("the server sends console %d its own message 0x%02x back", console, type);
    if (!link_up(from, console)) return 0;
    if (reliable && in_flight(from, console) >= g_window) return 0;
    if (g_qn == QMAX) { fault("queue full"); return 0; }
    if (!reliable && (int)(lcg() % 100) < g_lossPct) return 1;
    m = &g_q[g_qn++];
    m->from = from; m->to = console; m->reliable = reliable;
    m->at = g_now + (uint32_t)g_latency;
    m->type = type; m->n = (uint16_t)n;
    memcpy(m->d, data, n);
    return 1;
}

static int fake_alive(void *ctx, int console)
{
    const int from = *(int *)ctx;
    return link_up(from, console);
}

static void logline(const char *line)
{
    if (g_verbose) printf("    %s\n", line);
}

static void deliver(void)
{
    int i, k = 0;
    Msg m;

    for (i = 0; i < g_qn; i++) {
        m = g_q[i];
        if (m.at > g_now) { g_q[k++] = m; continue; }
        if (!link_up(m.from, m.to)) continue;      // lost with the link
        if (!C[m.to].gone || m.to == 0)
            lanrace_message(&C[m.to].R, m.from, m.type, m.d, m.n);
    }
    g_qn = k;
}

static void make_car(LanRaceCar *c, int id)
{
    int k;
    memset(c, 0, sizeof *c);
    for (k = 0; k < LANRACE_CFG_SIZE; k++)
        c->cfg[k] = (uint8_t)(k * 13 + id * 101 + (k >> 8));
    snprintf(c->name, sizeof c->name, "RACER%d", id);
}

static void make_state(LanRaceState *s, int id, uint16_t seq)
{
    int k;
    memset(s, 0, sizeof *s);
    s->seq = seq;
    s->ms  = (uint32_t)seq * STEP;
    for (k = 0; k < 3; k++) {
        s->pos[k] = (float)(id * 100 + seq) + 0.25f * (float)k;
        s->fwd[k] = (float)k; s->up[k] = (float)(2 - k);
        s->vel[k] = (float)seq * 0.5f; s->w[k] = -(float)k;
    }
    s->steer = (int16_t)(seq * 31u + (unsigned)id * 977u);
    s->thr = (uint8_t)seq; s->brake = (uint8_t)(255 - seq);
    s->flags = (uint8_t)(seq & 0x0f);
    s->gear = (int8_t)(seq % 6 - 1);
    s->rpm = (uint16_t)(1000 + seq);
    s->lap = (uint8_t)(seq / 100);
    s->score = (uint32_t)seq * 1000u + (uint32_t)id;
}

static int same_state(const LanRaceState *a, const LanRaceState *b)
{
    int k;
    for (k = 0; k < 3; k++)
        if (a->pos[k] != b->pos[k] || a->fwd[k] != b->fwd[k] ||
            a->up[k] != b->up[k] || a->vel[k] != b->vel[k] || a->w[k] != b->w[k])
            return 0;
    return a->seq == b->seq && a->ms == b->ms && a->steer == b->steer &&
           a->thr == b->thr && a->brake == b->brake && a->flags == b->flags &&
           a->gear == b->gear && a->rpm == b->rpm && a->lap == b->lap &&
           a->score == b->score;
}

typedef struct Scenario {
    const char *name;
    int         consoles;      // 2..4, console 0 the server
    int         serverRaces;
    int         racers;        // in grid order: the racing consoles
    int         loadMs[MAXC];  // ms after its table; -1 never
    int         carLate[MAXC]; // its begin this many ms late; -1 never
    int         lostAt[MAXC];  // ms its link goes; 0 never
    int         finishAfter[MAXC];
    int         leaveAfter[MAXC];
    int         cutAt[MAXC];   // ms its link goes, the console still running
    int         inject;        // stray messages into console 1 (inject())
    int         loss, window, latency;
    int         ms;            // how long it runs
    // expected
    int         expectAbort;   // the racers left get ABORT, no START
} Scenario;

static const Scenario S[] = {
    { .name = "two, the server racing", .consoles = 2, .serverRaces = 1,
      .loadMs = {300, 900}, .finishAfter = {200, 260}, .ms = 9000 },
    { .name = "three, the server not racing", .consoles = 3, .serverRaces = 0,
      .loadMs = {0, 500, 100}, .finishAfter = {0, 150, 120}, .ms = 9000 },
    { .name = "four, a lossy link, a small window", .consoles = 4,
      .serverRaces = 1, .loadMs = {100, 2000, 50, 700},
      .finishAfter = {300, 310, 320, 330}, .loss = 30, .window = 2,
      .latency = 40, .ms = 15000 },
    { .name = "four, the cars' table through a window of 1", .consoles = 4,
      .serverRaces = 1, .loadMs = {0, 300, 600, 900},
      .finishAfter = {200, 210, 220, 230}, .window = 1, .ms = 12000 },
    { .name = "four, a car never sent", .consoles = 4, .serverRaces = 1,
      .loadMs = {100, 200, 300, 400}, .carLate = {0, 0, -1, 0},
      .finishAfter = {100, 100, 0, 100}, .ms = LANRACE_PATIENCE_MS + 12000 },
    { .name = "three, a load never done", .consoles = 3, .serverRaces = 1,
      .loadMs = {100, -1, 300}, .finishAfter = {100, 0, 100},
      .ms = LANRACE_PATIENCE_MS + 12000 },
    { .name = "two, the client lost before START", .consoles = 2,
      .serverRaces = 1, .loadMs = {100, 5000}, .lostAt = {0, 2000},
      .ms = 9000, .expectAbort = 1 },
    { .name = "three, a client lost mid-race", .consoles = 3,
      .serverRaces = 1, .loadMs = {100, 200, 300}, .lostAt = {0, 4000, 0},
      .finishAfter = {400, 0, 410}, .ms = 12000 },
    { .name = "three, the racing server leaves mid-race", .consoles = 3,
      .serverRaces = 1, .loadMs = {100, 200, 300}, .leaveAfter = {60, 0, 0},
      .finishAfter = {0, 300, 320}, .ms = 12000 },
    { .name = "two, the server loading last", .consoles = 2, .serverRaces = 1,
      .loadMs = {2500, 100}, .finishAfter = {200, 210}, .ms = 9000 },
    { .name = "two, the server's link lost at the client before START", .consoles = 2,
      .serverRaces = 1, .loadMs = {100, 5000}, .cutAt = {0, 2000},
      .ms = 9000, .expectAbort = 1 },
    { .name = "three, stray messages into a racer", .consoles = 3, .serverRaces = 1,
      .loadMs = {100, 200, 3000}, .finishAfter = {200, 210, 220}, .window = 1,
      .inject = 1, .ms = 12000 },
    { .name = "two, the server not racing, one client of three leaves",
      .consoles = 4, .serverRaces = 0, .loadMs = {0, 100, 200, 300},
      .leaveAfter = {0, 0, 50, 0}, .finishAfter = {0, 200, 0, 220}, .ms = 10000 },
};

// Messages no well-behaved console sends, into console 1: a START while it
// still gathers the cars; a table piece out of order (the table's last bytes
// before the rest); a START from a console other than the server while it
// holds on the grid. Each must be dropped.
static void inject(Con *k)
{
    LanRace *R = &k->R;
    uint8_t  b[4 + 16];

    if (!(k->injected & 1) && R->stage == LANRACE_CARS) {
        k->injected |= 1;
        lanrace_message(R, 0, LANRACE_MSG_START, (const uint8_t *)"", 1);
    }
    if (!(k->injected & 2) && R->stage == LANRACE_CARS && R->tableGot > 0 &&
        R->tableLen > R->tableGot + 32) {
        const uint16_t off = (uint16_t)(R->tableLen - 16);
        k->injected |= 2;
        b[0] = (uint8_t)off; b[1] = (uint8_t)(off >> 8);
        b[2] = (uint8_t)R->tableLen; b[3] = (uint8_t)(R->tableLen >> 8);
        memset(b + 4, 0xee, 16);
        lanrace_message(R, 0, LANRACE_MSG_CARS, b, sizeof b);
    }
    if (!(k->injected & 4) && R->stage == LANRACE_HOLD) {
        k->injected |= 4;
        lanrace_message(R, 2, LANRACE_MSG_START, (const uint8_t *)"", 1);
    }
}

static void run(const Scenario *sc)
{
    LanGo go;
    int   c, i, racers = 0;
    uint8_t in = 0;

    g_scen = sc->name;
    printf("scenario %s\n", sc->name);
    memset(C, 0, sizeof C);
    g_qn = 0;
    g_now = 1000;
    g_cons = sc->consoles;
    g_lossPct = sc->loss;
    g_window = sc->window ? sc->window : 8;
    g_latency = sc->latency ? sc->latency : STEP;
    for (c = 0; c < MAXC; c++) g_up[c] = c < g_cons;

    memset(&go, 0, sizeof go);
    go.game = 1;
    go.seed = 0x1234;
    for (c = sc->serverRaces ? 0 : 1; c < g_cons; c++) {
        go.console[racers++] = (uint8_t)c;
        in |= (uint8_t)(1u << c);
    }
    go.racers = racers;

    for (c = 0; c < g_cons; c++) {
        Con *k = &C[c];
        k->id = c;
        k->net.ctx = &k->id;
        k->net.send = fake_send;
        k->net.alive = fake_alive;
        lanrace_init(&k->R, &k->net, logline);
        k->racing = (in >> c) & 1;
        make_car(&k->car, c);
        k->loadAt = sc->loadMs[c];
        k->finishAfter = sc->finishAfter[c];
        k->leaveAfter = sc->leaveAfter[c];
    }
    for (c = 0; c < g_cons; c++)
        if (sc->carLate[c] == 0)
            lanrace_begin(&C[c].R, &go, c, c == 0, C[c].racing ? &C[c].car : NULL, g_now);

    for (uint32_t t = 0; t < (uint32_t)sc->ms; t += STEP) {
        g_now += STEP;
        for (c = 1; c < g_cons; c++) {
            if (sc->lostAt[c] && t >= (uint32_t)sc->lostAt[c] && g_up[c]) {
                g_up[c] = 0;
                C[c].gone = 1;
            }
            if (sc->cutAt[c] && t >= (uint32_t)sc->cutAt[c])
                g_up[c] = 0;
        }
        if (sc->inject && g_cons > 2) inject(&C[1]);
        deliver();
        for (c = 0; c < g_cons; c++) {
            Con *k = &C[c];
            LanRaceEvent e;
            if (k->gone && c != 0) continue;
            if (sc->carLate[c] > 0 && t == (uint32_t)sc->carLate[c])
                lanrace_begin(&k->R, &go, c, c == 0, k->racing ? &k->car : NULL, g_now);
            lanrace_frame(&k->R, g_now);
            while (lanrace_event(&k->R, &e)) {
                switch (e.kind) {
                case LANRACE_EV_CARS:
                    k->cars++;
                    k->tableAt = g_now;
                    if (!k->racing) fault("console %d not racing gets the table", c);
                    for (i = 0; i < g_cons; i++) {
                        if (!((k->R.in >> i) & 1)) continue;
                        if (memcmp(&k->R.car[i], &C[i].car, sizeof C[i].car))
                            fault("console %d has console %d's car wrong", c, i);
                    }
                    for (i = 0; i < go.racers; i++)
                        if (k->R.console[i] != go.console[i] && k->R.console[i] != 0xff)
                            fault("console %d's grid %d is %d, not %d", c, i,
                                  k->R.console[i], go.console[i]);
                    break;
                case LANRACE_EV_START:
                    k->starts++;
                    k->startAt = g_now;
                    if (!k->loadedSaid) fault("console %d started unloaded", c);
                    break;
                case LANRACE_EV_FINISH:
                    k->finSeen |= (uint8_t)(1u << e.console);
                    k->finMs[e.console] = k->R.finishMs[e.console];
                    k->finScore[e.console] = k->R.finishScore[e.console];
                    break;
                case LANRACE_EV_LEFT:
                    k->leftSeen |= (uint8_t)(1u << e.console);
                    break;
                case LANRACE_EV_ABORT:
                    k->aborts++;
                    break;
                default:
                    break;
                }
            }
            if (!k->racing || k->gone) continue;
            if (k->cars && !k->loadedSaid && k->loadAt >= 0 &&
                g_now >= k->tableAt + (uint32_t)k->loadAt) {
                k->loadedSaid = 1;
                lanrace_loaded(&k->R);
            }
            if (k->loadedSaid && !k->starts && k->R.stage == LANRACE_HOLD) {
                LanRaceState s;
                make_state(&s, c, 1);
                lanrace_put_state(&k->R, &s);
                if ((k->R.stIn >> c) & 1)
                    fault("console %d put a state before START", c);
            }
            if (k->starts && k->R.stage == LANRACE_RACING) {
                LanRaceState s;
                k->racedFrames++;
                make_state(&s, c, (uint16_t)k->racedFrames);
                lanrace_put_state(&k->R, &s);
                if (k->finishAfter && k->racedFrames == k->finishAfter)
                    lanrace_finished(&k->R, (uint32_t)k->racedFrames * STEP + (uint32_t)c,
                                     7000u + (uint32_t)c);
                if (k->leaveAfter && k->racedFrames == k->leaveAfter) {
                    lanrace_leave(&k->R);
                    k->gone = 1;
                    if (c != 0) k->racing = 0;
                }
                // what it heard of the others
                for (i = 0; i < g_cons; i++) {
                    LanRaceState want;
                    if (i == c || !((k->R.stIn >> i) & 1)) continue;
                    if (k->R.st[i].seq != k->lastSeq[i]) {
                        make_state(&want, i, k->R.st[i].seq);
                        if (!same_state(&want, &k->R.st[i]))
                            fault("console %d has console %d's state %u wrong", c,
                                  i, k->R.st[i].seq);
                        if (k->R.st[i].seq < k->lastSeq[i] && sc->latency == 0)
                            fault("console %d's states from %d went back", c, i);
                        k->lastSeq[i] = k->R.st[i].seq;
                        k->stSeen[i]++;
                    }
                }
            }
        }
    }

    // The tally.
    {
        uint8_t stillIn = 0;   // racing, never lost, never late past patience
        for (c = 0; c < g_cons; c++) {
            const Con *k = &C[c];
            if (!((in >> c) & 1)) continue;
            if (sc->lostAt[c] || sc->carLate[c] < 0 || sc->loadMs[c] < 0) continue;
            stillIn |= (uint8_t)(1u << c);
            (void)k;
        }
        for (c = 0; c < g_cons; c++) {
            const Con *k = &C[c];
            const int expectIn = (stillIn >> c) & 1;
            if (!((in >> c) & 1)) {
                if (k->cars || k->starts) fault("console %d not racing raced", c);
                continue;
            }
            if (!expectIn) {
                if (sc->carLate[c] < 0 || sc->loadMs[c] < 0) {
                    if (k->starts) fault("console %d, late, still started", c);
                    if (!k->aborts && c != 0 && sc->carLate[c] >= 0)
                        fault("console %d, late, never told it is out", c);
                }
                continue;
            }
            if (sc->expectAbort) {
                if (k->aborts != 1) fault("console %d: %d aborts, not 1", c, k->aborts);
                if (k->starts) fault("console %d started an aborted race", c);
                continue;
            }
            if (k->cars != 1) fault("console %d had the table %d times", c, k->cars);
            if (k->starts != 1) fault("console %d had START %d times", c, k->starts);
            for (i = 0; i < g_cons; i++) {
                const int other = (stillIn >> i) & 1;
                const int left = sc->lostAt[i] || sc->leaveAfter[i];
                if (i == c || !((in >> i) & 1)) continue;
                if (other && !left && k->stSeen[i] < 20 && !k->leaveAfter)
                    fault("console %d heard %d states from %d", c, k->stSeen[i], i);
                if (other && sc->finishAfter[i] && !left && !k->leaveAfter) {
                    if (!((k->finSeen >> i) & 1))
                        fault("console %d never heard %d finish", c, i);
                    else if (k->finMs[i] != (uint32_t)sc->finishAfter[i] * STEP + (uint32_t)i)
                        fault("console %d has %d's finish at %lu", c, i,
                              (unsigned long)k->finMs[i]);
                    else if (k->finScore[i] != 7000u + (uint32_t)i)
                        fault("console %d has %d's score %lu", c, i,
                              (unsigned long)k->finScore[i]);
                }
                if ((left || !other) && !k->leaveAfter && !((k->leftSeen >> i) & 1))
                    fault("console %d never heard %d leave", c, i);
            }
        }
        // START never before the last one in loaded: every start at or
        // after the latest load time (each racer's table + its load).
        {
            uint32_t lastLoad = 0;
            for (c = 0; c < g_cons; c++)
                if (((stillIn >> c) & 1) && C[c].cars) {
                    const uint32_t l = C[c].tableAt + (uint32_t)C[c].loadAt;
                    if (l > lastLoad) lastLoad = l;
                }
            for (c = 0; c < g_cons; c++)
                if (C[c].starts && C[c].startAt < lastLoad)
                    fault("console %d started at %lu, before the last load at %lu",
                          c, (unsigned long)C[c].startAt, (unsigned long)lastLoad);
        }
    }
    printf("  faults so far %d\n", g_faults);
}

int main(int argc, char **argv)
{
    size_t i;
    g_verbose = argc > 1 && !strcmp(argv[1], "-v");
    // The wire both ways.
    {
        LanRaceCar a, b;
        LanRaceState s, t;
        uint8_t buf[LANRACE_CAR_WIRE_MAX], sb[LANRACE_STATE_WIRE];
        uint16_t n;
        int who;
        g_scen = "wire";
        make_car(&a, 5);
        lanrace_encode_car(&a, buf, &n);
        if (n > LANRACE_CAR_WIRE_MAX || !lanrace_decode_car(&b, buf, n) || memcmp(&a, &b, sizeof a))
            fault("a car does not come back as it went");
        memset(a.name, 'X', sizeof a.name);    // no terminator: cut to fit
        lanrace_encode_car(&a, buf, &n);
        if (n != LANRACE_CAR_WIRE_MAX || !lanrace_decode_car(&b, buf, n) ||
            memcmp(a.cfg, b.cfg, sizeof a.cfg) || b.name[LAN_NAME_MAX - 1] != 0 ||
            strlen(b.name) != LAN_NAME_MAX - 1)
            fault("a car with a full name does not come back (%u bytes)", n);
        buf[LANRACE_CFG_SIZE + LAN_NAME_MAX - 1] = 'X';   // not from encode
        if (!lanrace_decode_car(&b, buf, n) || b.name[LAN_NAME_MAX - 1] != 0)
            fault("a wire car's name without its terminator stays unterminated");
        if (lanrace_decode_car(&b, buf, (uint16_t)(n - 1)))
            fault("a car a byte short is taken");
        make_state(&s, 3, 777);
        lanrace_encode_state(&s, 3, sb);
        if (!lanrace_decode_state(&t, &who, sb, sizeof sb) || who != 3 || !same_state(&s, &t))
            fault("a state does not come back as it went");
        if (lanrace_decode_state(&t, &who, sb, sizeof sb - 1))
            fault("a state a byte short is taken");
    }
    for (i = 0; i < sizeof S / sizeof S[0]; i++) run(&S[i]);
    printf("faults %d\n", g_faults);
    return g_faults != 0;
}
