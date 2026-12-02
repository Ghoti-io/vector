#!/usr/bin/env python3
#
# The text-diff gate: the text layout's output, compared with a frozen reference, every difference classified.
#
#   gate.py check    --dump TEXT_DUMP --out DIR   dump every case, compare with tests/ref-text, require each difference to be classified
#   gate.py update   --dump TEXT_DUMP --out DIR --reason TEXT   write the reference (never done by `check`)
#   gate.py selftest                              show the comparison failing on planted differences, and passing on its controls
#
# The reference is tests/ref-text/<set>/<case>.txt for each case of each set, and tests/ref-text/INDEX.tsv, which lists every file with its
# SHA-256 and records the commit the reference was made at. The classification file, tests/ref-text/classify.tsv, is the only way a
# difference between the reference and the current output is accepted; see tests/ref-text/README.md for its format.
#
# The sets:
#   cases   tests/data/text-diff/cases, one SVG for each behaviour the manifest names (the manifest accounts for every one)
#   lower   every other SVG under tests/data that has text in it
#   resvg   every SVG of the conformance corpus (third_party/resvg-tests) that has text in it; SKIPPED, and counted, when the corpus is
#           not fetched (a failure with GHOTI_ORACLE_REQUIRED=1)
#
# Copyright 2026 by Corey Pennycuff

import argparse
import fnmatch
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REF = os.path.join(ROOT, "tests", "ref-text")
MANIFEST = os.path.join(ROOT, "tests", "data", "text-diff", "MANIFEST.tsv")
GAPS = os.path.join(ROOT, "tests", "data", "text-diff", "GAPS.tsv")
CASES_DIR = os.path.join(ROOT, "tests", "data", "text-diff", "cases")
CORPUS = os.path.join(ROOT, "third_party", "resvg-tests")

TEST_ALIASES = ["sans-serif=Vector Test", "serif=Vector Test"]
CORPUS_ALIASES = ["serif=Noto Serif", "sans-serif=Noto Sans", "cursive=Yellowtail", "fantasy=Sedgwick Ave Display", "monospace=Noto Mono"]

KINDS = ("meta", "diag", "face", "text", "line", "glyph", "piece", "pg")


def has_text(path):
    with open(path, "rb") as f:
        return b"<text" in f.read()


def find_files(top, rel_to, pattern_dirs=None):
    found = []
    for base, dirs, files in os.walk(top):
        dirs.sort()
        for name in sorted(files):
            if name.endswith(".svg"):
                found.append(os.path.join(base, name))
    return found


def case_id(path, root):
    rel = os.path.relpath(path, root).replace(os.sep, "/")
    return rel[:-4] if rel.endswith(".svg") else rel


def set_definitions():
    """(name, root, files, fonts, aliases, extra dump flags, available) for each set, in a fixed order."""
    defs = []
    cases = [f for f in find_files(CASES_DIR, CASES_DIR)]
    defs.append(("cases", CASES_DIR, cases, [os.path.join(ROOT, "tests", "data", "fonts"), os.path.join(ROOT, "tests", "data", "text-diff", "fonts")],
                 TEST_ALIASES, [], True))
    data = os.path.join(ROOT, "tests", "data")
    lower = [f for f in find_files(data, data) if not f.startswith(os.path.join(data, "text-diff") + os.sep) and has_text(f)]
    defs.append(("lower", data, lower, [os.path.join(data, "fonts")], TEST_ALIASES, [], True))
    corpus_ok = os.path.isdir(os.path.join(CORPUS, "tests")) and os.path.isdir(os.path.join(CORPUS, "fonts"))
    corpus = [f for f in find_files(os.path.join(CORPUS, "tests"), CORPUS) if has_text(f)] if corpus_ok else []
    defs.append(("resvg", CORPUS, corpus, [os.path.join(CORPUS, "fonts")], CORPUS_ALIASES, ["--resvg"], corpus_ok))
    return defs


# ----------------------------------------------------------------------------- the manifest

class Failure(Exception):
    pass


def read_manifest(path):
    """The rows of the manifest, checked for form. Returns [(case, gap, what, change, why, status)]."""
    rows = []
    seen = set()
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            cells = line.split("\t")
            if len(cells) != 6:
                raise Failure("%s:%d: a row has %d cells, not 6 (case, gap, what, change, why, status)" % (path, n, len(cells)))
            case, gap, what, change, why, status = cells
            if not re.fullmatch(r"[a-z0-9][a-z0-9-]*", case):
                raise Failure("%s:%d: the case name %r is not lower case words joined by hyphens" % (path, n, case))
            if case in seen:
                raise Failure("%s:%d: the case %s is listed twice" % (path, n, case))
            seen.add(case)
            if change not in ("yes", "no", "unknown"):
                raise Failure("%s:%d: %s: the expected change is %r, not yes, no or unknown" % (path, n, case, change))
            if status not in ("RUN", "BLOCKED"):
                raise Failure("%s:%d: %s: the status is %r, not RUN or BLOCKED" % (path, n, case, status))
            if not gap or not what.strip() or not why.strip():
                raise Failure("%s:%d: %s: the gap, what and why cells must all say something" % (path, n, case))
            rows.append((case, gap, what, change, why, status))
    return rows


