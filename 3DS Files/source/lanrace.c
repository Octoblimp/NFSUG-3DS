// lanrace -- a race over the link: its cars, start and states; see lanrace.h
// (NFSU2-3DS #321c's, with UG1's car and no Outrun; NFSUG-3DS #96c).

#include "lanrace.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define PIECE (WL_MSG_MAX - 4)   // a piece: its offset (2), the total (2)

static void say(LanRace *R, const char *fmt, ...)
{
    char    line[192];
    va_list ap;

    if (!R->log) return;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    R->log(line);
}

static void put16(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
}

static uint32_t get16(const uint8_t *b)
{
    return (uint32_t)b[0] | (uint32_t)b[1] << 8;
}

static uint32_t get32(const uint8_t *b)
{
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 |
           (uint32_t)b[3] << 24;
}

static void putf(uint8_t *b, float f)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    put32(b, v);
}

static float getf(const uint8_t *b)
{
    uint32_t v = get32(b);
    float    f;
    memcpy(&f, &v, 4);
    return f;
}

static int bits(uint8_t v)
{
    int n = 0;
    for (; v; v &= (uint8_t)(v - 1)) n++;
    return n;
}

static void push_event(LanRace *R, LanRaceEvKind kind, int console)
{
    LanRaceEvent *e;

    if (R->evCount == LANRACE_EVENTS) {       // the oldest goes
        R->evHead = (R->evHead + 1) % LANRACE_EVENTS;
        R->evCount--;
    }
    e = &R->ev[(R->evHead + R->evCount) % LANRACE_EVENTS];
    e->kind    = kind;
    e->console = (uint8_t)console;
    R->evCount++;
}

// ------------------------------------------------------------ the wire

void lanrace_encode_car(const LanRaceCar *c, uint8_t *b, uint16_t *n)
{
    memcpy(b, c->cfg, LANRACE_CFG_SIZE);
    memcpy(b + LANRACE_CFG_SIZE, c->name, LAN_NAME_MAX);
    b[LANRACE_CFG_SIZE + LAN_NAME_MAX - 1] = 0;
    *n = (uint16_t)LANRACE_CAR_WIRE_MAX;
}

int lanrace_decode_car(LanRaceCar *c, const uint8_t *b, uint16_t n)
{
    if (n != LANRACE_CAR_WIRE_MAX) return 0;
    memcpy(c->cfg, b, LANRACE_CFG_SIZE);
    memcpy(c->name, b + LANRACE_CFG_SIZE, LAN_NAME_MAX);
    c->name[LAN_NAME_MAX - 1] = 0;
    return 1;
}

void lanrace_encode_state(const LanRaceState *s, int console, uint8_t *b)
{
    int k;

    b[0] = (uint8_t)console;
    put16(b + 1, s->seq);
    put32(b + 3, s->ms);
    for (k = 0; k < 3; k++) {
        putf(b + 7 + 4 * k, s->pos[k]);
        putf(b + 19 + 4 * k, s->fwd[k]);
        putf(b + 31 + 4 * k, s->up[k]);
        putf(b + 43 + 4 * k, s->vel[k]);
        putf(b + 55 + 4 * k, s->w[k]);
    }
    put16(b + 67, (uint16_t)s->steer);
    b[69] = s->thr;
    b[70] = s->brake;
    b[71] = s->flags;
    b[72] = (uint8_t)s->gear;
    put16(b + 73, s->rpm);
    b[75] = s->lap;
    put32(b + 76, s->score);
}

int lanrace_decode_state(LanRaceState *s, int *console, const uint8_t *b,
                         size_t n)
{
    int k;

    if (n < LANRACE_STATE_WIRE || b[0] >= LAN_CONSOLES) return 0;
    memset(s, 0, sizeof *s);
    *console = b[0];
    s->seq = (uint16_t)get16(b + 1);
    s->ms  = get32(b + 3);
    for (k = 0; k < 3; k++) {
        s->pos[k] = getf(b + 7 + 4 * k);
        s->fwd[k] = getf(b + 19 + 4 * k);
        s->up[k]  = getf(b + 31 + 4 * k);
        s->vel[k] = getf(b + 43 + 4 * k);
        s->w[k]   = getf(b + 55 + 4 * k);
    }
    s->steer    = (int16_t)get16(b + 67);
    s->thr      = b[69];
    s->brake    = b[70];
    s->flags    = b[71];
    s->gear     = (int8_t)b[72];
    s->rpm      = (uint16_t)get16(b + 73);
    s->lap      = b[75];
    s->score    = get32(b + 76);
    return 1;
}

