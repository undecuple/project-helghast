#!/usr/bin/env python3
"""Host test: installer/recomplauncher.json, the RecompLauncher profile (format 1) at the portable zip's top level.

Two checks, both run when the schema is at hand:
1. The real schema (recomplauncher.com/schema/recomplauncher.json, draft 7) is NOT vendored (a third party's file; its licence
   is not ours to copy). When a copy is present (env RL_SCHEMA, or a copy fetched by hand into the local scratch folder) the profile is validated against it by a small draft-7 validator in this file (the keywords the schema
   uses; no jsonschema package is needed), and the validator is itself tried on documents that must fail.
2. A structural check re-states the parts of format 1 we use (always run; the real schema is the authority and the launcher
   validates again): root additionalProperties false with only `format` required, inputs[] items with id/label/formats
   and an accepted role, start.program a non-empty array of strings, settings items with id/label and one of
   choices/slider/bindings, config items with format/file.

Checks: valid structure; the player's copy is the input `game` (role game, folder or .iso, check = PARAM.SFO + the title ids
firstrun_check accepts), the optional input `update`, and the deprecated top-level `game` is gone; start.args passes each input
as one `--id={input:id}` argument and launch.py takes those options; start.program[0] is the launcher exe that assemble_payload
puts in the payload (fake repo, same assemble path as the release); the file lands at the payload root and as
<top>/recomplauncher.json in the zip; every settings key is a kz3.ini key in port/kz3/kz3_ini.h; the launcher cannot lose a
setting to launch.write_game_ini (an owned key -- GAME_INI_KEYS -- would be rewritten at every start, so none may be set);
saves/folders only under {install} and {data}; nothing but the allowed root keys (no prepare/mods, no dumps/CRC, no
placed or shared inputs); no game data or key names. Negative controls: a bad key, a missing program, a nested placement, an
owned ini key (window_size), a dumps entry, the deprecated game field, an invented title id, a missing input flag, a path
outside {install}/{data}, and (with the schema) documents the schema must refuse.
No game data. Exit 0 = PASS."""

import copy
import glob
import json
import os
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import firstrun_check as fc  # noqa: E402
import launch as la  # noqa: E402

# These fixtures exercise Windows release paths; native Linux is covered by test_state_root.py.
from unittest.mock import patch as _platform_patch
_platform_patch("launch.on_linux", return_value=False).start()
import names  # noqa: E402
import pack_zip  # noqa: E402
import test_assemble_payload as tap  # noqa: E402

JSON_REL = "installer/recomplauncher.json"
ROOT_KEYS = {"$schema", "format", "name", "repo", "inputs", "start", "prepare", "config", "folders", "exit_codes", "settings",
             "groups", "saves", "games", "looks", "mods", "actions", "requires", "min", "system"}
WANTED_ROOT = {"$schema", "format", "repo", "inputs", "start", "saves", "folders", "config", "settings"}   # the file we ship
INPUT_ROLES = ("game", "disc", "dlc", "update")        # roles a player's own file can have (key/runtime are shared files)
INPUT_KEYS = {"id", "label", "role", "optional", "formats", "check", "dumps", "contains", "into", "name", "extract", "sha256",
              "destination", "shared"}
WANTED_INPUT_KEYS = {"id", "label", "role", "optional", "formats", "check"}   # nothing placed, nothing staged, no dumps
bad = 0


def check(ok, msg, detail=""):
    global bad
    bad += not ok
    print(("ok   " if ok else "FAIL ") + msg + ("" if ok else "  " + detail[:300]))


# ---------------------------------------------------------------------------------------------- a draft-7 validator
def _type_ok(v, t):
    if t == "integer":
        return isinstance(v, int) and not isinstance(v, bool)
    if t == "number":
        return isinstance(v, (int, float)) and not isinstance(v, bool)
    return {"object": isinstance(v, dict), "array": isinstance(v, list), "string": isinstance(v, str),
            "boolean": isinstance(v, bool), "null": v is None}[t]


