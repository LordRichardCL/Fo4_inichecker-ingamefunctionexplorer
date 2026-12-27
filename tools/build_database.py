#!/usr/bin/env python3
"""Builds data/fo4_functions.bin and data/fo4_settings.tsv from a clone of momusdigital/f4_decomp.

    python3 tools/build_database.py /path/to/f4_decomp

Needs Python 3.10+ and llvm-undname (part of LLVM) on PATH. Only facts about the program are written out: names,
addresses, sizes, which function refers to which, and which settings are read. No decompiled code is copied.
"""
import argparse, bisect, collections, json, re, shutil, struct, subprocess, sys
from pathlib import Path

BASE = 0x140000000
INI_COLLECTION, PREF_COLLECTION = 0x145EDB528, 0x145B5BE58
HEAP, HEAP_STATE = 0x1438CC980, 0x1438CCE00
# Start-up code that constructs global objects, and exit code that destroys them. A setting that is only touched here
# is created and destroyed but never used.
STATIC_INIT = range(0x14299F000, 0x142C17000)
DATA = range(0x143600000, 0x146B00000)
SETTING_SIZE = 0x18
IMAGE_VERSION = 1

# Findings that needed a person to read the code. status, note.
REVIEWED = {
    "iNumHWThreads:General": ("none", "The game raises this to at least 4 when it starts and then never uses the "
                              "number. Changing it does nothing."),
    "iPreloadSizeLimit:General": ("limited", "Only used by the video player: videos smaller than this are loaded in one "
                                  "go. It has no effect on loading areas or on stutter."),
}
# Read through a different-looking expression in the source, confirmed by hand.
KNOWN_READ = {"fVATSWaitIntroDelay:VATS"}

MARK = re.compile(r"^// @f4 (0x[0-9a-fA-F]+).*$", re.M)
NAMESPACE = re.compile(r"f4m_([0-9a-f]{9})")
WORD = re.compile(r"\w+")
QUOTED_KEY = re.compile(r'"([abcfhirsuS][A-Za-z][\w ]*:[A-Za-z][\w. ]*)"')
INIT_COMMENT = re.compile(r"initializer (?:for|of) '?`?([abcfhirsuS][A-Z0-9]\w+)'?")
DECLARATION = re.compile(r'SettingT<\s*(\w+)\s*>\s*(\w+)\s*(?:\(|=\s*SettingT<\w+>\()\s*"([^"]+)"\s*,\s*([^;]*?)\)\s*;')


def addresses(value):
    return [int(v, 16) for v in (value if isinstance(value, list) else [value])]


class Program:
    def __init__(self, root: Path):
        self.size, self.symbol, self.source, self.line, self.body = {}, {}, {}, {}, {}
        self.refs = collections.defaultdict(set)      # function -> addresses it refers to
        self.users = collections.defaultdict(set)     # address -> functions that refer to it
        self.symbol_types = collections.defaultdict(set)   # (function, address) -> decorated names
        self.file_refs = []                           # (address, decorated name, functions in the file)
        for path in sorted((root / "build/units").glob("*.json")):
            for unit in json.loads(path.read_text())["units"]:
                self.add_unit(root, unit)

    def add_unit(self, root, unit):
        text = (root / unit["source"]).read_text(errors="replace")
        marks = list(MARK.finditer(text))
        spans = {}
        for i, m in enumerate(marks):
            end = marks[i + 1].start() if i + 1 < len(marks) else len(text)
            spans[int(m.group(1), 16)] = (text[m.start():end], text.count("\n", 0, m.start()) + 1)
        owned = [int(f["address"], 16) for f in unit["functions"]]
        for f, a in zip(unit["functions"], owned):
            body, line = spans.get(a, (text, 1))
            self.size[a], self.symbol[a], self.source[a] = f["size"], f["symbol"], unit["source"]
            self.line[a], self.body[a] = line, body
        words = None
        for name, value in unit.get("symbols", {}).items():
            for target in addresses(value):
                self.file_refs.append((target, name, owned))
                m = NAMESPACE.search(name)
                if m:
                    self.link(int(m.group(1), 16), target, name)
                elif len(owned) == 1:
                    self.link(owned[0], target, name)
                else:
                    # A name without a per-function namespace: give it to the functions whose text mentions it.
                    if words is None:
                        words = {a: set(WORD.findall(self.body[a])) for a in owned}
                    ids = [w for w in WORD.findall(name) if len(w) > 3 and not w.isupper()] or [name.lstrip("?_")]
                    key = ids[0].removeprefix("_imp_").removeprefix("__imp_")
                    for a in owned:
                        if ids[0] in words[a] or key in words[a]:
                            self.link(a, target, name)

    def link(self, function, target, name):
        self.refs[function].add(target)
        self.users[target].add(function)
        self.symbol_types[function, target].add(name)