def read_gaps(path):
    ids = set()
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            cells = line.split("\t")
            if len(cells) != 2 or not cells[1].strip() or cells[0] in ids:
                raise Failure("%s:%d: a row is an id (not listed before) and what it is, tab separated" % (path, n))
            ids.add(cells[0])
    return ids


def check_manifest(path, cases_dir, gaps_path=None):
    """Every row is accounted for: a RUN row has its SVG, a BLOCKED row has none, no SVG lacks a row, and every gap id is one the gap table has.
    Returns (run, blocked)."""
    rows = read_manifest(path)
    if gaps_path:
        ids = read_gaps(gaps_path)
        unknown = sorted({r[1] for r in rows} - ids)
        if unknown:
            raise Failure("the manifest names gap ids that %s does not list: %s" % (gaps_path, ", ".join(unknown)))
    on_disk = set()
    for name in os.listdir(cases_dir):
        if name.endswith(".svg"):
            on_disk.add(name[:-4])
        else:
            raise Failure("%s: %s is not an SVG: nothing else is a case" % (cases_dir, name))
    run = {r[0] for r in rows if r[5] == "RUN"}
    blocked = {r[0] for r in rows if r[5] == "BLOCKED"}
    problems = []
    for c in sorted(run - on_disk):
        problems.append("%s is a RUN row of the manifest and has no SVG" % c)
    for c in sorted(blocked & on_disk):
        problems.append("%s is BLOCKED in the manifest and has an SVG (run it, or remove the file)" % c)
    for c in sorted(on_disk - run - blocked):
        problems.append("%s.svg is in no row of the manifest" % c)
    if problems:
        raise Failure("the manifest does not account for the cases:\n  " + "\n  ".join(problems))
    return len(run), len(blocked)


# ----------------------------------------------------------------------------- parsing a dump

FIELD = re.compile(r'([A-Za-z_][A-Za-z_0-9]*)=("[^"]*"|\S*)')


def parse_dump(text, name):
    """{(text index or '-', kind, index): {field: value}} for a dump; every line is a record."""
    records = {}
    current = "-"
    for n, line in enumerate(text.split("\n"), 1):
        if not line:
            continue
        head, _, rest = line.partition(" ")
        if head in ("diag", "face", "line", "glyph", "piece", "pg", "text"):
            index, _, fields = rest.partition(" ")
            kind = head
            if kind == "text":
                current = "T" + index
            key = ("-" if kind in ("diag", "face") else current, kind, index)
        else:
            # a header line: `case x`, `set x`, `load ok`, `lower ok`, `diagnostics N dropped=D`, `faces N`, `texts N`, `text-diff 1`
            index = head
            fields = rest
            kind = "meta"
            key = ("-", "meta", head)
        rec = {}
        for m in FIELD.finditer(fields):
            rec[m.group(1)] = m.group(2)
        leftover = FIELD.sub("", fields).split()
        if leftover:
            rec["_"] = " ".join(leftover)
        if key in records:
            raise Failure("%s:%d: the record %s is written twice" % (name, n, "/".join(key)))
        records[key] = rec
    return records


def number_list(value):
    """The numbers of a field (one or a comma separated list), or None when it is not made of numbers."""
    out = []
    for part in value.split(","):
        try:
            if part in ("nan", "inf", "-inf"):
                return None
            out.append(float(part))
        except ValueError:
            return None
    return out


class Difference:
    __slots__ = ("case", "text", "kind", "index", "field", "ref", "new", "delta")

    def __init__(self, case, key, field, ref, new):
        self.case = case
        self.text, self.kind, self.index = key
        self.field = field
        self.ref = ref
        self.new = new
        self.delta = None
        if ref is not None and new is not None:
            a, b = number_list(ref), number_list(new)
            if a is not None and b is not None and len(a) == len(b):
                self.delta = max([abs(x - y) for x, y in zip(a, b)] or [0.0])

    def describe(self):
        where = "%s %s:%s" % (self.text, self.kind, self.index)
        if self.field is None:
            return "%s: %s" % (where, "missing from the output" if self.new is None else "not in the reference")
        if self.delta is not None:
            return "%s %s: reference %s, output %s (differ by %.6g)" % (where, self.field, self.ref, self.new, self.delta)
        return "%s %s: reference %s, output %s" % (where, self.field, self.ref, self.new)


def compare_dumps(case, ref_text, new_text):
    ref = parse_dump(ref_text, case + " (reference)")
    new = parse_dump(new_text, case + " (output)")
    diffs = []
    for key in list(ref) + [k for k in new if k not in ref]:
        if key not in new:
            diffs.append(Difference(case, key, None, "present", None))
        elif key not in ref:
            diffs.append(Difference(case, key, None, None, "present"))
        else:
            a, b = ref[key], new[key]
            for field in list(a) + [f for f in b if f not in a]:
                if a.get(field) != b.get(field):
                    diffs.append(Difference(case, key, field, a.get(field), b.get(field)))
    return diffs


# ----------------------------------------------------------------------------- the classification

