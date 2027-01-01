#!/usr/bin/env python3
"""Build, run every test script that checks something, and say what changed.

  test-checks.py [NAME ...] [--jobs 4] [--build build] [--out DIR] [--no-build] [--also world,iso]
  test-checks.py --list | --lint
  test-checks.py --publish DIR [--commit HEAD]

Without names: every script of ps2/proto/tests with a check in it (ev / chr / pickup expect, check, chry, chris, chrdice,
menu, rest, gesture). lab_* run in the Lab (tools/lab.py), the others on the disc image (tools/test-run.py --iso). --also
adds the scripts of those prefixes that check nothing themselves and only have to reach their end without an error.

What a script's comment lines may say:
  # needs: a.txt       run after a, on what it saved (both run, in this order)
  --timeout N          s it may take (in its "Run:" line; 300 without). Twice that here, beside the others
  # fails: ID why      a check of it does not pass yet, and why: ID is its open TECH_DEBT entry. A crash, a hang or a script
                       that does not reach its end is a failure all the same; and one that passes again is reported, and
                       fails the run, so that the line goes

An emulator that did not start (no frame of the game) is started again. A script that failed runs once more on its own, to
say whether it fails always or wavers: both are failures. Results: <out>/summary.json, a folder for each script, and the
exit code: 0 when every script did what it should.

--publish puts the result on the commit as a GitHub commit status ("game tests"): only for a run of every script, built by
this tool, from the files of that commit and no others, so a pull request shows whether its last commit was tested."""
import argparse, concurrent.futures as cf, glob, hashlib, json, os, re, shutil, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TESTS = "ps2/proto/tests"
BUILDS = ("proto.sym.elf", "proto.iso", "host/lab")
SOURCES = ("ps2", "tools", "data", "config.mk")  # what a result depends on
CONTEXT = "game tests"
CHECKS = {"check", "chry", "chris", "chrdice", "menu", "rest", "gesture"}
NO_START = re.compile(r"\b0 frames\b")  # test-run.py's last line: the game never ran


class Test:
    def __init__(self, path):
        self.path, self.name = path, os.path.basename(path)[:-4]
        text = open(path, encoding="utf-8").read()
        words = [w for w in (l.split("#")[0].split() for l in text.splitlines()) if w]
        self.checks = any(w[0] in CHECKS or (len(w) > 1 and w[1] == "expect") for w in words)
        m = re.findall(r"^# needs: *(.*?)\s*$", text, re.M)
        self.needs = m[0].removesuffix(".txt") if m else None
        self.needs_bad = len(m) > 1 or bool(m and (not m[0] or len(m[0].split()) > 1))
        m = re.search(r"^# fails: *(\S*) *(.*)$", text, re.M)
        self.fails = m and (m.group(1), m.group(2).strip())
        m = re.search(r"--timeout (\d+)", text)
        self.timeout = int(m.group(1)) if m else 300
        self.saves = [w[3] for w in words if w[:3] == ["option", "save", "host"] and len(w) > 3]


def load():
    return {t.name: t for t in map(Test, sorted(glob.glob(f"{ROOT}/{TESTS}/*.txt")))}


def lint(tests):
    """what the comment lines say has to hold: (problems)"""
    rows, out = set(), []
    for l in open(f"{ROOT}/notes/TECH_DEBT.md", encoding="utf-8"):
        if l.startswith("## ") and "resolved" in l.lower():
            break
        m = re.match(r"\| ([a-z0-9]+(?:-[a-z0-9]+)*-\d+) \|", l)
        if m:
            rows.add(m.group(1))
    for t in tests.values():
        seen, n = [t.name], t
        while n and n.needs and n.needs not in seen:
            seen.append(n.needs)
            n = tests.get(n.needs)
        if t.needs_bad:
            out.append(f"{t.name}: one '# needs:' line with one script")
        elif n is None:
            out.append(f"{t.name}: needs {seen[-1]}, which is not there")
        elif n.needs:
            out.append(f"{t.name}: needs itself ({' -> '.join(seen)})")
        if t.fails and t.fails[0] not in rows:
            out.append(f"{t.name}: fails, but {t.fails[0] or 'no ID'} is not an open TECH_DEBT entry")
        if t.fails and not t.fails[1]:
            out.append(f"{t.name}: fails, without a reason")
    return out


def chains(tests, names):
    """the names in lists that run one after the other (# needs:), each list with what it needs in front"""
    out, seen = [], set()
    for n in names:
        c = [n]
        while tests[c[0]].needs:
            c.insert(0, tests[c[0]].needs)
        for o in out:
            if o[0] == c[0]:  # (the same first script: one list)
                o += [x for x in c if x not in o]
                break
        else:
            out.append(c)
    return out