def readable_names(program):
    tool = shutil.which("llvm-undname") or shutil.which("llvm-undname-18")
    if not tool:
        sys.exit("llvm-undname was not found. Install LLVM first.")
    order = sorted(program.symbol)
    flags = ["--no-access-specifier", "--no-calling-convention", "--no-member-type", "--no-return-type"]
    # Echoed input, result, blank line. Failures print only the input, so read by matching the echo.
    out = subprocess.run([tool, *flags], input="\n".join(program.symbol[a] for a in order) + "\n",
                         capture_output=True, text=True).stdout.split("\n")
    result, i = {}, 0
    for a in order:
        symbol = program.symbol[a]
        while i < len(out) and out[i] != symbol:
            i += 1
        i += 1
        plain = out[i] if i < len(out) and out[i] and not out[i].startswith("?") else symbol
        result[a] = tidy(plain, a)
    return result


def tidy(name, address):
    """Drops the decomp's per-address scaffolding and gives unnamed functions an empty last part."""
    name = NAMESPACE.sub("", name).replace("`anonymous namespace'::", "").replace("?A0x::", "")
    name = re.sub(r"\b(class|struct|union|enum) ", "", name)
    while "::::" in name:
        name = name.replace("::::", "::")
    name = re.sub(r"(?<![\w>])::", "", name)
    name = re.sub(r"(?<=\w)_14[0-9a-f]{7}\b", "", name).replace("(void)", "()").replace("__cdecl ", "")
    name = name.replace("unsigned __int64", "uint64").replace("unsigned int", "uint").replace("__int64", "int64")
    name = re.sub(r"`dynamic initializer for '(.*?)''", r"[start-up] \1", name)
    name = re.sub(r"`dynamic atexit destructor for '(.*?)''", r"[exit] \1", name)
    head, paren, tail = name.partition("(")
    placeholder = f"FUN_{address:x}"
    if head.split("::")[-1].split("<")[0] in (placeholder, "FUN", "fn", "f4"):
        scope = "::".join(head.split("::")[:-1])
        if re.fullmatch(r"(Object|Obj|Cls|FUN|Owner|Arg\d*|Struct|Holder|Self|Target|State|Data|Cls_\w*)?", scope):
            return ""                        # shown as sub_<address>
        return f"{scope}::sub_{address - BASE:X}{paren}{tail}"[:240]
    return name[:240]