class Entry:
    def __init__(self, line_no, case, selector, rule, tolerance, why, date):
        self.line_no = line_no
        self.case, self.selector, self.rule, self.why, self.date = case, selector, rule, why, date
        self.tolerance = None if tolerance == "any" else float(tolerance)
        self.matched = 0
        self.text = self.kind = self.index = self.field = None
        if selector != "*":
            m = re.fullmatch(r"(?:(T\d+)/)?(%s)(?::([0-9.]+))?(?:\.([A-Za-z_0-9]+))?" % "|".join(KINDS), selector)
            if not m:
                raise Failure("classify.tsv:%d: the selector %r is not * or [Tn/]kind[:index][.field], kind one of %s" % (line_no, selector, ", ".join(KINDS)))
            self.text, self.kind, self.index, self.field = m.groups()

    def covers(self, d):
        if not fnmatch.fnmatchcase(d.case, self.case):
            return False
        if self.selector != "*":
            if self.kind != d.kind or (self.text and self.text != d.text) or (self.index is not None and self.index != d.index):
                return False
            if self.field is not None and self.field != d.field:
                return False
        if self.tolerance is not None:
            # a tolerance accepts numeric differences up to it, and nothing else
            return d.delta is not None and d.delta <= self.tolerance
        return True


def read_classification(path):
    entries = []
    if not os.path.exists(path):
        raise Failure("%s does not exist (an empty classification is a file with only comments)" % path)
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line.strip() or line.startswith("#"):
                continue
            cells = line.split("\t")
            if len(cells) != 6:
                raise Failure("classify.tsv:%d: an entry has %d cells, not 6 (case, selector, rule, tolerance, justification, date)" % (n, len(cells)))
            case, selector, rule, tolerance, why, date = cells
            if not case or not rule or not why.strip():
                raise Failure("classify.tsv:%d: the case, rule and justification must all be there" % n)
            if tolerance != "any":
                try:
                    if not (float(tolerance) >= 0):
                        raise ValueError
                except ValueError:
                    raise Failure("classify.tsv:%d: the tolerance %r is not `any` or a number of at least 0" % (n, tolerance))
            if not re.fullmatch(r"\d{4}-\d{2}-\d{2}", date):
                raise Failure("classify.tsv:%d: the date %r is not YYYY-MM-DD" % (n, date))
            entries.append(Entry(n, case, selector, rule, tolerance, why, date))
    return entries


# ----------------------------------------------------------------------------- the reference

def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        h.update(f.read())
    return h.hexdigest()


def read_index(path):
    """(header, {(set, case): sha256}) of the reference index."""
    if not os.path.exists(path):
        raise Failure("%s does not exist: there is no reference (tools/text-diff/gate.py update writes it)" % path)
    header = {}
    files = {}
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            cells = line.split("\t")
            if cells[0] == "file":
                if len(cells) != 4:
                    raise Failure("%s:%d: a file row has %d cells, not 4" % (path, n, len(cells)))
                files[(cells[1], cells[2])] = cells[3]
            else:
                header[cells[0]] = "\t".join(cells[1:])
    return header, files


def check_reference_files(ref_dir, files):
    """The reference on disk is the reference the index lists, byte for byte: nothing edited, added or lost by hand."""
    problems = []
    on_disk = set()
    for base, _, names in os.walk(ref_dir):
        for name in names:
            if name.endswith(".txt") and os.path.relpath(base, ref_dir) != ".":
                rel = os.path.relpath(os.path.join(base, name), ref_dir).replace(os.sep, "/")
                set_name, _, case = rel[:-4].partition("/")
                on_disk.add((set_name, case))
    for key in sorted(set(files) - on_disk):
        problems.append("the index lists %s/%s and the file is not there" % key)
    for key in sorted(on_disk - set(files)):
        problems.append("%s/%s.txt is in the reference directory and not in the index" % key)
    for key in sorted(set(files) & on_disk):
        if sha256(os.path.join(ref_dir, key[0], key[1] + ".txt")) != files[key]:
            problems.append("%s/%s.txt is not what the index recorded (the reference was edited by hand; regenerate it with `update`, which says why)" % key)
    if problems:
        raise Failure("the reference is not what its index says:\n  " + "\n  ".join(problems[:40]) + ("\n  ... and %d more" % (len(problems) - 40) if len(problems) > 40 else ""))


# ----------------------------------------------------------------------------- the comparison

class Result:
    def __init__(self):
        self.cases = {}          # set -> number of cases compared
        self.identical = 0
        self.classified = 0      # cases whose every difference is accepted by an entry
        self.unclassified = 0    # cases with a difference nothing accepts
        self.differences = 0
        self.accepted = 0
        self.unaccepted = []     # [Difference]
        self.stale = []          # [Entry] that matched nothing
        self.unchecked = []      # [Entry] that matched nothing and name a case of a set that was not compared
        self.blocked = 0
        self.skipped = {}        # set -> number of reference cases not compared
        self.problems = []       # messages that fail the gate on their own
        self.entries = 0         # classification entries read

    @property
    def ok(self):
        return not (self.unaccepted or self.stale or self.problems)


