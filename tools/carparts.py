#!/usr/bin/env python3
"""The car part database (GlobalB chunk 0x80034602) and retail's lookups over it (TASKS.md #93).

New for NFSUG-3DS. docs/formats/car_parts.md has the format; this module reads it the way
retail's LoaderCarInfo (Speed.elf 0x80184fcc, the 0x80034602 arm) fixes it up, and ports the
lookups the front end builds rides with:
  CarPartDatabase::GetCarPart(hash, slot, part, after, level)   0x80188790
  CarPartDatabase::GetCarPart(CarType, ...)                     0x801888c0
  CarPart::GetAttribute / GetAppliedAttributeUParam / ...String 0x80188550 / 0x801886b0 / 0x80188628
  FindVinyl                                                     0x800ca3a4
  BuildRideInfoFromPreset (the part per preset pair)            0x800c0400
    (the PC's, Speed.exe 0x4b26f0, adds one rule: slot 0x12 LICENSE_PLATE looks under the car
    type "PLATES", hash 0x7326cf08, inlined -- the GameCube build has no such lookup, so its
    preset cars have no plate; this port follows the PC)

    python tools/carparts.py [--pc DIR] [--preset FE_SKYLINE] [--find NAME] [--slot N]
prints the parts a preset resolves to (retail's rules), or the parts matching a name or slot.
"""
import argparse
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import scene_pack as sp  # noqa: E402

CHUNK_DB = 0x80034602
CHUNK_HEADER, CHUNK_PARTS, CHUNK_ATTRS, CHUNK_STRINGS = 0x34603, 0x34604, 0x34605, 0x34606
PART_SIZE = 0x30
ANY_LEVEL = 0xFFFFFFFF
NUM_SLOTS = 0x78  # CarPartIDNames (Speed.elf 0x802c50b8) has 0x78 entries; RideInfo 0x78 parts

# CarPartIDNames, Speed.elf 0x802c50b8: {id, char*} x 0x78 (GetPartIDString 0x800bfad4).
SLOT_NAMES = (
    "BASE FRONT_BUMPER REAR_BUMPER LEFT_SIDE_MIRROR RIGHT_SIDE_MIRROR BODY WIDE_BODY ROOF HOOD "
    "TRUNK SKIRT SPOILER ENGINE HEADLIGHT BRAKELIGHT EXHAUST BRAKE WHEEL LICENSE_PLATE DECAL_HOOD "
    "DECAL_FRONT_WINDOW DECAL_REAR_WINDOW DECAL_LEFT_DOOR DECAL_RIGHT_DOOR DECAL_LEFT_QUARTER "
    "DECAL_RIGHT_QUARTER WIDEBODY_DECAL_LEFT_DOOR WIDEBODY_DECAL_RIGHT_DOOR "
    "WIDEBODY_DECAL_LEFT_QUARTER WIDEBODY_DECAL_RIGHT_QUARTER BASE_PAINT VINYL_LAYER0 "
    "VINYL_LAYER1 VINYL_LAYER2 VINYL_LAYER3 VINYL_HOOD VINYL_SPOILER PAINT_ENGINE PAINT_SPOILER "
    "PAINT_BRAKE PAINT_EXHAUST PAINT_RIM").split() + \
    ["VINYL_COLOUR%d_%d" % (a, b) for a in range(4) for b in range(4)] + ["DECAL_TEX"] + \
    ["DECAL_%s_TEX%d" % (z, i) for z in ("HOOD", "FRONT_WINDOW", "REAR_WINDOW", "LEFT_DOOR",
                                         "RIGHT_DOOR", "LEFT_QUARTER", "RIGHT_QUARTER")
     for i in range(8)] + "WINDOW_TINT NEON CV WHEEL_MANUFACTURER MISC".split()
assert len(SLOT_NAMES) == 120

# Attribute name hashes the front end asks for (bStringHash of the names, checked against the
# constants in Speed.elf: FindVinyl 0x800ca3a4 passes 0x10c98090).
CAR_PLATES = 0x7326CF08            # bStringHash("PLATES"), Speed.exe 0x4b28c7 (no string)
ATTR_VINYL_NAME_HASH = 0x10C98090  # the vinyl's name hash, FindVinyl's key

# Slots BuildRideInfoFromPreset 0x800c0400 resolves as paint (car type 0x23, slot 0x1e).
PRESET_PAINT_SLOTS = {0x1E, 0x26, 0x27, 0x28, 0x29} | set(range(0x2A, 0x3A))