def write_functions(program, names, commit, path):
    order = sorted(program.symbol)
    index = {a: i for i, a in enumerate(order)}
    files = sorted({program.source[a] for a in order})
    file_index = {f: i for i, f in enumerate(files)}
    blob, offsets = bytearray(b"\0"), []
    for a in order:
        if names[a]:
            offsets.append(len(blob))
            blob += names[a].encode("utf-8") + b"\0"
        else:
            offsets.append(0)
    file_blob = b"".join(f.encode() + b"\0" for f in files)
    starts, calls = [0], []
    for a in order:
        calls += sorted(index[t] for t in program.refs[a] if t in index and t != a)
        starts.append(len(calls))
    n = len(order)
    with open(path, "wb") as out:
        out.write(struct.pack("<4sIIIIII40s", b"F4FX", IMAGE_VERSION, n, len(calls), len(files), len(blob),
                              len(file_blob), commit.encode()))
        out.write(struct.pack(f"<{n}I", *(a - BASE for a in order)))
        out.write(struct.pack(f"<{n}I", *(program.size[a] for a in order)))
        out.write(struct.pack(f"<{n}I", *offsets))
        out.write(struct.pack(f"<{n}I", *(file_index[program.source[a]] for a in order)))
        out.write(struct.pack(f"<{n}I", *(program.line[a] for a in order)))
        out.write(struct.pack(f"<{n + 1}I", *starts))
        out.write(struct.pack(f"<{len(calls)}I", *calls))
        out.write(blob)
        out.write(file_blob)
    named = sum(1 for a in order if names[a] and "sub_" not in names[a])
    print(f"functions: {n}, named: {named}, references: {len(calls)}")


def write_tables(program, path):
    """Where each class's table of virtual functions is. The functions in it are read from the running game."""
    symbols = collections.defaultdict(set)
    for target, name, _ in program.file_refs:
        if name.startswith("??_7"):
            symbols[target].add(name)
    order = sorted(symbols)
    # Several names can mean the same table; the shortest is the least decorated.
    chosen = [min(symbols[a], key=lambda s: (len(NAMESPACE.sub("", s)), s)) for a in order]
    tool = shutil.which("llvm-undname") or shutil.which("llvm-undname-18")
    lines = subprocess.run([tool], input="\n".join(chosen) + "\n", capture_output=True, text=True).stdout.split("\n")
    plain = {lines[i]: lines[i + 1] for i in range(len(lines) - 1) if lines[i].startswith("??_7")}
    written = 0
    with open(path, "w", encoding="utf-8", newline="\n") as out:
        out.write("# Tables of virtual functions in Fallout4.exe 1.10.163: offset, class.\n")
        for a, symbol in zip(order, chosen):
            name = plain.get(symbol, "")
            if "::`vftable'" not in name:
                continue
            base = re.search(r"\{for `(.*)'\}", name)
            name = tidy(name.split("::`vftable'")[0].removeprefix("const "), a)
            if base:
                name += " (as " + tidy(base.group(1), a) + ")"
            out.write(f"{a - BASE:X}\t{name[:200]}\n")
            written += 1
    print("class tables:", written)


def collect_settings(program):
    settings = {}                                     # address -> dict
    for a, body in program.body.items():
        if "SettingT<" not in body:
            continue
        for collection, variable, key, default in DECLARATION.findall(body):
            if collection == "GameSettingCollection":
                continue
            found = {t for t in program.refs[a]
                     if any(s.startswith(f"?{variable}@") for s in program.symbol_types[a, t])}
            if len(found) == 1:
                s = settings.setdefault(found.pop(), dict(key=key, default=default.strip(), prefs=False, own=set()))
                s["own"].add(a)
                s["prefs"] |= "Pref" in collection
    # Settings whose source was written out by hand: they register with a collection during start-up.
    unresolved = 0
    for a in sorted(program.users[INI_COLLECTION] | program.users[PREF_COLLECTION]):
        if a not in STATIC_INIT:
            continue
        objects = sorted(t for t in program.refs[a]
                         if t in DATA and t not in (INI_COLLECTION, PREF_COLLECTION, HEAP, HEAP_STATE))
        starts = [t for i, t in enumerate(objects) if i == 0 or t - objects[i - 1] >= SETTING_SIZE]
        if any(t in settings and a in settings[t]["own"] for t in starts):
            continue
        if len(starts) != 1:
            unresolved += 1
            continue
        body, target = program.body[a], starts[0]
        m = QUOTED_KEY.search(body) or INIT_COMMENT.search(body)
        types = " ".join(program.symbol_types[a, target])
        if "VINIPref" in types or "VINISetting" in types:
            prefs = "VINIPref" in types
        else:
            prefs = PREF_COLLECTION in program.refs[a] and INI_COLLECTION not in program.refs[a]
        s = settings.setdefault(target, dict(key=m.group(1) if m else "", default="", prefs=prefs, own=set()))
        s["own"].add(a)
    return settings, unresolved