def compare_sets(ref_dir, out_dir, index_files, entries, compared_sets):
    """Compare each case of the sets in `compared_sets` ({name: [case ids]} from the code's side) with the reference, through `entries`."""
    r = Result()
    for set_name, cases in compared_sets.items():
        reference_cases = sorted(c for (s, c) in index_files if s == set_name)
        for c in sorted(set(cases) - set(reference_cases)):
            r.problems.append("%s/%s is a case with no reference (a new case needs the reference regenerated, which says why)" % (set_name, c))
        for c in sorted(set(reference_cases) - set(cases)):
            r.problems.append("%s/%s has a reference and is no longer a case (the reference is regenerated when a case goes)" % (set_name, c))
        r.cases[set_name] = len(cases)
        for c in sorted(set(cases) & set(reference_cases)):
            ref_path = os.path.join(ref_dir, set_name, c + ".txt")
            new_path = os.path.join(out_dir, set_name, c + ".txt")
            if not os.path.exists(new_path):
                r.problems.append("%s/%s: the dump produced no output for it" % (set_name, c))
                continue
            with open(ref_path, encoding="utf-8") as f:
                ref_text = f.read()
            with open(new_path, encoding="utf-8") as f:
                new_text = f.read()
            if ref_text == new_text:
                r.identical += 1
                continue
            diffs = compare_dumps(set_name + "/" + c, ref_text, new_text)
            if not diffs:
                # the texts differ and no record does: a difference the parser cannot see is a bug in the comparison
                r.problems.append("%s/%s: the files differ and the comparison finds no difference (the dump has a line the parser does not read)" % (set_name, c))
                continue
            r.differences += len(diffs)
            bad = 0
            for d in diffs:
                hit = False
                for e in entries:
                    if e.covers(d):
                        e.matched += 1
                        hit = True
                if hit:
                    r.accepted += 1
                else:
                    r.unaccepted.append(d)
                    bad += 1
            if bad:
                r.unclassified += 1
            else:
                r.classified += 1
    # An entry for a case of a set that was not compared (the conformance corpus, when it is not fetched) cannot be judged: it is not stale, and the
    # summary says the set was skipped.
    skipped = ["%s/%s" % (s, c) for (s, c) in index_files if s not in compared_sets]
    unmatched = [e for e in entries if e.matched == 0]
    r.unchecked = [e for e in unmatched if any(fnmatch.fnmatchcase(case, e.case) for case in skipped)]
    r.stale = [e for e in unmatched if e not in r.unchecked]
    return r


def report(r, out=sys.stdout, limit=12):
    total = sum(r.cases.values())
    parts = ", ".join("%s %d" % (k, v) for k, v in r.cases.items())
    print("check-text-diff: %d cases compared (%s): %d identical, %d classified, %d unclassified; %d blocked in the manifest%s" % (
        total, parts, r.identical, r.classified, r.unclassified, r.blocked,
        "; SKIPPED %s" % ", ".join("%s (%d reference cases not compared)" % kv for kv in r.skipped.items()) if r.skipped else ""), file=out)
    print("check-text-diff: %d differences, %d accepted by the classification, %d unaccepted; %d classification entries, %d stale" % (
        r.differences, r.accepted, len(r.unaccepted), r.entries, len(r.stale)), file=out)
    if r.unchecked:
        print("check-text-diff: %d classification entries name cases of a set that was not compared, and were not checked" % len(r.unchecked), file=out)
    for p in r.problems:
        print("check-text-diff: FAIL: " + p, file=out)
    shown = {}
    for d in r.unaccepted:
        shown[d.case] = shown.get(d.case, 0) + 1
        if shown[d.case] <= limit:
            print("check-text-diff: UNCLASSIFIED %s: %s" % (d.case, d.describe()), file=out)
        elif shown[d.case] == limit + 1:
            print("check-text-diff: UNCLASSIFIED %s: ... and more (classify the case as a whole with selector *, or fix the cause)" % d.case, file=out)
    for e in r.stale:
        print("check-text-diff: STALE classify.tsv:%d (%s, %s, rule %s) matches no difference: the code no longer differs there, so the entry is removed" % (
            e.line_no, e.case, e.selector, e.rule), file=out)
    if r.unaccepted:
        print("check-text-diff: to accept a difference, add a line to tests/ref-text/classify.tsv: case, selector, rule, tolerance (any or a number), justification, date", file=out)


# ----------------------------------------------------------------------------- the dump

def run_dump(dump, out_dir, definitions, only=None):
    """Dump every available set into out_dir/<set>/. Returns {set: [case ids]}."""
    shutil.rmtree(out_dir, ignore_errors=True)
    produced = {}
    for name, root, files, fonts, aliases, flags, available in definitions:
        if only is not None and name not in only:
            continue
        if not available:
            continue
        cmd = [dump, "--out", os.path.join(out_dir, name), "--root", root, "--set", name]
        for d in fonts:
            cmd += ["--fonts", d]
        for a in aliases:
            cmd += ["--alias", a]
        cmd += flags
        cmd += files
        proc = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if proc.returncode != 0:
            raise Failure("the dump of the %s set failed (exit %d):\n%s" % (name, proc.returncode, proc.stdout[-3000:]))
        produced[name] = [case_id(f, root) for f in files]
    return produced


def shuffled_definitions(definitions, work):
    """The same sets with every font file copied under a name that sends the directory listing in another order (a hash of the name leads it).
    A character that more than one face has, found by a fallback that names no family, is taken from the first of them in the listing, so a
    dump that depends on the order the fonts are found in differs between two hosts; a case that does shows here, on one."""
    out = []
    for name, root, files, fonts, aliases, flags, available in definitions:
        copies = []
        for i, directory in enumerate(fonts if available else []):  # a set that is not available (no corpus) has no fonts to copy
            dst = os.path.join(work, name, str(i))
            shutil.rmtree(dst, ignore_errors=True)
            os.makedirs(dst)
            for fn in sorted(os.listdir(directory)):
                lead = hashlib.sha256(("shuffle" + fn).encode()).hexdigest()[:6]
                shutil.copy(os.path.join(directory, fn), os.path.join(dst, lead + "-" + fn))
            copies.append(dst)
        out.append((name, root, files, copies, aliases, flags, available))
    return out


