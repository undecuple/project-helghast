#!/usr/bin/env python3
"""Host test for tools/release/firstrun_result.py and its use in firstrun.py / launch.py (no game data, no toolchain).
Every way the first build ends prints exactly one final RESULT line (REASON lines before a failing one) and leaves one
redacted "first-run: RESULT ..." line in <install>/logs/launcher.log: ok, a failed step, quit at a failed check, input
ended (EOF), cancel, internal error. Negative controls: a second finish() adds nothing; a path (with a space and
non-ASCII) in the line is redacted; the progress F line appears only under RECOMPLAUNCHER=1.

    python3 tools/release/test_firstrun_result.py
"""
import io
import os
import re
import shutil
import sys
import tempfile
import time
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import firstrun as fr  # noqa: E402
import firstrun_result as frr  # noqa: E402
import launch  # noqa: E402

FAILS = []
PY = sys.executable
HERE = os.path.dirname(os.path.abspath(__file__))


def check(cond, what):
    if not cond:
        FAILS.append(what)
        print("FAIL", what)


def lines(text, pre):
    return [ln for ln in text.splitlines() if ln.startswith(pre)]


EOF_REASON = ('no more input: the setup stopped before the build; start it again and answer the questions')


def eof_ask(*_a):
    raise EOFError


def read(path):
    return open(path, encoding="utf-8").read().splitlines() if os.path.isfile(path) else None


def log_lines(root):
    return read(os.path.join(root, "logs", "launcher.log")) or []


def result_re(ok, step):
    return re.compile(rf"RESULT ok={ok} step={re.escape(step)} elapsed=\d+")


def exact_tail(got, reasons, ok, step, case, reason_prefix="REASON "):
    """the last lines of got are exactly <prefix><reason>... then one RESULT line (full match), and RESULT occurs once"""
    n = len(reasons) + 1
    check(len(got) >= n and got[-n:-1] == [reason_prefix + r for r in reasons] and result_re(ok, step).fullmatch(got[-1]),
          f"{case}: tail {got[-n:]} != {reasons} + RESULT ok={ok} step={step}")
    check(sum(1 for ln in got if ln.startswith("RESULT ")) == 1, f"{case}: one RESULT in {got[-4:]}")


def one_result(out, root, ok, step, case, reasons=(), fails=None, setup_log=None, status=None):
    """out: the console stream (exact tail); setup_log: path of the setup log (--interactive shows the console bar,
    which turns RESULT into its summary, so the log is checked instead); launcher.log: exactly one full-match line;
    status: the --status-file contents (path) or None when no runner existed (no file)."""
    reasons = list(reasons)
    if setup_log:
        txt = read(setup_log)
        exact_tail(txt, reasons, ok, step, case + " (log)", reason_prefix="")
        check(any(ln.startswith(f"The build stopped at step '{step}'") for ln in out.splitlines()), f"{case}: bar summary {out.splitlines()[-3:]}")
    else:
        exact_tail(out.splitlines(), reasons, ok, step, case)
    ll = [ln for ln in log_lines(root) if "first-run:" in ln]
    pat = re.compile(rf"\d{{4}}-\d\d-\d\dT\d\d:\d\d:\d\d first-run: RESULT ok={ok} step={re.escape(step)} elapsed=\d+"
                     + (rf" fails={re.escape(fails)}" if fails else ""))
    check(len(ll) == 1 and pat.fullmatch(ll[0]), f"{case}: launcher.log {ll}")
    if status is not None:
        st = read(status)
        if st is None:
            check(False, f"{case}: no status file")
        else:   # LOG line, the RESULT line, then the REASON lines (the wizard's reading order)
            check(len(st) == 2 + len(reasons) and st[0].startswith("LOG path=") and result_re(ok, step).fullmatch(st[1])
                  and st[2:] == [f"REASON {r}" for r in reasons], f"{case}: status file {st}")
    else:
        pass


