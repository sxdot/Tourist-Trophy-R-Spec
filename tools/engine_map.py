"""Account for TT and Online US code using an existing comparison and analyzer indexes.

This consumes the private local inputs once. It writes address and name
metadata. Keep generated lists local with the private inputs. Labels describe linker neighborhoods,
not the inferred purpose or native implementation status of each function.
"""
import argparse
from bisect import bisect_right
from collections import Counter, defaultdict
import csv
from dataclasses import dataclass
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import compare_programs as programs
import adhoc_bindings


# Inclusive first addresses in the US revisions. Some features occur in
# several ranges. In particular the numbered race display widgets are
# separate from the callbacks on RaceBase and the various conductors.
TT = {
    0x100000: "Application, loading and sequences",
    0x1151C0: "Quick menu, model, game and garage bindings",
    0x151BC0: "Card, options, records and rider bindings",
    0x171DB8: "System, vehicle, photo and race bindings",
    0x197D80: "Card devices and file types",
    0x1A4E30: "Photo, studio and model units",
    0x1B16C0: "Menu runtime and widgets",
    0x290430: "Adhoc virtual machine",
    0x2C5FF0: "Race photo, PS2 scene and recording",
    0x2E0838: "Rigid bodies and collisions",
    0x2E4C20: "Dynamics and conductor",
    0x3172B0: "Cameras and related controls",
    0x330000: "Race control, scene, course and sound",
    0x34F6E8: "Race display and instruments",
    0x3690B0: "Entries, modes, replay and results",
    0x389420: "Race overlays, effects and models",
    0x3A1CF8: "Mode conductors and judging",
    0x3AAD98: "Shot, ground and rider routines",
    0x3C7AF8: "Concourse, skin and rider solvers",
    0x3EAD28: "Race input, slideshow and graphics",
    0x3F61A8: "Records, profile, controls and options",
    0x40AD60: "Database and vehicle models",
    0x42C4D8: "Audio banks and adjacent libraries",
    0x430000: "Drivers and racing lines",
    0x43FFB8: "Movies, pictures, fonts and drawing",
    0x47A0D8: "File devices and storage",
    0x4A0000: "Utilities, devices, libraries and SDK",
    0x50E8D8: "Type information and compiler helpers",
}

# Online has a different link order. Use independent bounds rather than
# treating a gap between adjacent matches as a deleted feature.
ONLINE = {
    0x100000: "Application and menu bindings",
    0x1766B0: "Statistics and network files",
    0x17C478: "Models, photo and data bindings",
    0x19FAA0: "EyeToy, GT Shirt and network file backends",
    0x1A58A8: "Storage and card devices",
    0x1B6710: "Split battle, display and scene",
    0x1FE7F0: "LAN and network races",
    0x2048B0: "Dynamics, cameras and road",
    0x26AB68: "Race, results and graphics",
    0x2D9A90: "Drivers, sound, studio, data and controls",
    0x320000: "Riders, images and related devices",
    0x35DCA0: "Menu runtime and widgets",
    0x37D5F8: "DNAS, HTTP, configuration and network",
    0x39C818: "More widgets, storage and file devices",
    0x46DA50: "PDIRTIME and adjacent libraries",
    0x4DB518: "Adhoc virtual machine",
    0x50F6B8: "Platform, network, graphics and SDK",
    0x5EE3E0: "Type information and compiler helpers",
}


@dataclass(frozen=True)
class Function:
    address: int
    end: int
    name: str
    calls: frozenset

    @property
    def size(self):
        return self.end - self.address


@dataclass(frozen=True)
class Type:
    bases: tuple
    tables: tuple


@dataclass(frozen=True)
class Pair:
    online: int
    tt: int
    jumps: object

    @property
    def change(self):
        if self.jumps is None:
            return "changed"
        return "relocated" if self.jumps else "exact"


def region(regions, address):
    starts = tuple(regions)
    return regions[starts[bisect_right(starts, address) - 1]]