def check_order_independence(dump, out, definitions):
    """The dump must not depend on the order the fonts are found in: dump again from copies of the fonts listed in another order, and require
    the same bytes. `out` holds the first dump."""
    again = out.rstrip("/") + "-shuffled"
    run_dump(dump, again, shuffled_definitions(definitions, again + "-fonts"))
    shutil.rmtree(again + "-fonts", ignore_errors=True)
    first, second = dict(tree_digest(out)), dict(tree_digest(again))
    shutil.rmtree(again, ignore_errors=True)
    if first != second:
        names = sorted(k for k in set(first) | set(second) if first.get(k) != second.get(k))
        raise Failure("the dump depends on the order the fonts are found in (a character that several faces have is taken from whichever comes first): %s%s" % (
            ", ".join(names[:5]), " and %d more" % (len(names) - 5) if len(names) > 5 else ""))


def tree_digest(top):
    entries = []
    for base, _, names in os.walk(top):
        for name in sorted(names):
            p = os.path.join(base, name)
            entries.append((os.path.relpath(p, top), sha256(p)))
    return sorted(entries)


# ----------------------------------------------------------------------------- commands

def cmd_check(args):
    try:
        run_count, blocked = check_manifest(MANIFEST, CASES_DIR, GAPS)
        entries = read_classification(args.classify or os.path.join(REF, "classify.tsv"))
        header, index_files = read_index(os.path.join(REF, "INDEX.tsv"))
        check_reference_files(REF, index_files)
        definitions = set_definitions()
        produced = run_dump(args.dump, args.out, definitions)
        check_order_independence(args.dump, args.out, definitions)
    except Failure as e:
        print("check-text-diff: FAIL: %s" % e, file=sys.stderr)
        return 1
    r = compare_sets(REF, args.out, index_files, entries, produced)
    r.blocked = blocked
    r.entries = len(entries)
    for name, root, files, fonts, aliases, flags, available in definitions:
        if not available:
            n = sum(1 for (s, _) in index_files if s == name)
            r.skipped[name] = n
            if os.environ.get("GHOTI_ORACLE_REQUIRED") == "1":
                r.problems.append("the %s set needs the conformance corpus, which is not fetched (tools/resvg-tests/fetch.sh), and GHOTI_ORACLE_REQUIRED=1" % name)
    report(r)
    if not r.ok:
        return 1
    print("check-text-diff: the dump is the same with the fonts found in another order")
    print("check-text-diff: ok (reference made at vector %s)" % header.get("vector-commit", "?").split("\t")[0])
    return 0


def git(*a):
    return subprocess.run(["git", "-C", ROOT] + list(a), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)


def cmd_update(args):
    try:
        check_manifest(MANIFEST, CASES_DIR, GAPS)
        definitions = set_definitions()
        if not all(d[6] for d in definitions):
            raise Failure("the conformance corpus is not fetched (tools/resvg-tests/fetch.sh): a reference without its corpus cases would drop them")
        # The code, the tool and the other documents are those of a commit; the cases may be the ones the commit that records the reference
        # adds or changes (a new case and its reference are one change), and nothing else under tests/ref-text is read.
        dirty = git("status", "--porcelain", "--", "src", "include", "tools/text-diff", "Makefile", "tests/data", ":(exclude)tests/data/text-diff").stdout.strip()
        if dirty:
            raise Failure("the code, the tool or the documents the cases are not have uncommitted changes, so the reference would be of no commit:\n%s" % dirty)
        cases_dirty = bool(git("status", "--porcelain", "--", "tests/data/text-diff").stdout.strip())
        commit = git("rev-parse", "HEAD").stdout.strip()
        if not commit:
            raise Failure("cannot read the commit")
        first = run_dump(args.dump, args.out, definitions)
        # The dump must be deterministic: a second run is byte for byte the first, or the reference means nothing.
        second_dir = args.out.rstrip("/") + "-again"
        run_dump(args.dump, second_dir, definitions)
        if tree_digest(args.out) != tree_digest(second_dir):
            raise Failure("two dumps of the same code differ: the dump is not deterministic, so no reference can be made from it")
        shutil.rmtree(second_dir, ignore_errors=True)
    except Failure as e:
        print("text-diff update: FAIL: %s" % e, file=sys.stderr)
        return 1
    for name in ("cases", "lower", "resvg"):
        shutil.rmtree(os.path.join(REF, name), ignore_errors=True)
        shutil.copytree(os.path.join(args.out, name), os.path.join(REF, name))
    rows = []
    for name in ("cases", "lower", "resvg"):
        for c in sorted(first[name]):
            rows.append("file\t%s\t%s\t%s" % (name, c, sha256(os.path.join(REF, name, c + ".txt"))))
    with open(os.path.join(REF, "INDEX.tsv"), "w", encoding="utf-8") as f:
        f.write("# The text-diff reference: every file of tests/ref-text with its SHA-256. Written by tools/text-diff/gate.py update; do not edit.\n")
        f.write("vector-commit\t%s\n" % commit)
        f.write("cases-in-that-commit\t%s\n" % ("no: the cases are those of the commit that records this reference" if cases_dirty else "yes"))
        f.write("reason\t%s\n" % args.reason.replace("\t", " ").replace("\n", " "))
        for row in rows:
            f.write(row + "\n")
    print("text-diff update: wrote %d reference files at vector %s (%s)" % (len(rows), commit, args.reason))
    return 0