class Part:
    __slots__ = ("index", "name", "car", "hash", "x0c", "slot", "level", "group", "attrs",
                 "attrs2", "tail")

    def slot_name(self):
        return SLOT_NAMES[self.slot] if 0 <= self.slot < len(SLOT_NAMES) else str(self.slot)


class CarPartDB:
    """One pack (GlobalB has the only one): parts sorted by car type hash, as retail keeps them."""

    def __init__(self, globalb):
        kids = {}
        for c, p, s in sp.kids(globalb, 0, len(globalb)):
            if c == CHUNK_DB:
                for c2, p2, s2 in sp.kids(globalb, p, p + s):
                    kids[c2] = (p2, s2)
                break
        if CHUNK_HEADER not in kids:
            raise SystemExit("GlobalB has no car part database (chunk 0x%08x)" % CHUNK_DB)
        hp = kids[CHUNK_HEADER][0]
        nparts = struct.unpack_from("<I", globalb, hp + 0x10)[0]
        nattrs = struct.unpack_from("<I", globalb, hp + 0x18)[0]
        sp_, ss = kids[CHUNK_STRINGS]
        self.strings = globalb[sp_:sp_ + ss]
        ap = kids[CHUNK_ATTRS][0]
        self.attrs = [struct.unpack_from("<II", globalb, ap + 8 * i) for i in range(nattrs)]
        pp = kids[CHUNK_PARTS][0]
        self.parts = []
        for i in range(nparts):
            r = pp + PART_SIZE * i
            so, car, h, x0c = struct.unpack_from("<IIII", globalb, r)
            slot, level, group = struct.unpack_from("<bBB", globalb, r + 0x10)
            a1, a2, n1, n2 = struct.unpack_from("<IIhh", globalb, r + 0x14)
            p = Part()
            p.index, p.name, p.car, p.hash, p.x0c = i, self.string(so), car, h, x0c
            p.slot, p.level, p.group = slot, level, group
            p.attrs = self.attrs[a1:a1 + n1] if n1 else []
            p.attrs2 = self.attrs[a2:a2 + n2] if n2 else []
            p.tail = struct.unpack_from("<4I", globalb, r + 0x20)
            self.parts.append(p)

    def string(self, off):
        return self.strings[off:self.strings.index(b"\0", off)].decode("latin1")

    def _scan(self, car):
        """ScanHashTableKey32 0x8015aec0: the first part of car type `car` (binary search)."""
        lo, hi, n = 0, len(self.parts) - 1, -1
        while lo <= hi:
            mid = (lo + hi) // 2
            k = self.parts[mid].car
            if k > car:
                hi = mid - 1
            elif k < car:
                lo = mid + 1
            else:
                n = mid
                break
        if n < 0:
            return None
        while n > 0 and self.parts[n - 1].car == car:
            n -= 1
        return n

    def get_part(self, car, slot=-1, part=0, after=None, level=ANY_LEVEL):
        """GetCarPart 0x80188790. car 0 = any car type; slot -1 = any; part 0 = any."""
        if after is None:
            if car == 0:
                i = 0
            else:
                i = self._scan(car)
                if i is None:
                    return None
        else:
            i = after.index + 1
        while i < len(self.parts):
            p = self.parts[i]
            if car != 0 and p.car != car:
                return None  # retail stops at the end of the car type's run
            if (slot == -1 or p.slot == slot) and (part == 0 or p.hash == part):
                if level == ANY_LEVEL or p.level == level:
                    return p
            i += 1
        return None

    def get_parts(self, car, slot=-1, part=0, level=ANY_LEVEL):
        p = self.get_part(car, slot, part, None, level)
        while p is not None:
            yield p
            p = self.get_part(car, slot, part, p, level)

    @staticmethod
    def attribute(part, h, default=0):
        """GetAppliedAttributeUParam 0x801886b0 (h 0 = the first attribute)."""
        for k, v in part.attrs:
            if h == 0 or k == h:
                return v
        return default

    @staticmethod
    def has_attribute(part, h):
        """HasAppliedAttribute: whether the applied list has h at all (its value may be 0)."""
        return any(h == 0 or k == h for k, _v in part.attrs)

    def attribute_string(self, part, h, default=None):
        """GetAppliedAttributeString 0x80188628: the value is an offset into the string table."""
        for k, v in part.attrs:
            if h == 0 or k == h:
                return self.string(v)
        return default

    def find_vinyl(self, h):
        """FindVinyl 0x800ca3a4: the first car-type-0x23 (hash 0) slot 0x1f part whose name hash
        attribute is h (a part without the attribute counts as 0)."""
        for p in self.get_parts(0, 0x1F):
            if self.attribute(p, ATTR_VINYL_NAME_HASH, 0) == h:
                return p
        return None

    def preset_part(self, car_hash, slot, h):
        """The part BuildRideInfoFromPreset 0x800c0400 (PC 0x4b26f0) sets for one {slot, hash} pair; None when
        it sets none (slot 0x13 and slots >= 0x79 are skipped)."""
        if slot in PRESET_PAINT_SLOTS:
            return self.get_part(0, 0x1E, h) if h else 0
        if 0x1F <= slot <= 0x22:
            return self.find_vinyl(h)
        if 0x3B <= slot < 0x3B + 0x38:
            return self.get_part(0, 0x3A, h) if h else 0
        car, fallback = car_hash, None
        if slot == 6 and h == 0:
            return 0
        if slot == 0x12:  # PC only (Speed.exe 0x4b2897): the plates are car type "PLATES"
            return self.get_part(CAR_PLATES, 0x12, h)
        if slot == 0x11:
            p = self.get_part(sp.bstring_hash("WHEELS"), 0x11, h)
            if p is not None:
                return p
        elif slot in (0xF, 0x73, 0x10, 0x74):
            p = self.get_part(car_hash, slot, h)
            if p is not None:
                return p
            fallback = {0xF: "EXHAUST", 0x73: "WINDOW_TINTS", 0x10: "BRAKES", 0x74: "NEON"}[slot]
            car = sp.bstring_hash(fallback)
        return self.get_part(car, slot, h)