// ------------------------------------------------------------ sending

static int send(LanRace *R, int console, uint8_t type, const void *d,
                size_t n, int reliable)
{
    if (console == R->self) return 1;
    return R->net->send(R->net->ctx, console, type, d, n, reliable);
}

// A reliable message in pieces, from the next frame on; `d` stays put.
static void queue_out(LanRace *R, int console, uint8_t type,
                      const uint8_t *d, uint16_t n)
{
    LanRaceOut *o = &R->out[console];

    o->type = type;
    o->d    = d;
    o->n    = n;
    o->off  = 0;
}

static void pump_out(LanRace *R)
{
    uint8_t b[WL_MSG_MAX];
    int     c;

    for (c = 0; c < LAN_CONSOLES; c++) {
        LanRaceOut *o = &R->out[c];
        while (o->d && o->off < o->n) {
            uint16_t k = (uint16_t)(o->n - o->off);
            if (k > PIECE) k = PIECE;
            put16(b, o->off);
            put16(b + 2, o->n);
            memcpy(b + 4, o->d + o->off, k);
            if (!send(R, c, o->type, b, (size_t)(4 + k), 1)) break;
            o->off = (uint16_t)(o->off + k);
        }
        if (o->d && o->off >= o->n) o->d = NULL;
    }
}

// A piece into `buf`: 1 once the whole has come. Pieces come in order on
// the reliable link, so `*got` is where the next one starts.
static int take_piece(uint8_t *buf, size_t cap, uint16_t *len, uint16_t *got,
                      const uint8_t *d, size_t n)
{
    uint16_t off, total, k;

    if (n < 4) return 0;
    off   = (uint16_t)get16(d);
    total = (uint16_t)get16(d + 2);
    k     = (uint16_t)(n - 4);
    if (total > cap || off != *got || off + k > total) return 0;
    if (off == 0) *len = total;
    if (total != *len) return 0;
    memcpy(buf + off, d + 4, k);
    *got = (uint16_t)(off + k);
    return *got == *len;
}

// ------------------------------------------------------------ the server

static int is_racer(const LanRace *R, int c)
{
    return c >= 0 && c < LAN_CONSOLES && ((R->in >> c) & 1);
}

static void relay(LanRace *R, int from, uint8_t type, const uint8_t *d,
                  size_t n, int reliable)
{
    int c;

    for (c = 0; c < LAN_CONSOLES; c++)
        if (c != from && c != R->self && is_racer(R, c))
            send(R, c, type, d, n, reliable);
}

static void abort_race(LanRace *R, const char *why)
{
    say(R, "lanrace: no race -- %s", why);
    if (R->racing) push_event(R, LANRACE_EV_ABORT, R->self);
    R->stage = LANRACE_OFF;
}

// The server's: racer `c` out of the race, the others told.
static void drop(LanRace *R, int c, const char *why)
{
    uint8_t b = (uint8_t)c;

    if (!is_racer(R, c)) return;
    R->in &= (uint8_t)~(1u << c);
    say(R, "lanrace: console %d leaves the race (%s), %d still in", c, why,
        bits(R->in));
    if (c != R->self) send(R, c, LANRACE_MSG_LEFT, &b, 1, 1);  // to itself too
    relay(R, c, LANRACE_MSG_LEFT, &b, 1, 1);
    if (R->racing && c != R->self) push_event(R, LANRACE_EV_LEFT, c);
    R->out[c].d = NULL;
    if (R->stage < LANRACE_RACING && bits(R->in) < 2) {
        uint8_t k;
        for (k = 0; k < LAN_CONSOLES; k++)       // the last one out too
            if (is_racer(R, k) && k != R->self)
                send(R, k, LANRACE_MSG_LEFT, &k, 1, 1);
        R->in = 0;
        abort_race(R, "fewer than two racers left");
    }
}

static void build_table(LanRace *R)
{
    int i, o = 1 + LAN_CONSOLES;

    R->table[0] = (uint8_t)R->racers;
    memset(R->table + 1, 0xff, LAN_CONSOLES);
    for (i = 0; i < R->racers; i++) {
        const int c = R->console[i];
        if (!is_racer(R, c)) continue;        // left: not in the table
        R->table[1 + i] = (uint8_t)c;
        put16(R->table + o, R->carWireLen[c]);
        memcpy(R->table + o + 2, R->carWire[c], R->carWireLen[c]);
        o += 2 + R->carWireLen[c];
    }
    R->tableLen = (uint16_t)o;
}