# ----------------------------------------------------------------------------- the self test

def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


SAMPLE = """text-diff 1
case s1
set t
load ok
lower ok
diagnostics 1 dropped=0
diag 0 severity=2 code=7 detail=3 line=1 column=2 element=text message="a refusal"
faces 1
face F0 name="Vector Test/Regular" coords=-
texts 1
text 0 element=text#1 layout=0 characters=2 lines=1 glyphs=2 pieces=yes
line 0 from=0 to=2 dropped=0 left=10 width=100 baseline=50 last=1
glyph 0 ch=0 cp=U+0041 id=34 x=10 y=50 size=40 face=F0 adv=24 trail=0 base=50 rotate=0 squeeze=0 cell=10,34,18,58 mark=0 flags=-
glyph 1 ch=1 cp=U+0042 id=35 x=34 y=50 size=40 face=F0 adv=24 trail=0 base=50 rotate=0 squeeze=0 cell=34,58,18,58 mark=0 flags=-
piece 0 kind=run owner=text#1 map=1,0,0,1,0,0 embolden=0 own_color=0 box=10,18,58,58 face=F0 size=40 glyphs=2
pg 0.0 id=34 x=10 y=50
pg 0.1 id=35 x=34 y=50
"""


def selftest():
    failures = []

    def expect(name, condition):
        print("  %s %s" % ("ok  " if condition else "FAIL", name))
        if not condition:
            failures.append(name)

    work = tempfile.mkdtemp(prefix="text-diff-selftest-")
    try:
        def scenario(new_text, entries_text, tweak=None):
            """Compare SAMPLE with `new_text` through the classification `entries_text`; returns (Result or Failure)."""
            shutil.rmtree(work, ignore_errors=True)
            ref_dir, out_dir = os.path.join(work, "ref"), os.path.join(work, "out")
            write(os.path.join(ref_dir, "t", "s1.txt"), SAMPLE)
            if new_text is not None:
                write(os.path.join(out_dir, "t", "s1.txt"), new_text)
            classify = os.path.join(work, "classify.tsv")
            write(classify, entries_text)
            if tweak:
                tweak(ref_dir, out_dir)
            try:
                entries = read_classification(classify)
                index = {("t", "s1"): sha256(os.path.join(ref_dir, "t", "s1.txt"))}
                r = compare_sets(ref_dir, out_dir, index, entries, {"t": ["s1"]})
                r.entries = len(entries)
                return r
            except Failure as e:
                return e

        empty = "# no entries\n"
        r = scenario(SAMPLE, empty)
        expect("control: identical output with an empty classification passes", isinstance(r, Result) and r.ok and r.identical == 1)
        r = scenario(SAMPLE.replace("glyph 1 ch=1 cp=U+0042 id=35 x=34", "glyph 1 ch=1 cp=U+0042 id=35 x=34.5"), empty)
        expect("a glyph moved fails", isinstance(r, Result) and not r.ok and r.unclassified == 1 and any(d.kind == "glyph" and d.field == "x" for d in r.unaccepted))
        r = scenario("".join(l + "\n" for l in SAMPLE.split("\n") if not l.startswith("glyph 1 ") and l), empty)
        expect("a glyph dropped fails", isinstance(r, Result) and not r.ok and any(d.kind == "glyph" and d.field is None for d in r.unaccepted))
        r = scenario(SAMPLE.replace('message="a refusal"', 'message="another refusal"'), empty)
        expect("a diagnostic changed fails", isinstance(r, Result) and not r.ok and any(d.kind == "diag" for d in r.unaccepted))
        r = scenario(SAMPLE.replace("diagnostics 1", "diagnostics 2"), empty)
        expect("a diagnostic count changed fails", isinstance(r, Result) and not r.ok)
        r = scenario(SAMPLE.replace("lines=1", "lines=2").replace("last=1", "last=0"), empty)
        expect("a line changed fails", isinstance(r, Result) and not r.ok and any(d.kind == "line" for d in r.unaccepted))
        r = scenario(None, empty)
        expect("a case with no output fails", isinstance(r, Result) and not r.ok and r.problems)

        moved = SAMPLE.replace("glyph 1 ch=1 cp=U+0042 id=35 x=34", "glyph 1 ch=1 cp=U+0042 id=35 x=34.5")
        entry = "t/s1\tglyph:1.x\tG1\tany\tthe pen is placed from the grid\t2026-12-01\n"
        r = scenario(moved, entry)
        expect("a difference named by an entry (case, selector, rule, date) passes, and counts as classified", isinstance(r, Result) and r.ok and r.classified == 1 and r.unclassified == 0)
        r = scenario(moved, "t/*\tglyph\tG1\t0.5\tgrid\t2026-12-01\n")
        expect("a numeric difference within the entry's tolerance passes (a glob names the case)", isinstance(r, Result) and r.ok)
        r = scenario(moved, "t/s1\tglyph\tG1\t0.4\tgrid\t2026-12-01\n")
        expect("a numeric difference past the tolerance fails, and the entry that did not cover it is stale", isinstance(r, Result) and not r.ok and r.stale and r.unaccepted)
        r = scenario(moved, "t/s1\tglyph:0\tG1\tany\tgrid\t2026-12-01\n")
        expect("an entry for another glyph does not accept the difference", isinstance(r, Result) and not r.ok and r.unaccepted)
        r = scenario(moved, "t/s1\tT0/glyph:1.x\tG1\tany\tgrid\t2026-12-01\n")
        expect("a selector may name the text", isinstance(r, Result) and r.ok)
        r = scenario(moved, "t/s1\t*\tG1\tany\twhole case\t2026-12-01\n")
        expect("a whole-case entry accepts every difference of the case", isinstance(r, Result) and r.ok)
        r = scenario(SAMPLE.replace("x=34 y=50 size=40 face=F0", "x=34 y=50 size=40 face=F1"), "t/s1\tglyph:1\tG1\t1\tgrid\t2026-12-01\n")
        expect("a tolerance does not accept a difference that is not numeric", isinstance(r, Result) and not r.ok)

        r = scenario(SAMPLE, entry)
        expect("STALE: an entry that matches no difference fails", isinstance(r, Result) and not r.ok and len(r.stale) == 1 and r.unclassified == 0)
        r = scenario(moved, entry + "t/s1\tpiece\tG2\tany\tnothing differs there\t2026-12-01\n")
        expect("STALE: one stale entry among live ones fails", isinstance(r, Result) and not r.ok and len(r.stale) == 1)

        # an entry for a set that was not compared is not stale (the corpus is not fetched), and one for a set that was compared still is
        scenario(SAMPLE, empty)
        elsewhere = {("t", "s1"): sha256(os.path.join(work, "ref", "t", "s1.txt")), ("u", "s2"): "0" * 64}
        entries = [Entry(1, "u/*", "*", "G1", "any", "a case of a set that was not run", "2026-12-01")]
        r = compare_sets(os.path.join(work, "ref"), os.path.join(work, "out"), elsewhere, entries, {"t": ["s1"]})
        expect("an entry for a set that was not compared is not stale", not r.stale and r.ok)
        entries = [Entry(1, "t/*", "*", "G1", "any", "a case of a set that was run, with no difference", "2026-12-01")]
        r = compare_sets(os.path.join(work, "ref"), os.path.join(work, "out"), elsewhere, entries, {"t": ["s1"]})
        expect("an entry for a set that was compared and matches nothing is stale even when another set was not run", len(r.stale) == 1 and not r.ok)

        for name, text in [("a bad selector", "t/s1\tglyphs\tG1\tany\tx\t2026-12-01\n"), ("a bad date", "t/s1\tglyph\tG1\tany\tx\t12/01/2026\n"),
                           ("a bad tolerance", "t/s1\tglyph\tG1\tmuch\tx\t2026-12-01\n"), ("a missing justification", "t/s1\tglyph\tG1\tany\t \t2026-12-01\n"),
                           ("too few cells", "t/s1\tglyph\tG1\n")]:
            r = scenario(moved, text)
            expect("%s in the classification is refused" % name, isinstance(r, Failure))

        scenario(SAMPLE, empty)  # leaves the reference directory made
        write(os.path.join(work, "ref", "t", "s1.txt"), SAMPLE + "x\n")
        try:
            check_reference_files(os.path.join(work, "ref"), {("t", "s1"): sha256(os.path.join(work, "ref", "t", "s1.txt"))[:-1] + "0"})
            edited = False
        except Failure:
            edited = True
        expect("a reference file that is not what its index recorded fails", edited)
        write(os.path.join(work, "ref", "t", "s1.txt"), SAMPLE)
        try:
            check_reference_files(os.path.join(work, "ref"), {("t", "s1"): sha256(os.path.join(work, "ref", "t", "s1.txt"))})
            matching = True
        except Failure:
            matching = False
        expect("control: a reference file that is what its index recorded passes", matching)
        write(os.path.join(work, "ref", "t", "unlisted.txt"), SAMPLE)
        try:
            check_reference_files(os.path.join(work, "ref"), {("t", "s1"): sha256(os.path.join(work, "ref", "t", "s1.txt"))})
            unlisted = False
        except Failure:
            unlisted = True
        expect("a reference file the index does not list fails", unlisted)

        # a case with a reference and none in the code, and the reverse
        shutil.rmtree(work, ignore_errors=True)
        ref_dir, out_dir = os.path.join(work, "ref"), os.path.join(work, "out")
        write(os.path.join(ref_dir, "t", "s1.txt"), SAMPLE)
        write(os.path.join(out_dir, "t", "s1.txt"), SAMPLE)
        write(os.path.join(out_dir, "t", "s2.txt"), SAMPLE)
        idx = {("t", "s1"): "x"}
        r = compare_sets(ref_dir, out_dir, idx, [], {"t": ["s1", "s2"]})
        expect("a case with no reference fails", not r.ok and any("s2" in p for p in r.problems))
        r = compare_sets(ref_dir, out_dir, {("t", "s1"): "x", ("t", "gone"): "x"}, [], {"t": ["s1"]})
        expect("a reference with no case fails", not r.ok and any("gone" in p for p in r.problems))

        # the digest that the order check compares
        a, b = os.path.join(work, "da"), os.path.join(work, "db")
        write(os.path.join(a, "t", "x.txt"), "one\n")
        write(os.path.join(b, "t", "x.txt"), "one\n")
        same = tree_digest(a) == tree_digest(b)
        write(os.path.join(b, "t", "x.txt"), "two\n")
        expect("the order check's digest equals for equal trees and differs for a changed file", same and tree_digest(a) != tree_digest(b))
        write(os.path.join(work, "fonts", "f.ttf"), "font")
        copies = shuffled_definitions([("t", work, [], [os.path.join(work, "fonts")], [], [], True)], os.path.join(work, "shuffled"))
        listing = os.listdir(copies[0][3][0])
        expect("a font directory is copied under names that lead with a hash", len(listing) == 1 and listing[0].endswith("-f.ttf") and listing[0] != "f.ttf")

        # the order check, run against a stand-in for the dump tool: one whose output is the first font file it finds (it depends on the order),
        # and one whose output does not
        fonts_dir = os.path.join(work, "fonts4")
        for name in ("a.ttf", "b.ttf", "c.ttf", "d.ttf"):
            write(os.path.join(fonts_dir, name), name)
        svg = os.path.join(work, "cases4", "one.svg")
        write(svg, "<svg/>")
        definitions = [("t", os.path.join(work, "cases4"), [svg], [fonts_dir], [], [], True),
                       ("absent", os.path.join(work, "no-corpus"), [], [os.path.join(work, "no-corpus", "fonts")], [], [], False)]  # a set that is not there
        for label, body, expect_fail in (("a dump that takes the first font file it finds", "names = sorted(os.listdir(fonts[0]))\ntext = names[0].split('-')[-1]\n", True),
                                         ("a dump that does not look at the order", "text = 'same'\n", False)):
            tool = os.path.join(work, "fake-dump-%d" % int(expect_fail))
            write(tool, "#!/usr/bin/env python3\nimport os, sys\nargs = sys.argv[1:]\nfonts = [args[i + 1] for i, a in enumerate(args) if a == '--fonts']\n"
                  "out = args[args.index('--out') + 1]\n" + body + "os.makedirs(os.path.join(out), exist_ok=True)\nopen(os.path.join(out, 'one.txt'), 'w').write(text)\n")
            os.chmod(tool, 0o755)
            try:
                run_dump(tool, os.path.join(work, "first4"), definitions)
                check_order_independence(tool, os.path.join(work, "first4"), definitions)
                failed = False
            except Failure:
                failed = True
            expect("the order check %s for %s" % ("fails" if expect_fail else "passes", label), failed == expect_fail)

        # the manifest's accounting
        cases = os.path.join(work, "cases")
        man = os.path.join(work, "MANIFEST.tsv")
        write(os.path.join(cases, "a-one.svg"), "<svg/>")
        row = "a-one\tG1\twhat\tyes\twhy\tRUN\n"
        write(man, row)
        try:
            counts = check_manifest(man, cases)
        except Failure:
            counts = None
        expect("control: a manifest that accounts for every case passes", counts == (1, 0))
        write(man, row + "b-two\tG2\twhat\tno\tno font\tBLOCKED\n")
        gaps = os.path.join(work, "GAPS.tsv")
        write(gaps, "# gaps\nG1\tone\nG2\ttwo\n")
        try:
            counts = check_manifest(man, cases, gaps)
        except Failure:
            counts = None
        expect("a BLOCKED row with no file is counted", counts == (1, 1))
        write(man, row.replace("G1", "G9"))
        try:
            check_manifest(man, cases, gaps)
            refused = False
        except Failure:
            refused = True
        expect("a gap id the gap table does not list fails", refused)
        for name, text in [("an SVG with no row", ""), ("a RUN row with no SVG", row + "c-three\tG3\twhat\tno\twhy\tRUN\n"),
                           ("a BLOCKED row that has an SVG", "a-one\tG1\twhat\tyes\twhy\tBLOCKED\n"), ("a bad expected change", row.replace("yes", "maybe")),
                           ("a row listed twice", row + row), ("an empty why", row.replace("why", " "))]:
            write(man, text)
            try:
                check_manifest(man, cases)
                refused = False
            except Failure:
                refused = True
            expect("%s fails" % name, refused)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    if failures:
        print("text-diff selftest: %d of its checks failed" % len(failures), file=sys.stderr)
        return 1
    print("text-diff selftest: every check passed")
    return 0


def main():
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("check", "update"):
        p = sub.add_parser(name)
        p.add_argument("--dump", required=True)
        p.add_argument("--out", required=True)
        if name == "check":
            p.add_argument("--classify", help="a classification file other than tests/ref-text/classify.tsv (the planted-defect test uses one)")
        if name == "update":
            p.add_argument("--reason", required=True)
    sub.add_parser("selftest")
    args = parser.parse_args()
    if args.command == "check":
        return cmd_check(args)
    if args.command == "update":
        return cmd_update(args)
    return selftest()


if __name__ == "__main__":
    sys.exit(main())
