#!/usr/bin/env python3
"""tools/test-checks.py with a stand-in for the emulator: what each way to fail makes of the run. No game data."""
import contextlib, importlib.util, io, json, os, shutil, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("test_checks", f"{HERE}/../test-checks.py")
T = importlib.util.module_from_spec(spec)
spec.loader.exec_module(T)

END = "  ERROR script did not reach its end (no TEST DONE)"
CHECK = "  ERROR log: TEST ev expect x > 1.00: 0.00 FAIL"
CRASH = "  ERROR log: TLB Miss"
NO_BOOT = ("{}: 0 shots, 0 frames, 8.3 s, 2 errors", "  ERROR ConnectionResetError", END)
OK, BAD = ("{}: 0 shots, 90 frames, 9 s, 0 errors",), "{}: 0 shots, 90 frames, 9 s, 1 errors"
# script text, what its runs say one after the other, the verdict, is the whole run ok
CASES = {
    "passes": ("ev expect x > 1\n", [OK], "pass", True),
    "no boot once": ("ev expect x > 1\n", [NO_BOOT, OK], "pass", True),
    "never boots": ("ev expect x > 1\n", [NO_BOOT], "FAIL", False),
    "fails": ("ev expect x > 1\n", [(BAD, CHECK)], "FAIL", False),
    "wavers": ("ev expect x > 1\n", [(BAD, CHECK), OK], "FAIL", False),
    "crashes once": ("ev expect x > 1\n", [(BAD, CRASH, END), OK], "FAIL", False),
    "known": ("# fails: aa-1 why\nev expect x > 1\n", [(BAD, CHECK)], "known", True),
    "known but crashes": ("# fails: aa-1 why\nev expect x > 1\n", [(BAD, CHECK, CRASH, END)], "FAIL", False),
    "known and passes": ("# fails: aa-1 why\nev expect x > 1\n", [OK], "passes again", False),
}
LINT = {"no such entry": "# fails: bb-1 why\n", "no reason": "# fails: aa-1\n", "two needs": "# needs: a.txt b.txt\n",
        "not there": "# needs: nobody.txt\n", "needs itself": "# needs: t.txt\n"}


class Run:
    def __init__(self, lines):
        self.stdout = "\n".join(l.format("t") for l in lines).encode()
        self.returncode = 0 if len(lines) == 1 else 1


def main():
    d, failed = tempfile.mkdtemp(), 0
    try:
        for f in (f"{d}/{T.TESTS}", f"{d}/notes", f"{d}/tools", f"{d}/b/host"):
            os.makedirs(f)
        open(f"{d}/notes/TECH_DEBT.md", "w").write("| aa-1 | x |\n")
        for f in T.BUILDS:
            open(f"{d}/b/{f}", "w").close()
        T.ROOT = d
        for name, (text, runs, want, ok) in CASES.items():
            open(f"{d}/{T.TESTS}/t.txt", "w").write(text)
            left = list(runs)
            T.subprocess = type("S", (), {"run": staticmethod(lambda *a, **k: Run(left.pop(0) if len(left) > 1 else left[0])),
                                          "PIPE": -1, "STDOUT": -2, "TimeoutExpired": TimeoutError})
            sys.argv = ["test-checks.py", "--no-build", "--build", f"{d}/b", "--out", f"{d}/out"]
            try:
                with contextlib.redirect_stdout(io.StringIO()):
                    T.main()
            except SystemExit as e:
                rc = e.code
            s = json.load(open(f"{d}/out/summary.json"))
            got = s["tests"]["t"]["verdict"]
            if got != want or s["ok"] != ok or (rc == 0) != ok:
                print(f"test_testchecks: {name}: {got}, ok {s['ok']}, exit {rc}; expected {want}, {ok}")
                failed += 1
        for name, text in LINT.items():
            open(f"{d}/{T.TESTS}/t.txt", "w").write(text)
            if len(T.lint(T.load())) != 1:
                print(f"test_testchecks: lint does not see: {name}")
                failed += 1
    finally:
        shutil.rmtree(d)
    print(f"test_testchecks: {len(CASES) + len(LINT)} cases, {failed} failed")
    return failed


if __name__ == "__main__":
    sys.exit(main())