def index(path, tag):
    d = json.loads(path.read_text(encoding="utf-8"))
    if (d["base"], d["text_end"], d["end"]) != (programs.LOAD, *programs.IMAGES[tag][:2]):
        raise ValueError(f"Wrong {tag} address range")
    fs = {}
    previous = programs.LOAD
    for key, (end, name, _, calls, *_) in sorted(d["functions"].items()):
        a = int(key, 16)
        if not previous <= a < end <= d["text_end"] or (a | end) & 3:
            raise ValueError(f"Unexpected {tag} function bounds at {key}")
        fs[a] = Function(a, end, name, frozenset(calls))
        previous = end
    if any(target not in fs for fn in fs.values() for target in fn.calls):
        raise ValueError(f"Unresolved direct call in {tag} analysis")
    names = {int(k, 16): v[0] for k, v in d["classes"].items()}
    types = {}
    for key, (name, _, _, bases, tables, _) in d["classes"].items():
        if name in types:
            raise ValueError(f"Duplicate type {name}")
        slots = []
        for a in tables:
            owner, targets = d["vtables"][f"{a:08X}"]
            if owner != int(key, 16):
                raise ValueError(f"Unexpected vtable owner at {a:X}")
            slots.append(tuple(targets))
        types[name] = Type(tuple(names[b] for b in bases), tuple(slots))
    return fs, types


def read_pairs(path, online, tt, images):
    """Check both ends and recalculate the strict match for every row."""
    header, sep, table = path.read_text().partition("reference\ttt\tref_size\ttt_size\tidentical\tchanged_jumps\n")
    if not sep or not header.startswith("reference=beta "):
        raise ValueError("Supply an Online comparison made with --pairs")
    pairs, taken = {}, set()
    for row in csv.reader(table.splitlines(), delimiter="\t"):
        old, new, left, right, same, jumps = row
        a, b = int(old, 16), int(new, 16)
        if a in pairs or b in taken or a not in online or b not in tt:
            raise ValueError(f"Duplicate or unknown function in pair {old}, {new}")
        n = None if jumps == "-" else int(jumps)
        if (online[a].size, tt[b].size, int(n == 0)) != (int(left), int(right), int(same)):
            raise ValueError(f"Stale function pair {old}, {new}")
        pairs[a] = Pair(a, b, n)
        taken.add(b)
    counts = dict(x.split("=") for x in header.split() if "=" in x)
    if (int(counts["candidates"]), int(counts["functions"]), int(counts["tt_functions"])) != (
            len(pairs), len(online), len(tt)):
        raise ValueError("Incomplete function comparison")
    mapping = {a: p.tt for a, p in pairs.items()}

    def code(image, f):
        return image[f.address - programs.LOAD:f.end - programs.LOAD]

    for a, p in pairs.items():
        n = programs.changed_jumps(code(images[0], online[a]), code(images[1], tt[p.tt]), mapping)
        if n != p.jumps:
            raise ValueError(f"Stale code comparison at {a:06X}")
    check = Counter()
    for a, pair in pairs.items():
        if pair.jumps == 0:
            check["exact"] += 1
            check["exact_bytes"] += online[a].size
        if pair.jumps is not None:
            check["exact_or_jumps"] += 1
            check["aligned_bytes"] += online[a].size
    if any(int(counts[key]) != check[key] for key in ("exact", "exact_bytes", "exact_or_jumps", "aligned_bytes")):
        raise ValueError("Inconsistent comparison summary")
    return pairs


def dependencies(online, tt, pairs):
    """Find shortest distance to an exposed direct dependency, also through cycles.

    A frontier is a rewritten body or a recorded direct callee with
    no corresponding edge. A closed set may still reference different
    globals and virtual targets. No call graph can prove runtime parity.
    """
    reverse = defaultdict(set)
    pending = []
    distance = {}
    for a, p in pairs.items():
        old, new = online[a].calls, tt[p.tt].calls
        if p.jumps is None:
            distance[a] = 0
        elif {pairs[c].tt if c in pairs else None for c in old} != new:
            pending.append((a, 1))
        for c in old:
            reverse[c].add(a)
    pending = list(distance.items()) + pending
    for a, steps in pending:
        if steps and a in distance:
            continue
        distance[a] = steps
        pending.extend((caller, steps + 1) for caller in reverse[a] if caller not in distance)
    return distance


def shape(t):
    return tuple(map(len, t.tables))


def comparison(left, right, pairs, distance):
    if left is None:
        return "TT-only"
    if right is None:
        return "Online-only"
    pair = pairs.get(left)
    if not pair or pair.tt != right:
        return "unresolved"
    if pair.jumps is None:
        return "changed"
    return "exposed" if left in distance else "closed"