def schema_errors(v, sch, root, at="$"):
    """The keywords the real schema uses (type enum const required properties additionalProperties items min/max
    pattern uniqueItems propertyNames allOf anyOf not if/then $ref); -> list of "path: reason". Unknown keywords are
    ignored (annotations: description, default, deprecated ...)."""
    if "$ref" in sch:
        node = root
        for part in sch["$ref"].lstrip("#/").split("/"):
            node = node[part]
        return schema_errors(v, node, root, at)
    e = []
    if "type" in sch and not _type_ok(v, sch["type"]):
        return [f"{at}: not a {sch['type']}"]
    if "enum" in sch and v not in sch["enum"]:
        e.append(f"{at}: {v!r} not in {sch['enum']}")
    if "const" in sch and v != sch["const"]:
        e.append(f"{at}: not {sch['const']!r}")
    if isinstance(v, str):
        if "minLength" in sch and len(v) < sch["minLength"]:
            e.append(f"{at}: shorter than {sch['minLength']}")
        if "pattern" in sch and not re.search(sch["pattern"], v):
            e.append(f"{at}: {v!r} does not match {sch['pattern']}")
    if isinstance(v, (int, float)) and not isinstance(v, bool):
        for k, f in (("minimum", lambda a, b: a >= b), ("maximum", lambda a, b: a <= b),
                     ("exclusiveMinimum", lambda a, b: a > b)):
            if k in sch and not f(v, sch[k]):
                e.append(f"{at}: {v} violates {k} {sch[k]}")
    if isinstance(v, list):
        if "minItems" in sch and len(v) < sch["minItems"]:
            e.append(f"{at}: fewer than {sch['minItems']} items")
        if "maxItems" in sch and len(v) > sch["maxItems"]:
            e.append(f"{at}: more than {sch['maxItems']} items")
        if sch.get("uniqueItems") and len({json.dumps(x, sort_keys=True) for x in v}) != len(v):
            e.append(f"{at}: items are not unique")
        if "items" in sch:
            for i, x in enumerate(v):
                e += schema_errors(x, sch["items"], root, f"{at}[{i}]")
    if isinstance(v, dict):
        e += [f"{at}: missing {k}" for k in sch.get("required", []) if k not in v]
        props = sch.get("properties", {})
        for k, x in v.items():
            if "propertyNames" in sch:
                e += schema_errors(k, sch["propertyNames"], root, f"{at}.{k}(name)")
            if k in props:
                e += schema_errors(x, props[k], root, f"{at}.{k}")
            elif sch.get("additionalProperties") is False:
                e.append(f"{at}: unknown key {k}")
            elif isinstance(sch.get("additionalProperties"), dict):
                e += schema_errors(x, sch["additionalProperties"], root, f"{at}.{k}")
    for sub in sch.get("allOf", []):
        e += schema_errors(v, sub, root, at)
    if "anyOf" in sch and not any(not schema_errors(v, sub, root, at) for sub in sch["anyOf"]):
        e.append(f"{at}: matches none of anyOf")
    if "not" in sch and not schema_errors(v, sch["not"], root, at):
        e.append(f"{at}: matches a forbidden shape")
    if "if" in sch and not schema_errors(v, sch["if"], root, at) and "then" in sch:
        e += schema_errors(v, sch["then"], root, at)
    return e


def find_schema():
    cands = [os.environ.get("RL_SCHEMA", "")]
    cands += sorted(glob.glob(os.path.join(REPO, "work", "ref", "recomplauncher-*", "recomplauncher.schema.json")))
    for c in cands:
        if c and os.path.isfile(c):
            return c
    return ""