def write_settings(program, settings, commit, path):
    keys = sorted(settings)
    owner = lambda x: (i := bisect.bisect_right(keys, x) - 1) >= 0 and x < keys[i] + SETTING_SIZE and keys[i]
    literal, contradicted = set(), set()
    for target, name, functions in program.file_refs:
        s = owner(target)
        if not s:
            continue
        # The compiler can share a setting's default value as a constant; that hides a real read behind a literal.
        if name.startswith("__real"):
            literal.add(s)
        elif any(f not in STATIC_INIT for f in functions):
            contradicted.add(s)
    counts, names, rows = collections.Counter(), collections.Counter(settings[s]["key"] for s in keys), []
    for a in keys:
        s = settings[a]
        readers = sorted({f for t in range(a, a + SETTING_SIZE) for f in program.users.get(t, ()) if f not in STATIC_INIT})
        key = s["key"] if names[s["key"]] <= 2 and (":" in s["key"] or names[s["key"]] == 1) else ""
        status, note = ("read" if readers else "none"), ""
        if not readers and (a in literal or key in KNOWN_READ):
            status = "read"
        elif not readers and a in contradicted:
            status = "unsure"
        if key in REVIEWED:
            status, note = REVIEWED[key]
        counts[status] += 1
        rows.append((key, f"{a - BASE:X}", "prefs" if s["prefs"] else "ini", status, s["default"].strip('"') if s["default"].startswith('"') else s["default"].rstrip("fu") if re.fullmatch(r"-?[\d.]+(e-?\d+)?[fu]?", s["default"]) else s["default"],
                     ",".join(f"{r - BASE:X}" for r in readers), note))
    rows.sort(key=lambda r: (r[0].partition(":")[2].lower(), r[0].lower(), r[1]))
    with open(path, "w", encoding="utf-8", newline="\n") as out:
        out.write(f"# Fallout 4 1.10.163 INI settings, from f4_decomp {commit}. Built by tools/build_database.py; do not edit.\n")
        out.write("# key\toffset\tcollection\tuse\tdefault\treaders\tnote\n")
        for r in rows:
            out.write("\t".join(c.replace("\t", " ").replace("\n", "\\n").replace("\r", "") for c in r) + "\n")
    print("settings:", len(rows), dict(counts), "without a confirmed name:", sum(1 for r in rows if not r[0]))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("decomp", type=Path)
    parser.add_argument("--out", type=Path, default=Path(__file__).resolve().parent.parent / "data")
    args = parser.parse_args()
    commit = subprocess.run(["git", "-C", args.decomp, "rev-parse", "HEAD"], capture_output=True, text=True,
                            check=True).stdout.strip()
    program = Program(args.decomp)
    args.out.mkdir(exist_ok=True)
    probes = json.loads((args.decomp / "build/image_check.json").read_text())["probes"]
    with open(args.out / "fo4_fingerprints.tsv", "w", encoding="utf-8", newline="\n") as out:
        out.write("# Samples of Fallout4.exe 1.10.163's code: offset, size, SHA-256.\n")
        for p in probes:
            out.write(f"{int(p['address'], 16) - BASE:X}\t{p['size']}\t{p['sha256']}\n")
    write_functions(program, readable_names(program), commit, args.out / "fo4_functions.bin")
    write_tables(program, args.out / "fo4_tables.tsv")
    settings, unresolved = collect_settings(program)
    print("start-up functions that register more than one object and were skipped:", unresolved)
    write_settings(program, settings, commit, args.out / "fo4_settings.tsv")


if __name__ == "__main__":
    main()
