#!/usr/bin/env python3
"""Process helpers of the RPCS3 steps of the first-run wizard (used by update_fetch.py): loader-failure
exit codes and their text, log redaction, process creation options and killing only the process tree we started. No other
logic lives here."""
import os
import signal
import subprocess

# Windows loader failures: the process never started (STATUS_DLL_NOT_FOUND, STATUS_ENTRYPOINT_NOT_FOUND, STATUS_INVALID_IMAGE_FORMAT).
# Only these exit codes are trusted; any other exit code of RPCS3 means nothing (it returns 0 on failure).
START_FAIL_CODES = (0xC0000135, 0xC0000139, 0xC000007B)
NO_RUNTIME = "rpcs3_no_runtime"
NO_RUNTIME_TEXT = ("RPCS3 could not start: Windows reports a missing DLL. Usually one of two things is missing: Microsoft's Visual C++ "
                   "Redistributable (x64) - install it from Microsoft (https://aka.ms/vs/17/release/vc_redist.x64.exe) - or a graphics "
                   "driver with Vulkan support (vulkan-1.dll), which your GPU vendor's current driver installs. Then try again.")


def start_failed_rc(rc):
    """True for a loader failure exit code, signed or unsigned."""
    return rc is not None and (rc & 0xFFFFFFFF) in START_FAIL_CODES


def redact(s):
    """One line for a log: absolute paths keep only their last component (pathrules, the one rule of every log)."""
    import pathrules
    return pathrules.redact_paths(str(s))


def _inside(path, folder):
    p, f = os.path.realpath(path), os.path.realpath(folder)
    return p == f or p.startswith(f + os.sep)


def popen_kwargs(os_name=None):
    """Process creation options. POSIX: a new session, so one killpg ends the tree we started. Windows: no console to attach
    to (DETACHED_PROCESS) and a new process group; UNTESTED on real Windows."""
    if (os_name or os.name) == "nt":
        flags = getattr(subprocess, "DETACHED_PROCESS", 0x00000008) | getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0x00000200)
        return {"creationflags": flags, "close_fds": True}
    return {"start_new_session": True, "close_fds": True}


def kill_tree(proc, os_name=None):
    """Ends the process we started and the children it made, nothing else."""
    if (os_name or os.name) == "nt":
        try:
            import ntpath      # the full path: a bare name would run whatever taskkill.exe the PATH or the cwd offers first
            tk = ntpath.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32", "taskkill.exe")
            subprocess.run([tk, "/PID", str(proc.pid), "/T", "/F"], stdin=subprocess.DEVNULL,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=30,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        except (OSError, subprocess.SubprocessError):
            pass
    else:
        try:
            os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
        except (OSError, ProcessLookupError):
            pass
    try:
        proc.kill()
    except OSError:
        pass
    try:
        proc.wait(timeout=10)
    except subprocess.SubprocessError:
        pass