static void server_frame(LanRace *R)
{
    int c;

    for (c = 0; c < LAN_CONSOLES; c++)
        if (c != R->self && is_racer(R, c) && !R->net->alive(R->net->ctx, c))
            drop(R, c, "its link lost");
    if (R->stage == LANRACE_OFF) return;

    if (R->stage == LANRACE_CARS) {
        if ((R->carIn & R->in) != R->in) {
            if (R->now - R->since < LANRACE_PATIENCE_MS) return;
            for (c = 0; c < LAN_CONSOLES; c++)
                if (is_racer(R, c) && !((R->carIn >> c) & 1))
                    drop(R, c, "no car in time");
            if (R->stage == LANRACE_OFF) return;
        }
        build_table(R);
        for (c = 0; c < LAN_CONSOLES; c++)
            if (c != R->self && is_racer(R, c))
                queue_out(R, c, LANRACE_MSG_CARS, R->table, R->tableLen);
        say(R, "lanrace: every car in (%d racers), the table out, %u bytes",
            bits(R->in), (unsigned)R->tableLen);
        R->stage = R->racing ? LANRACE_LOADING : LANRACE_HOLD;
        R->since = R->now;
        if (R->racing) push_event(R, LANRACE_EV_CARS, R->self);
        return;
    }
    if (R->stage == LANRACE_LOADING || R->stage == LANRACE_HOLD) {
        if ((R->loaded & R->in) != R->in) {
            if (R->now - R->since < LANRACE_PATIENCE_MS) return;
            for (c = 0; c < LAN_CONSOLES; c++)
                if (is_racer(R, c) && !((R->loaded >> c) & 1))
                    drop(R, c, "not loaded in time");
            if (R->stage == LANRACE_OFF) return;
        }
        if (R->stage == LANRACE_LOADING) return;   // its own still loading
        for (c = 0; c < LAN_CONSOLES; c++)
            if (c != R->self && is_racer(R, c))
                send(R, c, LANRACE_MSG_START, "", 1, 1);
        say(R, "lanrace: every racer loaded -- START, %d racers", bits(R->in));
        R->stage = LANRACE_RACING;
        R->since = R->now;
        if (R->racing) push_event(R, LANRACE_EV_START, R->self);
        return;
    }
}

static void server_message(LanRace *R, int c, uint8_t type,
                           const uint8_t *d, size_t n)
{
    LanRaceState s;
    int          who;

    if (!is_racer(R, c)) return;
    switch (type) {
    case LANRACE_MSG_CAR:
        if (R->stage != LANRACE_CARS || ((R->carIn >> c) & 1)) break;
        if (take_piece(R->carWire[c], LANRACE_CAR_WIRE_MAX, &R->carWireLen[c],
                       &R->carWireGot[c], d, n)) {
            if (lanrace_decode_car(&R->car[c], R->carWire[c],
                                   R->carWireLen[c])) {
                R->carIn |= (uint8_t)(1u << c);
                say(R, "lanrace: console %d's car in (%s)", c, R->car[c].name);
            } else {
                drop(R, c, "its car unreadable");
            }
        }
        break;
    case LANRACE_MSG_LOADED:
        if (R->stage == LANRACE_LOADING || R->stage == LANRACE_HOLD) {
            R->loaded |= (uint8_t)(1u << c);
            say(R, "lanrace: console %d loaded", c);
        }
        break;
    case LANRACE_MSG_STATE:
        if (R->stage != LANRACE_RACING || !lanrace_decode_state(&s, &who, d, n)
            || who != c)
            break;
        R->st[c]   = s;
        R->stIn   |= (uint8_t)(1u << c);
        R->stAt[c] = R->now;
        relay(R, c, LANRACE_MSG_STATE, d, n, 0);
        break;
    case LANRACE_MSG_FINISH:
        if (n < 9 || d[0] != c || ((R->finished >> c) & 1)) break;
        R->finishMs[c]    = get32(d + 1);
        R->finishScore[c] = get32(d + 5);
        R->finished      |= (uint8_t)(1u << c);
        relay(R, c, LANRACE_MSG_FINISH, d, 9, 1);
        say(R, "lanrace: console %d finished at %lu ms", c,
            (unsigned long)R->finishMs[c]);
        if (R->racing) push_event(R, LANRACE_EV_FINISH, c);
        break;
    case LANRACE_MSG_LEFT:
        drop(R, c, "it left");
        break;
    default:
        break;
    }
}