def run_one(t, a):
    d = f"{a.out}/{t.name}"
    os.makedirs(d, exist_ok=True)
    if not t.needs:  # (a save of an earlier run is not its own)
        for s in t.saves:
            for f in glob.glob(f"{a.build}/save/{s}*"):
                os.remove(f)
    limit, t0 = 2 * t.timeout, time.time()
    if t.name.startswith("lab_"):
        cmd = [sys.executable, f"{ROOT}/tools/lab.py", "run", "-v", t.path]
    else:
        cmd = [sys.executable, f"{ROOT}/tools/test-run.py", f"{a.build}/proto.sym.elf", t.path, d, "--iso",
               f"{a.build}/proto.iso", "--timeout", str(limit), "--keep-going"]
    try:
        p = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=limit + 300)
        text, rc = p.stdout.decode("utf-8", "replace"), p.returncode
    except subprocess.TimeoutExpired as e:
        text, rc = (e.stdout or b"").decode("utf-8", "replace") + "\n  ERROR timeout after the runner's own", 1
    open(f"{d}/run.log", "w", encoding="utf-8").write(text)
    errors = [l.strip()[6:] for l in text.splitlines() if l.lstrip().startswith("ERROR ")]
    if rc and not errors:
        errors = [l.strip() for l in text.splitlines() if "error" in l.lower()][:20] or [f"exit code {rc}"]
    last = next((l for l in reversed(text.splitlines()) if re.match(r"\S+: \d+ shots, ", l)), "")
    lab = t.name.startswith("lab_")
    return {"ok": rc == 0, "errors": errors, "s": round(time.time() - t0), "started": lab or not NO_START.search(last) or rc == 0,
            # only checks that did not pass: not a crash, a hang, an unfinished script
            "checks_only": bool(errors) and all(re.search(r"TEST (error check|check|\w+ expect|menu|rest|gesture)\b", e) for e in errors)}


def verdict(t, r):
    if r["ok"]:
        return "passes again" if t.fails else "pass"
    return "known" if t.fails and r["checks_only"] else "FAIL"


def blob(path):
    data = open(path, "rb").read()
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


def sources():
    """{path: git blob id} of the files a result depends on, as they are in this folder"""
    out = {}
    for top in SOURCES:
        if os.path.isfile(f"{ROOT}/{top}"):
            out[top] = blob(f"{ROOT}/{top}")
        for d, dirs, files in os.walk(f"{ROOT}/{top}"):
            dirs[:] = [x for x in dirs if x not in ("__pycache__", ".git", "ext", "build")]
            for f in files:
                p = f"{d}/{f}"
                if os.path.isfile(p) and os.path.getsize(p) < 4 << 20:
                    out[os.path.relpath(p, ROOT).replace(os.sep, "/")] = blob(p)
    return out


def state(a):
    """what runs: the sources, and the builds made from them"""
    return {"sources": sources(), "builds": {f: blob(f"{a.build}/{f}") for f in BUILDS}}


def build(a):
    log = f"{a.out}/build.log"
    with open(log, "w") as f:
        for target in ("all", "sym", "iso", "lab"):
            if subprocess.run(["make", "-C", f"{ROOT}/ps2/proto", f"BUILD={a.build}", target], stdout=f, stderr=f).returncode:
                sys.exit(f"make {target} failed: {log}")