def hash_seeded(s, h):
    """bStringHash(const char*, int): h = h * 33 + c from `h`."""
    for ch in s.encode("ascii"):
        h = (h * 33 + ch) & 0xFFFFFFFF
    return h


ATTR_DISABLE_SLOT = 0xE80A3B62


def update_parts_enabled(db, car_name, car_hash, ride, preview=None):
    """RideInfo::UpdatePartsEnabled 0x8018a0b0, which SetPart (0x8018a064) runs after every part:
    returns enabled[0x78] (RideInfo +0x6a4) and, with a wide body, rewrites ride's four wide door
    and quarter decal slots (0x1a..0x1d) to the body's own. carparts.c cp_update_parts_enabled is
    the same. `preview` is RideInfo +0x71c, the part a customise screen shows (None elsewhere)."""
    en = [1] * NUM_SLOTS
    slot_hash = [sp.bstring_hash(n) for n in SLOT_NAMES[:NUM_SLOTS]]
    for s in range(NUM_SLOTS):
        p = ride.get(s)
        if p:
            # Each 0xe80a3b62 attribute names a slot to turn off (the hoods' DECAL_HOOD).
            for k, v in p.attrs:
                if k == ATTR_DISABLE_SLOT and v in slot_hash:
                    en[slot_hash.index(v)] = 0
        if s == 0x11 and preview and (preview.slot == 0x10 or (
                preview.slot == 0x1E and preview.x0c == sp.bstring_hash("CALIPER"))):
            en[0x11] = 0
        if s == 8:
            if not p or not en[8]:
                if ride.get(0xC):
                    en[0xC] = 1
            elif preview and ((preview.slot == 0xC and preview.level) or (
                    preview.slot == 0x1E and preview.x0c == sp.bstring_hash("HOSE"))):
                en[8] = en[0x13] = 0
                en[0xC] = 1
            elif ride.get(0xC):
                en[0xC] = 0
        if s == 6:
            kit = (1, 2, 10, 5)
            if not p:
                en[6] = 0
                for k in range(4):
                    en[kit[k]], en[0x16 + k], en[0x1A + k] = 1, 1, 0
            else:
                seed = sp.bstring_hash("%s_WIDE%d_" % (car_name, p.group))
                for k, n in enumerate(("DECAL_LEFT_DOOR_RECT_MEDIUM", "DECAL_RIGHT_DOOR_RECT_MEDIUM",
                                       "DECAL_LEFT_QUARTER_RECT_MEDIUM", "DECAL_RIGHT_QUARTER_RECT_MEDIUM")):
                    ride[0x1A + k] = db.get_part(car_hash, 0x1A + k, hash_seeded(n, seed))
                en[6] = 1
                for k in range(4):
                    en[kit[k]], en[0x16 + k], en[0x1A + k] = 0, 0, 1
    return en