// ------------------------------------------------------------ a racer

static void take_table(LanRace *R)
{
    int i, o = 1 + LAN_CONSOLES, n = R->table[0];

    if (n < 2 || n > LAN_CONSOLES || R->tableLen < o) goto bad;
    R->in      = 0;
    R->carIn   = 0;
    R->racers  = n;
    for (i = 0; i < n; i++) {
        const uint8_t c = R->table[1 + i];
        R->console[i] = c;
        if (c == 0xff) continue;               // left before the table
        if (c >= LAN_CONSOLES || o + 2 > R->tableLen) goto bad;
        {
            const uint16_t len = (uint16_t)get16(R->table + o);
            if (o + 2 + len > R->tableLen ||
                !lanrace_decode_car(&R->car[c], R->table + o + 2, len))
                goto bad;
            o += 2 + len;
        }
        R->in    |= (uint8_t)(1u << c);
        R->carIn |= (uint8_t)(1u << c);
    }
    if (!is_racer(R, R->self)) goto bad;
    say(R, "lanrace: the table in, %d racers", bits(R->in));
    R->stage = LANRACE_LOADING;
    R->since = R->now;
    push_event(R, LANRACE_EV_CARS, R->self);
    return;
bad:
    abort_race(R, "the cars' table unreadable");
}

static void racer_message(LanRace *R, int from, uint8_t type,
                          const uint8_t *d, size_t n)
{
    LanRaceState s;
    int          who;

    if (from != 0) return;                     // the server's alone
    switch (type) {
    case LANRACE_MSG_CARS:
        if (R->stage != LANRACE_CARS) break;
        if (take_piece(R->table, sizeof R->table, &R->tableLen, &R->tableGot,
                       d, n))
            take_table(R);
        break;
    case LANRACE_MSG_START:
        if (R->stage != LANRACE_HOLD && R->stage != LANRACE_LOADING) break;
        say(R, "lanrace: START");
        R->stage = LANRACE_RACING;
        R->since = R->now;
        push_event(R, LANRACE_EV_START, R->self);
        break;
    case LANRACE_MSG_STATE:
        if (R->stage != LANRACE_RACING || !lanrace_decode_state(&s, &who, d, n)
            || who == R->self || !is_racer(R, who))
            break;
        R->st[who]   = s;
        R->stIn     |= (uint8_t)(1u << who);
        R->stAt[who] = R->now;
        break;
    case LANRACE_MSG_FINISH:
        if (n < 9 || d[0] >= LAN_CONSOLES || ((R->finished >> d[0]) & 1))
            break;
        R->finishMs[d[0]]    = get32(d + 1);
        R->finishScore[d[0]] = get32(d + 5);
        R->finished      |= (uint8_t)(1u << d[0]);
        push_event(R, LANRACE_EV_FINISH, d[0]);
        break;
    case LANRACE_MSG_LEFT:
        if (n < 1 || d[0] >= LAN_CONSOLES || R->stage == LANRACE_OFF) break;
        if (d[0] == R->self) {
            abort_race(R, "the server took this console out");
            break;
        }
        if (!is_racer(R, d[0])) break;
        R->in &= (uint8_t)~(1u << d[0]);
        say(R, "lanrace: console %d left the race", d[0]);
        push_event(R, LANRACE_EV_LEFT, d[0]);
        break;
    default:
        break;
    }
}

// ------------------------------------------------------------ the calls

void lanrace_init(LanRace *R, const LanRaceNet *net, LanLogFn log)
{
    memset(R, 0, sizeof *R);
    R->net = net;
    R->log = log;
}

