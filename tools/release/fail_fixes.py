#!/usr/bin/env python3
"""Plain fix text for every code firstrun_check.py can FAIL with: what to change, in one or two short sentences, no
decryption steps (public-wording.md). The first run shows it under a failed check and adds it to the REASON lines.
`python3 fail_fixes.py` prints them all (the review copy)."""

FIXES = {
    "D0": "Pick the folder that holds PS3_GAME (or the .iso file of your disc). The folder you gave does not exist.",
    "D1": "Pick your disc dump: the folder that holds PS3_GAME, or the decrypted .iso. A drive root or the wrong folder has no PS3_GAME/PARAM.SFO.",
    "D2": "The disc dump is incomplete or damaged: dump the disc again with RPCS3's documented method, then pick the new folder.",
    "D3": "The game's data archive is missing or cut short: copy or dump the whole disc again (data_ps3.psarc, all parts), then check again.",
    "A1": "The disc archive differs from the known copy: it is damaged or modified. Dump the disc again, then check again.",
    "I1": "The ISO is still encrypted. Use a decrypted ISO of your own disc, or pick the dump folder.",
    "I2": "The ISO cannot be read: it may be cut short or not an ISO. Check the file's size and copy it again.",
    "U0": "Pick the 1.14 update folder (dev_hdd0/game/<title id> in RPCS3). The folder you gave does not exist.",
    "U1": "That folder is the disc's, not the update's. Pick the update folder under dev_hdd0/game in RPCS3 (version 1.14).",
    "U2": "The update is not installed there: install the 1.14 update in RPCS3 (see its documentation), then pick that update folder.",
    "U3": "The update is incomplete (its data archive is missing): install the 1.14 update again in RPCS3, then check again.",
    "U4": "The update was copied incompletely: install it again in RPCS3 or copy the whole folder, then check again.",
    "E1": "Pick the decrypted EBOOT.elf of the 1.14 update (not the disc's, not the encrypted EBOOT.BIN); it belongs in the update's USRDIR folder.",
    "H1": "That EBOOT is not a known build for this release. Use the decrypted EBOOT of the 1.14 update that matches your disc's region.",
    "T1": "The PC clock is behind the install's files. Set the date and time (turn on automatic time), then start again.",
    "P1": "A folder name holds [ ] or ;, which the build tools cannot use. Move the folder to a plain path such as C:\\Games\\kz3.",
    "O1": "The folder is inside OneDrive, which slows and breaks the build. Choose a folder outside OneDrive, such as C:\\Games.",
    "O2": "Some files exist only online in OneDrive. Make them available offline (right-click, Always keep on this device), or move them outside OneDrive.",
}


def fix_for(code):
    """The fix text of a code, "" for an unknown or an OK/INFO code."""
    return FIXES.get(code, "")


def fixes_for(codes):
    """[(code, text)] for the failing codes, in code order, unknown codes left out."""
    return [(c, FIXES[c]) for c in sorted(set(codes)) if c in FIXES]


if __name__ == "__main__":
    for k, v in FIXES.items():
        print(f"{k}: {v}")