# ------------------------------------------------------------------------------------------ the structural check
def structure(j):
    """-> list of problems (format-1 subset, see the module docstring)."""
    p = []
    if not isinstance(j, dict):
        return ["root is not an object"]
    p += [f"root key {k}" for k in j if k not in ROOT_KEYS]
    if j.get("format") != 1:
        p.append("format must be 1")
    ins = j.get("inputs", [])
    if not isinstance(ins, list) or len(ins) > 32:
        p.append("inputs must be an array of at most 32")
        ins = []
    seen = set()
    for i in ins:
        if not isinstance(i, dict):
            p.append("inputs item is not an object")
            continue
        iid = i.get("id", "")
        if not re.fullmatch(r"[A-Za-z0-9_-]{1,64}", str(iid)) or iid in seen:
            p.append(f"inputs id {iid!r} invalid or repeated")
        seen.add(iid)
        if not i.get("label"):
            p.append(f"inputs {iid}: label")
        if i.get("role", "game") not in INPUT_ROLES + ("key", "runtime"):
            p.append(f"inputs {iid}: role")
        if "shared" not in i and not i.get("formats"):
            p.append(f"inputs {iid}: formats")
        for f in i.get("formats", []):
            if f.get("type") not in ("file", "folder"):
                p.append(f"inputs {iid}: format type")
            if f.get("type") == "folder" and "extensions" in f:
                p.append(f"inputs {iid}: a folder format has no extensions")
        p += [f"inputs {iid}: key {k}" for k in i if k not in INPUT_KEYS]
        p += [f"inputs {iid}: check key {k}" for k in i.get("check", {})
              if k not in ("file", "xdvdfs", "iso9660", "nup_build_id", "ids")]
    s = j.get("start")
    if s is not None:
        prog = s.get("program") if isinstance(s, dict) else None
        if not (isinstance(prog, list) and prog and all(isinstance(x, str) for x in prog)):
            p.append("start.program must be a non-empty array of strings")
        p += [f"start key {k}" for k in s if k not in ("program", "args", "env")]
    for c in j.get("config", []):
        if c.get("format") not in ("toml", "ini", "json") or not c.get("file"):
            p.append("config item needs format and file")
    ids = {c.get("id", "main") for c in j.get("config", [])}
    for st in j.get("settings", []):
        if not st.get("id") or not st.get("label"):
            p.append("settings item needs id and label")
        if sum(k in st for k in ("choices", "slider", "bindings")) != 1:
            p.append(f"settings {st.get('id')}: exactly one of choices/slider/bindings")
        if st.get("in", "main") not in ids | {"args"}:
            p.append(f"settings {st.get('id')}: unknown config id")
        for ch in st.get("choices", []):
            if not ch.get("label") or ("set" not in ch and "args" not in ch):
                p.append(f"settings {st.get('id')}: a choice needs label and set/args")
        if len(st.get("choices", [1, 2])) < 2:
            p.append("choices needs at least 2")
    return p


def ini_keys():
    src = open(os.path.join(REPO, "port", "kz3", "kz3_ini.h"), encoding="utf-8").read()
    return set(re.findall(r'^\s*\{"(\w+)",', src, re.M))


def setting_keys(j):
    return [k for st in j.get("settings", []) for ch in st.get("choices", []) for k in ch.get("set", {})]


def launcher_options(args):
    """The options the launcher parses: --name of every add_argument in launch.main (read from its parser via --help)."""
    import contextlib
    import io
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        try:
            la.main(["--help"])
        except SystemExit:
            pass
    return set(re.findall(r"(--[a-z][a-z-]*)", buf.getvalue()))


def problems(j, payload_files, ik, owned, options):
    """Everything the profile must satisfy; -> list of problems."""
    p = structure(j)
    p += [f"setting key {k} not in kz3_ini.h" for k in setting_keys(j) if k not in ik]
    p += [f"setting key {k} is rewritten by launch.write_game_ini" for k in setting_keys(j) if k in owned]
    prog = (j.get("start") or {}).get("program") or [""]
    if prog[0] not in payload_files:
        p.append(f"start.program {prog[0]!r} is not in the payload")
    p += [f"root key {k} not wanted" for k in j if k not in WANTED_ROOT]
    if "game" in j:
        p.append("the top-level game field is deprecated: use inputs")
    ins = {i.get("id"): i for i in j.get("inputs", []) if isinstance(i, dict)}
    g = ins.get("game")
    if not g or g.get("role", "game") != "game" or g.get("optional"):
        p.append("inputs needs a required input game with role game")
    for iid, i in ins.items():
        extra = set(i) - WANTED_INPUT_KEYS
        if extra & {"dumps", "sha256"}:
            p.append(f"inputs {iid}: dumps / sha256 not wanted (no value we can verify)")
        if extra - {"dumps", "sha256"}:
            p.append(f"inputs {iid}: {sorted(extra)} not wanted (the launcher places or stages nothing: the first run reads the folder)")
        if i.get("role", "game") not in ("game", "update"):
            p.append(f"inputs {iid}: role {i.get('role')} not wanted")
        for t in i.get("check", {}).get("ids", []):
            if t not in fc.TITLE_IDS:
                p.append(f"inputs {iid}: check id {t} is not a title id firstrun_check accepts")
    if g:
        want = sorted(fc.TITLE_IDS)
        if sorted(g.get("check", {}).get("ids", [])) != want:
            p.append(f"inputs game: check.ids must list every accepted title id {want}")
        fm = g.get("formats", [])
        if [f["type"] for f in fm] != ["folder", "file"] or fm[1].get("extensions") != ["iso"]:
            p.append("inputs game: formats are the folder and a decrypted .iso")
    args = (j.get("start") or {}).get("args", [])
    for iid in ins:
        flag = [a for a in args if a.endswith("{input:%s}" % iid)]
        if len(flag) != 1 or not re.fullmatch(r"--[a-z-]+={input:%s}" % re.escape(iid), flag[0]):
            p.append(f"start.args: input {iid} must be passed as one --option={{input:{iid}}} argument")
        elif flag[0].split("=")[0] not in options:
            p.append(f"start.args: the launcher has no option {flag[0].split('=')[0]}")
    p += [f"start.args {a!r} names an unknown input" for a in args
          if re.search(r"\{input:([^}]*)\}", a) and re.search(r"\{input:([^}]*)\}", a).group(1) not in ins]
    places = list(j.get("saves", []))
    for ps in (j.get("folders") or {}).values():
        places += [x.get("path", "") for x in ps]
    for c in j.get("config", []):
        places += [x.get("path", "") for x in c.get("file", [])]
    p += [f"path {x!r} is not under {{install}} or {{data}}" for x in places if not re.match(r"^\{(install|data)\}/", x)]
    if set(j.get("folders") or {}) - {"saves", "logs"}:
        p.append("folders: only saves and logs")
    return p