def main():
    tmp = tempfile.mkdtemp(prefix="kz3-firstrun-result-")
    try:
        # --- unit: Finisher / note_result
        out = io.StringIO()
        root = os.path.join(tmp, "u")
        f = frr.Finisher(logs_dir=os.path.join(root, "logs"), out=out)
        a = f.finish(False, "check", ["one  reason\nwith breaks", " "], ["U3", "E1"])
        b = f.finish(True, "-")
        t = out.getvalue().splitlines()
        check(a == b and t == ["REASON one reason with breaks", a], f"unit: REASON, one RESULT, no second: {t}")
        check(log_lines(root)[0].endswith(f"{a} fails=E1,U3"), f"unit: launcher.log {log_lines(root)}")
        o2 = io.StringIO()
        frr.Finisher(out=o2).finish(True, "-", ["ignored"], ["X1"])
        check(lines(o2.getvalue(), "REASON") == [], "unit: an ok end prints no REASON (negative control)")
        # redaction of a path with a space and non-ASCII in the step
        inst = os.path.join(tmp, "Ünï cöde dir", "kz3 inst")
        red = fr.redactor(inst)
        root2 = os.path.join(tmp, "r")
        frr.note_result(os.path.join(root2, "logs"), f"RESULT ok=0 step={inst}\\x elapsed=1", ["U1"], redact=red)
        ll = log_lines(root2)
        check(len(ll) == 1 and "Ünï" not in ll[0] and "kz3 inst" not in ll[0] and "%INSTALL%" in ll[0], f"unit: redacted {ll}")
        root3 = os.path.join(tmp, "r3")
        frr.note_result(os.path.join(root3, "logs"), f"RESULT ok=0 step={inst}\\x elapsed=1", [])
        check("Ünï" in log_lines(root3)[0], "unit: without a rule the path stays (negative control)")
        o3 = io.StringIO()
        frr.note_result(os.path.join(root3, "logs"), "RESULT ok=0 step=a elapsed=1", ["U3"], {"RECOMPLAUNCHER": "1"}, o3)
        check("U3" in o3.getvalue(), "unit: RecompLauncher gets the ids last")

        # --- through main(): paths with a space and non-ASCII
        base = os.path.join(tmp, "Tëst dir")
        os.makedirs(base)
        def mk(n, code):
            return fr.Step(n, n, 1, lambda c, code=code: [[PY, "-c", code]])

        def dl(case):
            return os.path.join(base, case, "dl", fr.DEFAULT_LOG_NAME)

        def run(case, steps, *extra, ask=input, env=None):
            root = os.path.join(base, case, "root")
            os.makedirs(root, exist_ok=True)
            o = io.StringIO()
            args = ["--status-file", os.path.join(base, case, "status.txt"), "--dump", os.path.join(base, "dump"), "--root", root, "--jobs", "1", "--portable",
                    "--log-dir", os.path.join(base, case, "dl"), *extra]
            with mock.patch.dict(os.environ, env or {}, clear=False):
                rc = fr.main(args, steps=steps, out=o, ask=ask)
            return rc, o.getvalue(), root

        def st(case):
            return os.path.join(base, case, "status.txt")

        rc, out, root = run("ok", [mk("a", "pass"), mk("b", "pass")])
        check(rc == 0, f"ok rc {rc}")
        one_result(out, root, 1, "-", "ok", status=st("ok"))
        check(lines(out, "REASON") == [], "ok: no REASON")
        check(lines(out, "progress ") == [], "ok: no progress F line without RECOMPLAUNCHER")

        rc, out, root = run("fail", [mk("a", "pass"), mk("two", "import sys; print('error: boom'); sys.exit(3)")])
        check(rc == 1, f"fail rc {rc}")
        one_result(out, root, 0, "two", "fail", ['the step "two" failed (exit 3): error: boom'], status=st("fail"))

        rc, out, root = run("rl", [mk("a", "pass")], env={"RECOMPLAUNCHER": "1"})
        pl = lines(out, "progress ")
        check(pl == ["progress 0.000 a", "progress 1.000 a"], f"progress F lines {pl}")

        # EOF at the first question, Ctrl+C while asking: no runner yet, so no status file
        rc, out, root = run("eof", [mk("a", "pass")], "--interactive", ask=eof_ask)
        check(rc == 2, f"eof rc {rc}")
        one_result(out, root, 0, "quit", "eof", [EOF_REASON])
        check(not os.path.exists(st("eof")), "eof: no status file before a runner exists")

        with mock.patch.object(fr, "interactive", side_effect=lambda a, *x, **k: (setattr(a, "fail_codes", ["U3"]),
                               setattr(a, "fail_reasons", ["1.14 update: no USRDIR/EBOOT.BIN"]), False)[-1]):
            rc, out, root = run("quit", [mk("a", "pass")], "--interactive")
        check(rc == 1, f"quit rc {rc}")
        one_result(out, root, 0, "quit", "quit at a failed check", ["1.14 update: no USRDIR/EBOOT.BIN"], "U3",
                   setup_log=dl("quit"), status=st("quit"))

        with mock.patch.object(fr, "interactive", return_value=False):
            rc, out, root = run("quit2", [mk("a", "pass")], "--interactive")
        one_result(out, root, 0, "quit", "quit with no failed check", [], setup_log=dl("quit2"), status=st("quit2"))

        with mock.patch.object(fr, "interactive", side_effect=RuntimeError("bad")):
            rc, out, root = run("internal", [mk("a", "pass")], "--interactive")
        check(rc == 1, f"internal rc {rc}")
        one_result(out, root, 0, "internal", "internal error before the runner", ["internal error: RuntimeError('bad')"])
        check(not os.path.exists(st("internal")), "internal: no status file before a runner exists")

        with mock.patch.object(fr, "interactive", side_effect=KeyboardInterrupt):
            rc, out, root = run("ctrlc", [mk("a", "pass")], "--interactive")
        check(rc == 130, f"ctrl-c rc {rc}")
        one_result(out, root, 0, "cancelled", "ctrl-c while asking", [fr.CANCEL_REASON])

        stop = os.path.join(base, "stop")
        open(stop, "w").close()
        rc, out, root = run("cancel", [mk("a", "import time; time.sleep(30)")], "--stop-file", stop)
        check(rc == 130, f"cancel rc {rc}")
        one_result(out, root, 0, "cancelled", "cancel", [fr.CANCEL_REASON], status=st("cancel"))

        with mock.patch.object(fr.Runner, "run", side_effect=ValueError("late")):
            rc, out, root = run("crash", [mk("a", "pass")])
        check(rc == 1, f"crash rc {rc}")
        one_result(out, root, 0, "internal", "internal error in the runner", ["internal error: ValueError('late')"], status=st("crash"))

        with mock.patch.object(fr, "handle_moved_root", side_effect=OSError("disk")):
            rc, out, root = run("pre", [mk("a", "pass")])   # after the runner exists, before it runs: the status file has it
        check(rc == 1, f"pre-run error rc {rc}")
        one_result(out, root, 0, "internal", "internal error after the runner is built", ["internal error: OSError('disk')"], status=st("pre"))

        # elapsed counts from the runner's start, not from the Finisher's creation (the questions asked before)
        now = time.monotonic()
        check(frr.Finisher(out=io.StringIO(), t0=now - 100).finish(True, "-") == "RESULT ok=1 step=- elapsed=100",
              "unit: an explicit t0 is the start of elapsed=")
        f = frr.Finisher(out=io.StringIO(), t0=now - 100)
        f.t0 = time.monotonic()      # what the runner does when the build starts
        check(f.finish(True, "-") == "RESULT ok=1 step=- elapsed=0", "unit: t0 set when the build starts")
        f2 = frr.Finisher(out=io.StringIO(), reason_max=5)
        o = io.StringIO()
        f2.out = o
        f2.emit = lambda line, to_log=True: print(line, file=o)
        f2.finish(False, "x", ["abcdefghij"])
        check(o.getvalue().splitlines()[0] == "REASON abcde", "unit: reason_max parameter")
        check(frr.REASON_MAX == 900 and fr.REASON_MAX == 900, "unit: default reason_max 900")

        # a cancel's REASON must not turn into an error box: the wizard tests "cancelled" before it looks at ok/REASON
        iss = os.path.join(os.path.dirname(os.path.dirname(HERE)), "installer", "kz3.iss")
        if os.path.isfile(iss):
            t = open(iss, encoding="utf-8").read()
            i1, i2 = t.find("BuildStopped := Field(L, 'step') = 'cancelled'"), t.find("    if BuildStopped then\n      Page.SetText('Build stopped'")
            i3 = t.find("else if not BuildOK then begin", i2)
            check(0 < i1 < i2 < i3, "installer: BuildStopped (cancelled) is decided before the error branch")
        else:
            print("SKIP installer check: installer/kz3.iss not found")

        # the launcher's note for a child that wrote none (and not when it did)
        lr = os.path.join(tmp, "lr")
        os.makedirs(os.path.join(lr, "logs"))
        check(launch.note_missing_result(lr, 0, 9, 3.4, True) is True and "step=exit-9 elapsed=3" in "".join(log_lines(lr)),
              f"launch: missing result noted {log_lines(lr)}")
        n = len(log_lines(lr))
        check(launch.note_missing_result(lr, 0, 1, 1, True) is False and len(log_lines(lr)) == n,
              "launch: a child's own RESULT line is not duplicated (negative control)")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("PASS" if not FAILS else f"{len(FAILS)} FAIL")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