def preset_ride(db, frontb, name):
    """{slot: Part or None} after BuildRideInfoFromPreset's pass over all 0x78 pairs (later pairs
    win, as SetPart overwrites; the {0, 0} padding pairs included)."""
    for c, p, s in sp.kids(frontb, 0, len(frontb)):
        if c != 0x30220:
            continue
        for r in range(p, p + s - 0x408 + 1, 0x408):
            rec = frontb[r:r + 0x408]
            if rec[0x28:0x48].split(b"\0")[0].decode("ascii", "replace") != name:
                continue
            car = rec[0x08:0x28].split(b"\0")[0].decode("ascii")
            ch = sp.bstring_hash(car)
            ride = {}
            for o in range(0x48, 0x408, 8):
                slot, h = struct.unpack_from("<II", rec, o)
                part = db.preset_part(ch, slot, h)
                if slot != 0x13 and slot < 0x79:
                    ride[slot] = part or None
            # SetPart runs UpdatePartsEnabled after each part; once at the end leaves the same
            # parts (its last word on 0x1a..0x1d is slot 6's, whatever the pairs set there).
            update_parts_enabled(db, car, ch, ride)
            return car, ride
    raise SystemExit("FEPresetCars has no %s" % name)


# CarPartDatabase's car type hashes, indexed by a car config's +0x88 bytes (Speed.elf 0x802bb5b0;
# Speed.exe 0x6fb730 holds the same 29). 0x19 "NEON" is the neon lights' type, which shares its
# hash with the Dodge Neon at 0x01.
CONFIG_CAR_TYPES = (
    0x02CA04DF, 0x0019DD0F, 0x545AEC60, 0x03B8C48A, 0x7502DA84, 0x03A506B4, 0x0019618C, 0x0000DB7C,
    0xC08C8757, 0x6911F794, 0xC322F889, 0x0290C04D, 0x04FD0522, 0x000AC6D1, 0x0000DC00, 0x72B2E513,
    0x00163087, 0x79AEBFEC, 0x03455D6B, 0x0150FB80, 0xBE48375E, 0x83347C07, 0xA5B28001, 0x7C1A7208,
    0x52EB02F7, 0x0019DD0F, 0x7326CF08, 0x00009287, 0x15269AEF)
CONFIG_SIZE = 0x348  # FECarConfig: a PresetCarSlot (0x338) + perf +0x338, +0x340, handle +0x344
CAR_TYPE_INFO_SIZE = 0xC90


def cstr(b):
    return b.split(bytes(1))[0].decode("ascii", "replace")


def car_type_name(globalb, h):
    """GetCarTypeInfo(h) 0x80188aec (PC inlined in 0x4ac5a0): the CarTypeInfo whose +0xd0 is h ->
    its name (+0x00). None when there is none (GC returns NULL; the PC falls back to the first)."""
    for c, p, s in sp.kids(globalb, 0, len(globalb)):
        if c == 0x34600:
            for r in range(p + s % CAR_TYPE_INFO_SIZE, p + s - CAR_TYPE_INFO_SIZE + 1, CAR_TYPE_INFO_SIZE):
                if struct.unpack_from("<I", globalb, r + 0xD0)[0] == h:
                    return cstr(globalb[r:r + 32])
    return None


def config_ride(db, globalb, cfg, player=0):
    """PresetCarSlot::FillRideWith (GC 0x800b989c, PC Speed.exe 0x4ac5a0), which
    FECarConfig::BuildRide 0x800ba15c is: (car name, {slot: Part or None}, skin, wheel) for one
    car config (a FEPlayerCarDB car or the career car, as the save keeps them). Slot i's part is
    GetCarPart(CONFIG_CAR_TYPES[+0x88[i]], +0x10[i], +0x100[i]) when its hash is set, else none;
    player 1 gets DUMMY_SKIN2/DUMMY_WHEEL2, everyone else DUMMY_SKIN1/DUMMY_WHEEL1."""
    car = car_type_name(globalb, struct.unpack_from("<I", cfg, 8)[0])
    if car is None:
        return None
    ride = {}
    for i in range(NUM_SLOTS):
        h = struct.unpack_from("<I", cfg, 0x100 + 4 * i)[0]
        if h:
            t = struct.unpack_from("b", cfg, 0x88 + i)[0]
            slot = struct.unpack_from("b", cfg, 0x10 + i)[0]
            # PORT: an index past the table gives no part (retail would read past it).
            ok = 0 <= t < len(CONFIG_CAR_TYPES)
            ride[i] = (db.get_part(CONFIG_CAR_TYPES[t], slot, h) or None) if ok else None
        else:
            ride[i] = None
    update_parts_enabled(db, car, sp.bstring_hash(car), ride)
    n = 2 if player == 1 else 1
    return car, ride, "DUMMY_SKIN%d" % n, "DUMMY_WHEEL%d" % n


