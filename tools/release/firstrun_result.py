#!/usr/bin/env python3
"""The first build's one final RESULT line and its one line in the launcher log (shared by the KZ2 and KZ3 ports;
this file has no port-specific names, a copy must stay byte-identical: paths, the redaction rule and the output
stream are parameters).

Every way the first build can end (finished, a failed step, the player quit, input ended, cancelled, an internal
error) goes through Finisher.finish() and prints exactly ONE final line

    RESULT ok=1|0 step=<failed step | quit | cancelled | internal | -> elapsed=S

after the REASON lines of a failing end (one `REASON <text>` per reason, the player-facing text), and appends one line

    <iso time> first-run: RESULT ok=0 step=... elapsed=S fails=<codes>

to <logs_dir>/launcher.log, redacted by the caller's rule (so a report attached from the launcher shows why the setup
stopped). A second finish() does nothing and returns the first line (an error after the RESULT cannot add a second).
Finisher.reasons holds the normalised REASON texts of the failing end (set before the lines are emitted, so a runner's
--status-file writer reads the same list whichever way the end was reached). Finisher.t0 is the monotonic start of
elapsed=: a caller that builds the Finisher early (to cover questions asked before the build) sets .t0 when the build
starts (the runner's start); until then elapsed counts from the Finisher's creation.
Under RecompLauncher (RECOMPLAUNCHER=1) the fail ids also go to stdout last, so its short log ends on them.
"""
import datetime
import os
import sys
import time

REASON_MAX = 900   # default characters of one REASON line (a message box paragraph, not a log dump)


def note_result(logs_dir, result, codes=(), environ=None, out=None, redact=None):
    """One line in <logs_dir>/launcher.log: the RESULT line and its FAIL ids (no paths; `redact` is applied to the
    whole line anyway). Never fails. Under RECOMPLAUNCHER=1 and with codes, a last line names them on stdout."""
    environ = os.environ if environ is None else environ
    if not result:
        return
    line = result + (f" fails={','.join(sorted(codes))}" if codes else "")
    if redact:
        try:
            line = redact(line)
        except Exception:   # a broken profile variable must not stop the note
            pass
    try:
        if logs_dir:
            os.makedirs(logs_dir, exist_ok=True)
            with open(os.path.join(logs_dir, "launcher.log"), "a", encoding="utf-8") as f:
                f.write(f"{datetime.datetime.now().isoformat(timespec='seconds')} first-run: {line}\n")
    except OSError:
        pass
    if environ.get("RECOMPLAUNCHER") == "1" and codes:
        print(f"The check stopped the setup: {', '.join(sorted(codes))}. The lines above say what to change; then set "
              "it up again.", file=out or sys.stdout, flush=True)


class Finisher:
    """emit(line, to_log=True) prints a line (the runner's own emit when there is one); logs_dir is where
    launcher.log lives (None = no note); redact is the caller's path rule."""

    def __init__(self, emit=None, logs_dir=None, redact=None, environ=None, out=None, t0=None, reason_max=REASON_MAX):
        self.out = out or sys.stdout
        self.emit = emit or self._print
        self.logs_dir, self.redact, self.environ = logs_dir, redact, environ
        self.t0 = time.monotonic() if t0 is None else t0
        self.reason_max = reason_max
        self.reasons = []
        self.line = ""

    def normalise(self, reasons):
        """The REASON texts as one-liners, at most reason_max characters each, blank ones dropped."""
        return [" ".join(str(r).split())[:self.reason_max] for r in (reasons or ()) if str(r).strip()]

    def _print(self, line, to_log=True):
        print(line, file=self.out, flush=True)

    @property
    def done(self):
        return bool(self.line)

    def finish(self, ok, step, reasons=(), codes=()):
        """The REASON lines (failing end only), then the one RESULT line and the launcher.log line. Returns the
        RESULT line; a second call returns the first and prints nothing."""
        if self.line:
            return self.line
        rs = self.normalise(reasons) if not ok else []
        self.reasons = rs
        for r in rs:
            self.emit(f"REASON {r}", to_log=False)
        self.line = f"RESULT ok={int(bool(ok))} step={step} elapsed={int(time.monotonic() - self.t0)}"
        self.emit(self.line)
        note_result(self.logs_dir, self.line, codes if not ok else (), self.environ, self.out, self.redact)
        return self.line