void lanrace_begin(LanRace *R, const LanGo *go, int self, int server,
                   const LanRaceCar *car, uint32_t nowMs)
{
    const LanRaceNet *net = R->net;
    LanLogFn          log = R->log;
    int               i;

    memset(R, 0, sizeof *R);
    R->net    = net;
    R->log    = log;
    R->self   = self;
    R->server = server;
    R->now    = R->since = nowMs;
    R->racers = go->racers;
    memset(R->console, 0xff, sizeof R->console);
    for (i = 0; i < go->racers && i < LAN_CONSOLES; i++) {
        const int c = go->console[i];
        R->console[i] = (uint8_t)c;
        if (c >= 0 && c < LAN_CONSOLES) R->in |= (uint8_t)(1u << c);
        if (c == self) R->racing = 1;
    }
    R->stage = LANRACE_CARS;
    if (R->racing && car) {
        R->car[self] = *car;
        lanrace_encode_car(car, R->carWire[self], &R->carWireLen[self]);
        R->carWireGot[self] = R->carWireLen[self];
        R->carIn |= (uint8_t)(1u << self);
        if (!server)
            queue_out(R, 0, LANRACE_MSG_CAR, R->carWire[self],
                      R->carWireLen[self]);
    } else if (R->racing) {
        R->racing = 0;                         // no car: out at once
        R->in &= (uint8_t)~(1u << self);
    }
    say(R, "lanrace: begin, console %d%s, %d racers%s", self,
        server ? " (the server)" : "", go->racers,
        R->racing ? "" : ", not racing");
    pump_out(R);
}

void lanrace_message(LanRace *R, int console, uint8_t type,
                     const uint8_t *d, size_t n)
{
    if (R->stage == LANRACE_OFF || console < 0 || console >= LAN_CONSOLES)
        return;
    if (R->server) server_message(R, console, type, d, n);
    else           racer_message(R, console, type, d, n);
}

void lanrace_frame(LanRace *R, uint32_t nowMs)
{
    R->now = nowMs;
    if (R->stage == LANRACE_OFF) return;
    if (R->server) {
        server_frame(R);
    } else if (!R->net->alive(R->net->ctx, 0)) {
        abort_race(R, "the server's link lost");
        return;
    }
    pump_out(R);
}

void lanrace_loaded(LanRace *R)
{
    if (R->stage != LANRACE_LOADING) return;
    R->stage = LANRACE_HOLD;
    if (R->server) {
        R->loaded |= (uint8_t)(1u << R->self);
        say(R, "lanrace: loaded (the server)");
        server_frame(R);
    } else {
        send(R, 0, LANRACE_MSG_LOADED, "", 1, 1);
        say(R, "lanrace: loaded, START waited for");
    }
}

void lanrace_put_state(LanRace *R, const LanRaceState *s)
{
    uint8_t b[LANRACE_STATE_WIRE];

    if (R->stage != LANRACE_RACING || !R->racing) return;
    lanrace_encode_state(s, R->self, b);
    R->st[R->self] = *s;
    R->stIn |= (uint8_t)(1u << R->self);
    if (R->server) relay(R, R->self, LANRACE_MSG_STATE, b, sizeof b, 0);
    else           send(R, 0, LANRACE_MSG_STATE, b, sizeof b, 0);
}

void lanrace_finished(LanRace *R, uint32_t ms, uint32_t score)
{
    uint8_t b[9];

    if (R->stage != LANRACE_RACING || !R->racing ||
        ((R->finished >> R->self) & 1))
        return;
    R->finishMs[R->self]    = ms;
    R->finishScore[R->self] = score;
    R->finished |= (uint8_t)(1u << R->self);
    b[0] = (uint8_t)R->self;
    put32(b + 1, ms);
    put32(b + 5, score);
    if (R->server) relay(R, R->self, LANRACE_MSG_FINISH, b, 9, 1);
    else           send(R, 0, LANRACE_MSG_FINISH, b, 9, 1);
    say(R, "lanrace: finished at %lu ms", (unsigned long)ms);
}

void lanrace_leave(LanRace *R)
{
    uint8_t b = (uint8_t)R->self;

    if (R->stage == LANRACE_OFF) return;
    if (R->racing) {
        if (R->server) {
            drop(R, R->self, "it left");
            R->racing = 0;
            if (R->stage != LANRACE_OFF && bits(R->in) == 0)
                R->stage = LANRACE_OFF;
            return;                            // it still relays the rest
        }
        send(R, 0, LANRACE_MSG_LEFT, &b, 1, 1);
        say(R, "lanrace: left the race");
    }
    R->racing = 0;
    R->stage  = LANRACE_OFF;
}

int lanrace_event(LanRace *R, LanRaceEvent *out)
{
    if (R->evCount == 0) return 0;
    *out = R->ev[R->evHead];
    R->evHead = (R->evHead + 1) % LANRACE_EVENTS;
    R->evCount--;
    return 1;
}

int lanrace_grid(const LanRace *R, int console)
{
    int i;

    for (i = 0; i < R->racers && i < LAN_CONSOLES; i++)
        if (R->console[i] == console) return i;
    return -1;
}