def publish(a):
    s = json.load(open(f"{a.publish}/summary.json"))
    src = s["sources"]
    git = lambda *c, **k: subprocess.run(["git", "-C", ROOT, *c], capture_output=True, text=True, **k).stdout
    sha = git("rev-parse", a.commit).strip()
    if not sha:
        sys.exit(f"no commit {a.commit}")
    other, have = [], set()
    for l in git("ls-tree", "-r", "--full-tree", sha, *SOURCES).splitlines():
        (_, kind, b), path = l.split("\t")[0].split(), l.split("\t")[1]
        have.add(path)
        if kind == "blob" and src.get(path) != b:
            other.append(path)
    more = sorted(set(src) - have)  # files that ran and are not in the commit: generated ones are ignored by git
    ignored = set(git("check-ignore", "--no-index", "-z", "--stdin", input="\0".join(more)).split("\0"))  # -z: Windows
    other += [p for p in more if p not in ignored]
    if other:
        sys.exit(f"{len(other)} files of {sha[:8]} are not those that were tested ({', '.join(other[:5])}): run it again")
    if not s["all"] or not s["built"]:
        sys.exit("a commit's result takes every script, on a build this tool made")
    n = s["counts"]
    text = f"{n.get('pass', 0)} pass, {n.get('FAIL', 0)} fail, {n.get('known', 0)} known, {n.get('passes again', 0)} pass again"
    subprocess.run(["gh", "api", "--silent", f"repos/{{owner}}/{{repo}}/statuses/{sha}", "-f", f"context={CONTEXT}",
                    "-f", f"state={'success' if s['ok'] else 'failure'}", "-f", f"description={text}"], check=True, cwd=ROOT)
    print(f"{sha[:8]}: {text}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("names", nargs="*")
    ap.add_argument("--jobs", type=int, default=4, help="emulators at once (1 GB each)")
    ap.add_argument("--build", default=f"{ROOT}/build")
    ap.add_argument("--out")
    ap.add_argument("--also", default="", help="prefixes of scripts without checks to run too, e.g. world,iso")
    ap.add_argument("--no-build", action="store_true", help="run what is built already (cannot be published)")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--lint", action="store_true", help="only check the comment lines (no build, no game data)")
    ap.add_argument("--publish", metavar="DIR")
    ap.add_argument("--commit", default="HEAD")
    a = ap.parse_args()
    if a.publish:
        return publish(a)
    tests = load()
    bad = lint(tests)
    for b in bad:
        print(b)
    if a.lint or bad:
        print(f"test scripts: {len(tests)}, {sum(t.checks for t in tests.values())} with checks, {len(bad)} problems")
        sys.exit(1 if bad else 0)
    also = tuple(f"{p}_" for p in a.also.split(",") if p)
    names = a.names or [n for n, t in tests.items() if t.checks or (also and n.startswith(also))]
    for n in names:
        if n not in tests:
            sys.exit(f"no script {n}")
    todo = chains(tests, names)
    if a.list:
        print("\n".join(" -> ".join(c) for c in todo))
        return
    a.build = os.path.abspath(a.build)
    a.out = os.path.abspath(a.out or f"{a.build}/test/checks/{time.strftime('%Y%m%d-%H%M%S')}")
    os.makedirs(a.out, exist_ok=True)
    if os.path.exists(f"{a.out}/summary.json"):
        os.remove(f"{a.out}/summary.json")
    if not a.no_build:
        build(a)
    before = state(a)
    res, again = {}, []
    t0 = time.time()

    def say(n, note=""):
        r = res[n]
        print(f"{verdict(tests[n], r):12} {n} ({r['s']} s{note})", *r["errors"][:3], sep="\n    ", flush=True)

    def chain(c, last=False):
        for n in c:
            for _ in range(3):  # (an emulator that does not start, now and then)
                r = run_one(tests[n], a)
                if r["started"]:
                    break
            if last and n in res and not res[n]["ok"]:
                r["first"] = res[n]["errors"]
                if r["ok"]:
                    r = {**res[n], "wavers": True}
            elif last and n in res:
                continue
            res[n] = r
            if last or verdict(tests[n], r) != "FAIL":
                say(n, ", passes when run again: it wavers" if r.get("wavers") else "")
            else:
                print(f"{'failed':12} {n}: runs again at the end", flush=True)
                again.append(c)
                break

    # the longest first, so that none is left running on its own at the end
    todo.sort(key=lambda c: -sum(tests[n].timeout for n in c))
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        list(ex.map(chain, todo))
    for c in again:
        for n in c:
            if n in res:
                shutil.rmtree(f"{a.out}/{n}-first", ignore_errors=True)
                os.rename(f"{a.out}/{n}", f"{a.out}/{n}-first")
        chain(c, True)
    if state(a) != before:
        sys.exit("the sources or the builds changed during the run: its result belongs to neither")
    left = [n for c in todo for n in c if n not in res]
    if left:
        sys.exit(f"did not run: {' '.join(left)}")
    counts = {}
    for n, r in res.items():
        r["verdict"] = verdict(tests[n], r)
        counts[r["verdict"]] = counts.get(r["verdict"], 0) + 1
    ok = not counts.get("FAIL") and not counts.get("passes again")
    json.dump({"ok": ok, "all": not a.names, "built": not a.no_build, "counts": counts, "s": round(time.time() - t0), "tests": res, **before},
              open(f"{a.out}/summary.json", "w"), indent=1)
    print(f"\n{len(res)} scripts in {(time.time() - t0) / 60:.0f} min:", ", ".join(f"{v} {k}" for k, v in sorted(counts.items())))
    for k, text in (("FAIL", "failed"), ("passes again", "pass again: take their '# fails:' line out")):
        l = [n for n, r in res.items() if r["verdict"] == k]
        if l:
            print(f"{text}: {' '.join(l)}")
    print(f"results: {a.out}")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