raw = open(os.path.join(REPO, JSON_REL), encoding="utf-8").read()
good = json.loads(raw)
tmp = tempfile.mkdtemp(prefix="kz3-rl-")
try:
    repo = os.path.join(tmp, "repo")
    tap.fake_repo(repo)
    shutil.copyfile(os.path.join(REPO, JSON_REL), os.path.join(repo, *JSON_REL.split("/")))   # the real file, in the fake tree
    exe = os.path.join(tmp, names.LAUNCHER_EXE)
    open(exe, "wb").write(b"MZ" + bytes(4000))
    out = os.path.join(tmp, "payload")
    rc, txt = tap.run(["--repo", repo, "--out", out, "--launcher", exe])
    check(rc == 0, "the fake repo assembles with the real recomplauncher.json and the launcher", txt[-300:])
    pfiles = tap.listing(out)
    ik = ini_keys()
    owned = {k for _, k in la.GAME_INI_KEYS}
    owned |= set(la.GAME_INI_CHOICES)
    opts = launcher_options(None)

    check(structure(good) == [], "structural check (format 1 subset) passes", str(structure(good)))
    check(good["repo"] == f"{names.OWNER}/{names.REPO_SLUG}", "repo = names.OWNER/REPO_SLUG")
    check(good["start"]["program"] == [names.LAUNCHER_EXE], "start.program is the launcher exe")
    check("game" not in good, "no top-level game field (deprecated; the input game replaces it)")
    gi = {i["id"]: i for i in good["inputs"]}
    check(list(gi) == ["game", "update"], "inputs: game, update", str(list(gi)))
    check(gi["game"]["role"] == "game" and not gi["game"].get("optional")
          and gi["game"]["formats"] == [{"type": "folder"}, {"type": "file", "extensions": ["iso"]}],
          "input game: required, role game, a folder or a .iso")
    check(gi["game"]["check"]["file"] == "PS3_GAME/PARAM.SFO" and gi["game"]["check"]["ids"] == ["BCUS98234", "BCES01007", "BCAS25008", "BCJS30066"],
          "input game: check PS3_GAME/PARAM.SFO and the four title ids (US first; the others untested)")
    check(gi["update"]["role"] == "update" and gi["update"]["optional"] is True and gi["update"]["formats"] == [{"type": "folder"}]
          and not ({"into", "name", "sha256", "destination"} & set(gi["update"])), "input update: optional folder, nothing placed")
    check(good["start"]["args"] == ["--game={input:game}", "--update={input:update}"], "start.args: one option per input")
    check({"--game", "--update"} <= opts, "the launcher takes --game and --update", str(sorted(opts)))
    check(set(good) == WANTED_ROOT, "root keys are the wanted set", str(sorted(good)))
    check(good["saves"] == ["{data}/gamedata"] and good["folders"] == {"logs": [{"path": "{install}/build/logs"}]},
          "saves {data}/gamedata, logs {install}/build/logs")
    check(sorted(set(setting_keys(good))) == ["discord_presence", "mouse_look"], "settings keys: mouse_look, discord_presence")
    check(not (set(setting_keys(good)) & owned), "no setting key is launcher-owned (window_size is: paths.json would overwrite it)")
    check(set(setting_keys(good)) <= ik, "every settings key exists in kz3_ini.h")
    check(names.LAUNCHER_EXE in pfiles, "start.program exists in the assembled payload")
    check("recomplauncher.json" in pfiles and "/" not in "recomplauncher.json", "the file sits at the payload's top level")
    check(not any(f == "recompdata" or f.startswith("recompdata/") for f in pfiles),
          "the payload ships no recompdata folder (the launcher's {data}: its guide says never ship one)")
    check(names.zip_name("0.1.12") == "Project-Helghast-0.1.12-Windows-x64.zip",
          "the zip name carries the system and the CPU (one file per system)", names.zip_name("0.1.12"))
    check(pack_zip.zip_name(names.ZIP_TOP, "recomplauncher.json").count("/") == 1,
          "in the zip it is <top>/recomplauncher.json, next to the launcher exe")
    check(open(os.path.join(out, "recomplauncher.json"), encoding="utf-8").read() == raw, "the payload copy equals installer/recomplauncher.json")
    low = raw.lower()
    check(not any(w in low for w in (".rap", ".edat", ".sdat", "idps", "act.dat", "crc32", "sha256", "\"dumps\"", "eboot")),
          "no keys, licence data, CRCs or EBOOT names in the file")
    check(problems(good, pfiles, ik, owned, opts) == [], "the whole profile has no problems", str(problems(good, pfiles, ik, owned, opts)))

    # the real schema, when a copy is at hand
    sp = find_schema()
    if sp:
        sch = json.load(open(sp, encoding="utf-8"))
        errs = schema_errors(good, sch, sch)
        check(errs == [], f"validates against the real schema ({os.path.relpath(sp, REPO)})", str(errs))
        check(sch.get("$id") == "https://recomplauncher.com/schema/recomplauncher.json" and good["$schema"] == sch["$id"],
              "the file's $schema is the schema's $id")

        def sneg(name, mutate):
            j = copy.deepcopy(good)
            mutate(j)
            er = schema_errors(j, sch, sch)
            check(bool(er), f"negative (real schema): {name} is refused", "accepted")

        sneg("format 2", lambda j: j.update({"format": 2}))
        sneg("an unknown root key", lambda j: j.update({"startt": {}}))
        sneg("an input without a label", lambda j: j["inputs"][0].pop("label"))
        sneg("an input without formats", lambda j: j["inputs"][0].pop("formats"))
        sneg("an unknown role", lambda j: j["inputs"][0].update({"role": "bios"}))
        sneg("an unknown input key", lambda j: j["inputs"][1].update({"requires": []}))
        sneg("a bad dump crc", lambda j: j["inputs"][0].update({"dumps": [{"name": "US", "crc32": "xyz"}]}))
        sneg("a title id with a space", lambda j: j["inputs"][0]["check"].update({"ids": ["BC US98234"]}))
        sneg("an input id with a space", lambda j: j["inputs"][1].update({"id": "my update"}))
        sneg("a start without a program", lambda j: j["start"].pop("program"))
        sneg("a settings choice that is not an object", lambda j: j["settings"][0].update({"choices": ["On"]}))
        sneg("a shared key without role key", lambda j: j["inputs"].append({"id": "k", "label": "k", "shared": "switch.prod-keys"}))
    else:
        print("note: the real schema is not here (fetch a copy and set RL_SCHEMA): structural check only")
    # the validator itself: it must refuse what is wrong whatever the schema file is
    tiny = {"type": "object", "required": ["a"], "additionalProperties": False,
            "properties": {"a": {"type": "array", "minItems": 1, "items": {"type": "string", "pattern": "^x"}}}}
    check(schema_errors({"a": ["xy"]}, tiny, tiny) == [], "validator: a good document passes")
    for what, doc in (("a missing key", {}), ("an extra key", {"a": ["x"], "b": 1}), ("a short array", {"a": []}),
                      ("a pattern miss", {"a": ["y"]}), ("a wrong type", {"a": "x"})):
        check(schema_errors(doc, tiny, tiny) != [], f"validator: {what} is refused")

    # a settings choice writes a key the launcher keeps: round trip through write_game_ini (a kept extra line)
    root = os.path.join(tmp, "inst")
    os.makedirs(os.path.join(root, "build"))
    ini = os.path.join(root, "build", "kz3.ini")
    open(ini, "w").write("[game]\nmouse_look = 0\ndiscord_presence = 1\n")
    v = {k: "" for _, k in la.GAME_INI_KEYS}
    la.write_game_ini(root, v)
    kept = la.read_game_ini(ini)
    check(kept.get("mouse_look") == "0" and kept.get("discord_presence") == "1", "launch.write_game_ini keeps a launcher-written mouse_look/discord_presence", str(kept))

    # negative controls (structural + our rules)
    def neg(name, mutate, expect):
        j = copy.deepcopy(good)
        mutate(j)
        pr = problems(j, pfiles, ik, owned, opts)
        check(any(expect in x for x in pr), f"negative: {name} is refused", str(pr))

    neg("a bad settings key", lambda j: j["settings"][0]["choices"][0]["set"].update({"mouse_lok": "1"}), "not in kz3_ini.h")
    neg("a missing program", lambda j: j["start"].update({"program": ["Gone.exe"]}), "not in the payload")
    neg("an empty program list", lambda j: j["start"].update({"program": []}), "start.program must be")
    neg("a nested placement", lambda j: j["start"].update({"program": ["Project Helghast/" + names.LAUNCHER_EXE]}), "not in the payload")
    neg("an owned ini key (window_size)", lambda j: j["settings"][0]["choices"][0]["set"].update({"window_size": "1080p"}), "rewritten by launch.write_game_ini")
    neg("a dumps entry", lambda j: j["inputs"][0].update({"dumps": [{"name": "US", "crc32": "00000000"}]}), "dumps / sha256 not wanted")
    neg("a sha256 on the update", lambda j: j["inputs"][1].update({"sha256": "0" * 64}), "dumps / sha256 not wanted")
    neg("a placed update (into)", lambda j: j["inputs"][1].update({"into": "update"}), "not wanted (the launcher places")
    neg("a prepare step", lambda j: j.update({"prepare": {"program": "x"}}), "not wanted")
    neg("an unknown root key", lambda j: j.update({"startt": {}}), "root key startt")
    neg("format 2", lambda j: j.update({"format": 2}), "format must be 1")
    neg("the deprecated game field", lambda j: j.update({"game": {"kind": "folder"}}), "deprecated")
    neg("no game input", lambda j: j.update({"inputs": j["inputs"][1:]}), "needs a required input game")
    neg("an optional game input", lambda j: j["inputs"][0].update({"optional": True}), "needs a required input game")
    neg("a game input with role disc", lambda j: j["inputs"][0].update({"role": "disc"}), "needs a required input game")
    neg("a dlc input", lambda j: j["inputs"][1].update({"role": "dlc"}), "role dlc not wanted")
    neg("an invented title id", lambda j: j["inputs"][0]["check"]["ids"].append("BCUS00000"), "not a title id")
    neg("a missing title id", lambda j: j["inputs"][0]["check"]["ids"].remove("BCJS30066"), "must list every accepted title id")
    neg("a game folder only (no .iso)", lambda j: j["inputs"][0].update({"formats": [{"type": "folder"}]}), "formats are the folder and a decrypted .iso")
    neg("an input never passed", lambda j: j["start"].update({"args": ["--game={input:game}"]}), "input update must be passed")
    neg("split flag and value", lambda j: j["start"].update({"args": ["--game", "{input:game}", "--update={input:update}"]}), "input game must be passed")
    neg("an option the launcher lacks", lambda j: j["start"].update({"args": ["--disc={input:game}", "--update={input:update}"]}), "no option --disc")
    neg("an unknown input token", lambda j: j["start"]["args"].append("--x={input:ghost}"), "unknown input")
    neg("saves outside {data}", lambda j: j["saves"].append("{documents}/Project Helghast"), "not under {install} or {data}")
    neg("a log folder in AppData", lambda j: j["folders"].update({"logs": [{"path": "{local}/Project Helghast/logs"}]}), "not under {install} or {data}")
    neg("an extra folder name", lambda j: j["folders"].update({"cache": [{"path": "{data}/cache"}]}), "folders: only saves and logs")
    # the file placed under a folder in the payload is not at the top level
    nested = os.path.join(tmp, "nested")
    os.makedirs(os.path.join(nested, "sub"))
    shutil.copyfile(os.path.join(out, "recomplauncher.json"), os.path.join(nested, "sub", "recomplauncher.json"))
    check(not os.path.isfile(os.path.join(nested, "recomplauncher.json")), "negative: a nested copy is not at the top level")
finally:
    shutil.rmtree(tmp, ignore_errors=True)
print("FAIL" if bad else "PASS", f"({bad} failed)" if bad else "")
sys.exit(1 if bad else 0)