# The .ugd (userprofile.h): the state starts after the version, the label and the date; the
# FEPlayerCarDB is at state +0x8 (cars at +0x2038, 0x348 each, their count at +0x61d8) and the
# career manager at state +0x62d8, its career car first (FECareerManager +0x0; +0x1384 nonzero
# when there is one, IsCarCareerCar 0x800b90b0).
UGD_STATE = 4 + 0x12 + 0x19


def save_configs(ugd):
    """[(label, config bytes)]: 'career' (when set) and 'car0'.. from a PC .ugd."""
    st = ugd[UGD_STATE:]
    out = []
    career = st[0x62D8:0x62D8 + CONFIG_SIZE]
    if struct.unpack_from("<h", st, 0x62D8 + 0x1384)[0]:
        out.append(("career", career))
    n = struct.unpack_from("<I", st, 8 + 0x61D8)[0]
    for i in range(min(n, 20)):
        o = 8 + 0x2038 + CONFIG_SIZE * i
        out.append(("car%d" % i, st[o:o + CONFIG_SIZE]))
    return out


def signature(ride):
    n = sum(1 for p in ride.values() if p)
    return n, sum((slot + 1) * (p.index + 1) for slot, p in ride.items() if p) & 0xFFFFFFFF


def describe(db, p):
    names = {sp.bstring_hash(n): n for n in (
        "RED", "GREEN", "BLUE", "GLOSS", "MATERIAL", "TEXTURE", "NAME", "LANGUAGEHASH",
        "NUMCOLOURS", "REMAP", "BRAND_NAME", "FRONTEND", "PARTNAME")}
    attrs = ", ".join("%s=%08x" % (names.get(k, "%08x" % k), v) for k, v in p.attrs)
    return "#%d %s car=%08x hash=%08x slot=%s level=%d group=%d [%s]" % (
        p.index, p.name, p.car, p.hash, p.slot_name(), p.level, p.group, attrs)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--pc", default=sp.PC)
    ap.add_argument("--preset")
    ap.add_argument("--save", help="a PC <name>_autosave.ugd: resolve its career car and cars")
    ap.add_argument("--find", help="parts whose name contains this")
    ap.add_argument("--slot", type=int)
    args = ap.parse_args()
    db = CarPartDB(sp.load_lzc(sp.find_ci(args.pc, "Global/GlobalB.lzc")))
    print("%d parts, %d attributes, %d bytes of strings" % (len(db.parts), len(db.attrs),
                                                         len(db.strings)))
    if args.preset:
        frontb = sp.load_lzc(sp.find_ci(args.pc, "FrontEnd/FrontB.lzc"))
        car, ride = preset_ride(db, frontb, args.preset)
        n = sum(1 for p in ride.values() if p)
        sig = sum((slot + 1) * (p.index + 1) for slot, p in ride.items() if p) & 0xFFFFFFFF
        # The 3DS logs the same at boot (main.c, carparts.c cp_signature).
        print("%s: %s, %d parts, signature 0x%08x" % (args.preset, car, n, sig))
        for slot in sorted(ride):
            p = ride[slot]
            print("  %3d %-22s %s" % (slot, SLOT_NAMES[slot], describe(db, p) if p else "-"))
    if args.save:
        globalb = sp.load_lzc(sp.find_ci(args.pc, "Global/GlobalB.lzc"))
        ok = cars = total = sigs = 0
        for label, cfg in save_configs(open(args.save, "rb").read()):
            r = config_ride(db, globalb, cfg)
            cars += label != "career"
            if r is None:
                print("%s: no car type 0x%08x" % (label, struct.unpack_from("<I", cfg, 8)[0]))
                continue
            n, sig = signature(r[1])
            print("%s: %s, %d parts, signature 0x%08x" % (label, r[0], n, sig))
            if label != "career":
                ok, total, sigs = ok + 1, total + n, (sigs + sig) & 0xFFFFFFFF
        # The 3DS logs the career line and this one at profile load (main.c log_profile_cars).
        print("%d of %d customizable cars resolve, %d parts, signatures sum 0x%08x" % (ok, cars, total, sigs))
    if args.find or args.slot is not None:
        for p in db.parts:
            if (args.find is None or args.find.upper() in p.name.upper()) and \
                    (args.slot is None or p.slot == args.slot):
                print(describe(db, p))
    return 0


if __name__ == "__main__":
    sys.exit(main())