def type_rows(old, new, pairs, distance):
    """Keep same-index comparisons diagnostic when the table shape changed."""
    for name in sorted(old.keys() | new.keys()):
        a, b = old.get(name), new.get(name)
        if not a or not b:
            kind = "TT-only" if b else "Online-only"
        elif a.bases != b.bases or shape(a) != shape(b):
            kind = "layout"
        else:
            kind = "same shape"
        old_tables = a.tables if a else ()
        new_tables = b.tables if b else ()
        rows = []
        totals = Counter()
        for i in range(max(len(old_tables), len(new_tables))):
            src = old_tables[i] if i < len(old_tables) else ()
            dst = new_tables[i] if i < len(new_tables) else ()
            for j in range(max(len(src), len(dst))):
                x = src[j] if j < len(src) else None
                y = dst[j] if j < len(dst) else None
                change = comparison(x, y, pairs, distance)
                # Index zero identifies the type and is not a method.
                if j:
                    totals[change] += 1
                rows.append((name, kind, i, j, address(x), address(y), change if j else "type"))
        yield name, kind, totals, rows


def address(value):
    return "" if value is None else f"{value:06X}"


def function_rows(online, tt, pairs, distance):
    taken = set()
    for a, f in sorted(online.items()):
        p = pairs.get(a)
        g = tt[p.tt] if p else None
        if p:
            taken.add(p.tt)
        yield f, g, p.change if p else "Online-only", distance.get(a)
    for b in sorted(tt.keys() - taken):
        yield None, tt[b], "TT-only", None


def export(path, header, rows):
    with path.open("w", newline="", encoding="utf-8") as out:
        writer = csv.writer(out, delimiter="\t", lineterminator="\n")
        writer.writerow(header.split())
        writer.writerows(rows)


def callback_rows(old, new, online, tt, images, pairs):
    """Compare the same script role without overwriting an instruction-based pair.

    Keep aliases as separate pieces of evidence for one pair. A matched
    setter and getter can point at the same function.
    """
    roles = defaultdict(list)
    src, dst = defaultdict(set), defaultdict(set)
    taken = {p.tt: a for a, p in pairs.items()}
    mapping = {a: p.tt for a, p in pairs.items()}
    for key in sorted(old.keys() & new.keys()):
        for i, (a, b) in enumerate(zip(old[key].callbacks, new[key].callbacks)):
            if a and b:
                roles[a, b].append(f"{key[0]}.{key[1]}#{key[3]}.{i}")
                src[a].add(b)
                dst[b].add(a)
    for (a, b), evidence in sorted(roles.items()):
        if a not in online or b not in tt:
            kind = "no start"
        elif len(src[a]) != 1 or len(dst[b]) != 1:
            kind = "ambiguous"
        elif mapping.get(a) == b:
            kind = "agrees"
        elif a in pairs or b in taken:
            kind = "conflict"
        else:
            kind = "additional"
        body = ""
        if a in online and b in tt:
            left = images[0][a - programs.LOAD:online[a].end - programs.LOAD]
            right = images[1][b - programs.LOAD:tt[b].end - programs.LOAD]
            body = Pair(a, b, programs.changed_jumps(left, right, mapping)).change
        yield (address(a), address(b), kind, body, address(mapping.get(a)), address(taken.get(b)),
               ",".join(evidence))


def binding_rows(old, new, pairs, distance):
    for key in sorted(old.keys() | new.keys()):
        a, b = old.get(key), new.get(key)
        src = a.callbacks if a else ()
        dst = b.callbacks if b else ()
        changes = []
        for i in range(max(len(src), len(dst))):
            x = src[i] if i < len(src) else None
            y = dst[i] if i < len(dst) else None
            if x or y:
                changes.append(comparison(x or None, y or None, pairs, distance))
        status = "data"
        if not a or not b:
            status = "TT-only" if b else "Online-only"
        elif changes:
            if "Online-only" in changes or "TT-only" in changes:
                status = "access"
            else:
                status = next(s for s in ("unresolved", "changed", "exposed", "closed") if s in changes)
        yield (*key, address(a.pc if a else None), address(b.pc if b else None), status,
               ",".join(map(address, src)), ",".join(map(address, dst)), ",".join(changes))


def report(online, tt, pairs, old, new, images, out=None):
    dist = dependencies(online, tt, pairs)
    left = defaultdict(Counter)
    right = defaultdict(Counter)
    functions = []
    for a, b, change, gap in function_rows(online, tt, pairs, dist):
        src = region(ONLINE, a.address) if a else ""
        dst = region(TT, b.address) if b else ""
        for row, side in ((left[src], a), (right[dst], b)):
            if side:
                row["total"] += 1
                row[change] += 1
                if gap:
                    row["exposed"] += 1
        functions.append((address(a.address if a else None), address(b.address if b else None),
                          a.size if a else "", b.size if b else "", change, "" if gap is None else gap, src, dst,
                          a.name if a else "", b.name if b else ""))
    categories = Counter()
    methods = Counter()
    classes, slots = [], []
    for name, kind, counts, rows in type_rows(old, new, pairs, dist):
        categories[kind] += 1
        if kind == "same shape":
            methods.update(counts)
        src = ",".join(map(str, shape(old[name]))) if name in old else ""
        dst = ",".join(map(str, shape(new[name]))) if name in new else ""
        classes.append((name, kind, src, dst, counts["closed"], counts["exposed"], counts["changed"],
                        counts["unresolved"], counts["Online-only"], counts["TT-only"]))
        slots.extend(rows)
    before = adhoc_bindings.registrations(images[0], online, "beta")
    after = adhoc_bindings.registrations(images[1], tt, "tt")
    bindings = list(binding_rows(before, after, pairs, dist))
    callbacks = list(callback_rows(before, after, online, tt, images, pairs))
    if out:
        out.mkdir(parents=True, exist_ok=True)
        export(out / "functions.tsv", "online tt online_bytes tt_bytes body distance online_region tt_region online_name tt_name",
               functions)
        export(out / "types.tsv", "name shape online_slots tt_slots closed exposed changed unresolved online_only tt_only",
               classes)
        export(out / "slots.tsv", "name shape table index online tt dependency", slots)
        export(out / "callbacks.tsv", "online tt pairing body mapped_tt mapped_online roles", callbacks)
        export(out / "bindings.tsv",
               "scope member form ordinal online_pc tt_pc status online_targets tt_targets dependencies", bindings)
    for side, regions, groups in (("TT", TT, right), ("Online", ONLINE, left)):
        print(f"### {side} ranges\n")
        print("| Start | Region | Starts | Exact | Relocated | Changed | Unpaired | Exposed |")
        print("|---|---|---:|---:|---:|---:|---:|---:|")
        total = sum(groups.values(), Counter())
        for a, label in [*regions.items(), (None, "Total")]:
            counts = groups[label] if a else total
            values = [counts[key] for key in ("total", "exact", "relocated", "changed", side + "-only", "exposed")]
            print(f"| {address(a)} | {label} | " + " | ".join(f"{v:,}" for v in values) + " |")
        print()
    print("Class names", dict(categories))
    print("Same-shape method positions", dict(methods))
    print("Registrations", dict(Counter(row[6] for row in bindings)))
    print("Registration keys", dict(Counter(row[6] for row in bindings if row[3] == 1)))
    print("Callback pairs", dict(Counter(row[2] for row in callbacks)))
    print("Additional callback bodies", dict(Counter(row[3] for row in callbacks if row[2] == "additional")))
    print("Direct dependency distances", dict(sorted(Counter(dist.values()).items())))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("online", type=Path, help="GT4 Online US flat program or loaded EE RAM")
    parser.add_argument("tt", type=Path, help="TT US flat program or loaded EE RAM")
    parser.add_argument("online_index", type=Path, help="Online analyzer db.json")
    parser.add_argument("tt_index", type=Path, help="TT analyzer db.json")
    parser.add_argument("pairs", type=Path, help="compare_programs.py beta --pairs report")
    parser.add_argument("--out", type=Path, help="private output directory for the five detailed TSV files")
    args = parser.parse_args()
    try:
        images = programs.read_image(args.online, "beta"), programs.read_image(args.tt, "tt")
        online, old = index(args.online_index, "beta")
        tt, new = index(args.tt_index, "tt")
        pairs = read_pairs(args.pairs, online, tt, images)
        report(online, tt, pairs, old, new, images, args.out)
    except (OSError, ValueError, IndexError, KeyError, TypeError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
