# Code map

A guide to the source tree for contributors. It says what lives where, how the layers fit together, where a change
of a given kind belongs, and how to build and test it. For the ideas behind the port read
[HOW-IT-WORKS.md](HOW-IT-WORKS.md) first; for terms see [GLOSSARY.md](GLOSSARY.md).

Conventions used here:

- Paths are relative to the repository root.
- Files named `work/...` and `build/...` are generated on your machine. They are not in the repository.
- "Toolkit" means ps3recomp with this project's patches applied (see [Patches](#5-patches)).
- Function and file names are given instead of line numbers, because line numbers drift. Search for the name.
- Nothing from the game is in the repository. The recompiled game code is built from your own copy.

## 1. What lives where

| Path | What it is |
|---|---|
| `port/kz3/` | The glue that makes the game a Windows program: `main.cpp` (process start, boot, frame thread, display settings, input hooks), `hle_kz3.cpp` (the port's own system-library handlers), `psarc_vfs.cpp` (the archive file system), `kz3_log.c` (logging), `stubs.cpp`, the resource and manifest files, and `CMakeLists.txt` (targets and options) |
| `port/spu/` | SPU-side glue: the job hook (`kz3_jobhook.c`), native replacements for SPU jobs (`kz3_native_*.c`), PPU function overrides (`ppu_overrides.txt`, `kz3_ppu_overrides.cpp`), fiber support, and diagnostic probes |
| `port/vfs/` | The update overlay (`kz3_overlay.c`: whole-file replacements and binary patches from update 1.14), parallel archive reading (`kz3_psarc_par.cpp`), and their tests |
| `port/net/` | Online play and system-network glue (Medius client support, NP handlers in `np_kz3.c`, online settings). Built when `KZ3_WITH_NET` is on (the default); inert until the player turns it on |
| `port/text/` | `port_ui.tsv`: the strings of screens the port adds, in the game's languages |
| `port/patches/` | The numbered patch series applied to ps3recomp before every lift and build |
| `third_party/ps3recomp/` | The recompiler and runtime, a pinned submodule. Never edited in place |
| `cmake/` | Cross-compile toolchain files (MinGW-w64, llvm-mingw) |
| `re/data/`, `re/spu/` | Data tables the tools read: per-version PPU override and fixup tables (`re/data/overrides/`), the SPU image and job maps, SPU register tables, native-job gates (`re/spu/native_gates.tsv`), the campaign level list |
| `tools/` | Everything that lifts, builds, stages, runs and tests the port (see below) |
| `installer/` | The Windows installer script (`kz3.iss`), the launcher (`launcher/launcher.c`), art, and the shader-cache template |
| Repository root | README, licence and notices, `docs/`, `site/`, `.github/` (workflows, issue templates, contributing guide) |
| `flake.nix`, `flake.lock` | Nix shells for analysis, the Windows cross build and CI |
| `ruff.toml`, `.clang-format` | Lint and format settings |

### The `tools/` folder

| Path | What it does |
|---|---|
| `tools/ps3recomp-patched.sh` | Applies `port/patches/` to a copy of the submodule |
| `tools/lift.sh` | PPU lift: EBOOT to C (`work/recomp`) |
| `tools/spu/` | SPU lift (`lift_spu.sh`, `lift_spu.py`), the SPU image registration generator (`gen_spu_register.py`), version selection (`kz3ver.py`), native-job tools, run helper (`run.sh`), and their host tests |
| `tools/build-kz3.sh` | Windows cross build to `build/kz3-win/kz3.exe`, with guards for stale lifts and patch stamps |
| `tools/kz3-stage.sh` | Stages the exe with links to your game files for a test run |
| `tools/proton-test.sh`, `tools/proton-inner.sh` | Run a Windows program under Proton on Linux |
| `tools/sandbox.sh` | Runs a command in a bubblewrap sandbox (game and repository read-only, writes only to `work/` and `build/`) |
| `tools/pad/`, `tools/gameplay/` | Scripted pad input and gameplay scenarios used by test runs |
| `tools/perf/` | The mission-0 benchmark runner for native Windows, with tests |
| `tools/release/` | Installer and portable-zip payload, first-run checks, launcher helper (`launch.py`), version bump, release checks, and their tests |
| `tools/smoke/` | Compiled test programs and harnesses over the toolkit (shader translation, textures, command buffers, window, input, logging) |
| `tools/upstream/` | Focused tests for fixes that are meant for ps3recomp itself |
| `tools/assets/` | Data-format helpers and tests (patch application, profile editing, lift tables) |
| `tools/disc_info.py`, `tools/psarc.py`, `tools/elf_info.py` | Read-only inspection of your disc files and the EBOOT |
| `tools/features.py` | Generates [FEATURES.md](FEATURES.md) from `docs/features.tsv` |
| `tools/run-host-tests.sh`, `tools/host-tests.txt` | The host test runner and its list |
| `tools/export-public.sh` | Builds the public tree (what you are reading) from the full development tree |

## 2. Layers

```mermaid
flowchart TD
  subgraph IN["Your files (not in the repository)"]
    EBOOT["decrypted EBOOT"]
    DISC["data_ps3.psarc and the 1.14 update"]
  end
  subgraph BUILD["Build time"]
    SUB["third_party/ps3recomp (pinned)"]
    PAT["port/patches (numbered series)"]
    TK["work/ps3recomp-patched (toolkit)"]
    LP["tools/lift.sh: PPU lift to C"]
    LS["tools/spu/lift_spu.sh: SPU lift to C"]
    EXE["tools/build-kz3.sh: kz3.exe"]
  end
  subgraph RUN["kz3.exe"]
    GLUE["port/kz3 glue: main, HLE handlers, logging"]
    VFS["archive file system and update overlay: port/kz3, port/vfs"]
    SPUG["port/spu: job hook, native jobs, overrides"]
    NET["port/net (optional)"]
    PPUC["recompiled PPU code (C)"]
    SPUC["recompiled SPU images (C)"]
  end
  subgraph RT["Toolkit runtime and libraries"]
    SYS["runtime: loader, memory, lv2 system calls, SPU engine"]
    HLE["libs: cellSpurs, cellFs, cellSaveData, cellPad, cellAudio, network"]
    GCM["libs/video: cellGcm, RSX command walker"]
    D3D["D3D12 renderer: rsx_live_draw.c, shader translators"]
  end
  SUB --> TK
  PAT --> TK
  TK --> LP
  TK --> LS
  TK --> EXE
  EBOOT --> LP
  EBOOT --> LS
  LP --> EXE
  LS --> EXE
  EXE --> RUN
  GLUE --> SYS
  GLUE --> VFS
  GLUE --> SPUG
  GLUE --> NET
  PPUC --> SYS
  PPUC --> HLE
  PPUC --> GCM
  SPUC --> SPUG
  SPUG --> SYS
  HLE --> SYS
  GCM --> D3D
  DISC --> VFS
  VFS --> SYS
```

From the bottom up:

- **Recompiled PPU and SPU code.** Generated C, never committed. The PPU lift writes one function per EBOOT function,
  cut into 64 files by address. The SPU lift writes one C file per SPU image and job module, plus a registration file
  that maps a code fingerprint to its compiled entry. The lift is driven by `tools/lift.sh` and
  `tools/spu/lift_spu.sh`, and by the override and fixup tables under `re/data/`.
- **ps3recomp runtime and libraries.** In `third_party/ps3recomp/`. `runtime/ppu` holds the program loader
  (`ppu_loader.cpp`), the HLE call table (`ppu_hle.cpp`) and the file-system bridge (`ppu_fs.cpp`).
  `runtime/syscalls` holds the lv2 system calls (threads, mutexes, events, files, memory). `runtime/spu` holds the SPU
  engine: dispatch, DMA, channels and the interpreter used where no lifted code exists. `libs/` holds the library
  modules the game imports: `spurs` (SPURS and tasksets), `filesystem`, `system` (save data, game data), `input`,
  `audio`, `network`, `video`, and more.
- **D3D12 RSX backend.** In `libs/video`. `cellGcmSys.c` reads the command buffer the game fills and feeds the
  commands to `rsx_live_draw.c`, which records them as Direct3D 12 work. `rsx_vp_decompiler.c` and
  `rsx_fp_decompiler.c` translate RSX vertex and fragment programs. Texture layout, tiling and vertex fetch have
  their own files. Other backends in that folder (Vulkan, Metal, a null backend) are part of ps3recomp.
- **Glue in `port/`.** Everything specific to this game: boot sequence, the 1.14 update overlay, SPU job hooks and
  native jobs, host replacements for a few PPU functions, display settings, logging, crash reports.
- **Patches.** The difference between ps3recomp as published and what this game needs. Applied to a fresh copy
  before every lift and build, so the submodule stays clean.

## 3. Entry points

### Process start to the first frame

```mermaid
flowchart TD
  L["installer/launcher/launcher.c: wWinMain"] --> M["port/kz3/main.cpp: main"]
  M --> LG["kz3_logging_start"]
  LG --> BI["kz3_boot_inputs: kz3.ini keys become switches"]
  BI --> EB["kz3_load_eboot and ppu_load_elf_image"]
  EB --> VF["kz3_psarc_vfs_init: archive, miss hook, update overlay"]
  VF --> RG["register recompiled functions, HLE handlers, system calls"]
  RG --> FT["start the frame thread: frame_clock"]
  FT --> RI["kz3_rsx_init: settings, window, D3D12 renderer"]
  RG --> RUN["ppu_run: the game's entry point on the main thread"]
  RUN --> G["game creates threads, SPURS, cellGcmInit"]
  G --> F["first flip: first frame is presented"]
```

1. The player starts the launcher (`installer/launcher/launcher.c`, `wWinMain`). It prepares the environment and starts
   `kz3.exe`. The first-run logic lives in `tools/release/launch.py` and `tools/release/firstrun.py`.
2. `main` in `port/kz3/main.cpp` starts logging, reads `kz3.ini` and turns its keys into environment switches
   (`kz3_boot_inputs`), and loads the EBOOT image (`kz3_load_eboot`).
3. The archive file system starts (`kz3_psarc_vfs_init` in `port/kz3/psarc_vfs.cpp`). It opens `data_ps3.psarc`,
   installs the miss hook that serves files from the archive, and sets up the 1.14 overlay from `port/vfs/`.
4. The recompiled functions, the library handlers and the system calls are registered. The port's own handlers
   are registered in `kz3_hle_register` (`port/kz3/hle_kz3.cpp`); the first handler registered for a name wins.
5. The frame thread starts (`frame_clock`). It creates the window and the renderer (`kz3_rsx_init`), reads the
   display settings, and then ticks vertical blanks.
6. `ppu_run` (`ppu_loader.cpp`) runs the game's entry on the main thread. The game creates its threads, its SPURS
   instance and its graphics context, and starts requesting files.

### One frame

```mermaid
sequenceDiagram
    participant PPU as PPU threads
    participant SPURS as SPURS kernel threads
    participant JOB as SPU job (recompiled or native)
    participant CB as command buffer in guest memory
    participant FR as frame thread
    participant LD as rsx_live_draw (D3D12)
    PPU->>SPURS: submit workloads and job chains
    SPURS->>JOB: pick a workload, run the job module
    JOB->>CB: DMA out command words
    PPU->>CB: write command words, move the put pointer
    FR->>FR: tick vertical blank and flip
    FR->>CB: cellGcm_rsx_process_fifo reads get to put
    FR->>LD: methods become draws, clears and copies
    LD->>LD: execute the command lists
    CB-->>FR: flip command reached
    FR->>LD: present
    FR-->>PPU: write back labels, get pointer, reports; run vblank and flip handlers
```

- **PPU threads.** The main thread and the game's own threads (each a host thread, created in `sys_ppu_thread.c`).
  They run the recompiled game code and call into the runtime for system calls and library functions.
- **SPU and SPURS jobs.** The game submits work through cellSpurs (`libs/spurs/cellSpurs.c`). Kernel threads pick a
  workload and run its job module: lifted C, or a native replacement from `port/spu/` where one exists and is
  enabled. Jobs read and write guest memory by DMA. Several write command words for the GPU.
- **RSX command processing.** On the frame thread, `cellGcm_rsx_process_fifo` walks the command buffer between the
  get and put pointers. `rsx_live_draw.c` records draws, clears, copies and state changes as Direct3D 12 work.
- **Present.** When the flip command is reached, the renderer presents. The frame thread then writes the results the
  game polls (labels, the get pointer, report values) back to guest memory and runs the game's vblank and flip
  handlers. The game's own vblank handler paces the frame rate.
- **Other threads.** Audio is mixed on its own thread (`libs/audio/cellAudio.c`). Shader pipeline compiles run on
  worker threads. Input is read on the frame thread and by the game's polling.

## 4. Where to change X

| I want to change... | Look at | Notes |
|---|---|---|
| A rendering bug (wrong picture, missing effect) | `libs/video/rsx_live_draw.c`, `cellGcmSys.c`, the decompilers and texture files in `third_party/ps3recomp/libs/video/` | Change it as a new patch in `port/patches/` (2xxx). Shader work has smoke tests in `tools/smoke/` |
| A shader translation fault | `rsx_vp_decompiler.c`, `rsx_fp_decompiler.c` | Same: patch, plus a test that shows the fault |
| Window, display mode, frame rate pacing | `port/kz3/main.cpp` (`kz3_rsx_init`, `frame_clock`, display load and save) | Settings rows use strings from `port/text/port_ui.tsv` |
| A system call or library behaves differently from the PS3 | The module under `third_party/ps3recomp/runtime/syscalls/` or `libs/` | Add a numbered patch and a host test. A general fix is better offered to ps3recomp itself ([CONTRIBUTING.md](../.github/CONTRIBUTING.md)) |
| A handler only this game needs | `port/kz3/hle_kz3.cpp`, `kz3_hle_register` | Registered at start-up; no patch needed |
| SPU or SPURS behaviour (scheduling, DMA, events) | `libs/spurs/`, `runtime/spu/` | Patch series 1xxx. Host tests in `tools/spu/` and `tools/smoke/` |
| A new native SPU job | `port/spu/kz3_native_jobs.c`, a new `kz3_native_*.c`, `port/spu/CMakeLists.txt`, `re/spu/native_gates.tsv` | Keep a per-job switch so the recompiled body is still available for comparison |
| Replace one recompiled PPU function with host code | `port/spu/ppu_overrides.txt`, `port/spu/kz3_ppu_overrides.cpp`, `re/data/overrides/` | The PPU code must be lifted again. `tools/build-kz3.sh` checks the override list against the lift |
| Lift output (what the lifter emits) | `third_party/ps3recomp` lifter via patch 3xxx, `tools/lift.sh`, `tools/release/lift_fixups.py`, tables in `re/data/overrides/` | Rerun the lift after a change |
| Archive or file loading | `port/kz3/psarc_vfs.cpp`, `port/vfs/kz3_psarc_par.cpp`, `port/vfs/kz3_overlay.c` | Tests are in `port/vfs/` |
| The 1.14 update overlay | `port/vfs/kz3_overlay.c`, `tools/assets/pspatch.py` | Whole-file replacements and binary patches, cached after first use |
| Save data and game data folders | `libs/system/cellSaveData.c`, `cellGame.c`, `runtime/ppu/ppu_fs.cpp`, `port/kz3/main.cpp` | Saves live in the game folder's `gamedata` tree |
| Controller or keyboard input | `libs/input/`, patches 4xxx, mouse and keyboard hooks in `port/kz3/main.cpp` | Pads: SDL3 first, then XInput. Mouse look is read as raw input on the frame thread |
| Audio output | `libs/audio/cellAudio.c`, `port/spu/kz3_native_snd.c` | The game's SPU sound jobs fill the audio ports; the mix thread writes them to the PC audio device |
| Launcher, first run, install checks | `installer/launcher/launcher.c`, `tools/release/launch.py`, `firstrun.py`, `firstrun_check.py` | Tests are `tools/release/test_*.py` |
| Installer, portable zip, version number | `installer/kz3.iss`, `tools/release/assemble_payload.py`, `pack_zip.py`, `bump_version.py`, `tools/release/names.py` | Release steps run in `.github/workflows/release.yml` |
| Online play | `port/net/`, patches 4xxx | Off unless the player enables it |
| Logging and crash reports | `port/kz3/kz3_log.c`, `kz3_log_redact.h` | Logs have personal paths removed |
| A new environment switch | Read it where it is used, with `getenv` | See [section 7](#7-environment-switches) |
| A new host test | Add the file under `tools/` and one row to `tools/host-tests.txt` | Exit code 77 means skipped (no game files, no compiler) |
| The public pages | `docs/` and `tools/features.py` with `docs/features.tsv` | `FEATURES.md` is generated; change the table, not the output |

## 5. Patches

`port/patches/` holds a numbered series of patches against the pinned ps3recomp. They are the only way this project
changes ps3recomp. The submodule itself stays at its pinned commit.

### How they are applied

`tools/ps3recomp-patched.sh`:

1. Copies `third_party/ps3recomp` (without `.git`) to a scratch folder.
2. Applies every `port/patches/*.patch` in file-name order with `git apply`, and stops with an error if one does not
   apply cleanly.
3. Copies the result to `work/ps3recomp-patched`, replacing only files whose content changed. Unchanged files keep
   their time stamps, so the build recompiles only what the series really changed.
4. Writes a `.kz3-patchset` stamp (a hash of all patch bytes and the submodule commit). `tools/build-kz3.sh` refuses
   to build against a stale stamp.

The script stops early (exit 2) when git has rewritten line endings in the submodule or in the patches. Set
`core.autocrlf` to `false` and check out again.

Both the lift (`tools/lift.sh`) and the build (`port/kz3`) read `work/ps3recomp-patched`. Run the script again
after any change to a patch or to the submodule pin.

### Naming and numbers

A file is `NNNN-short-description.patch`. The number sets the order. A gap in the numbers is fine.

| Block | Area |
|---|---|
| 0xxx | Early and general fixes |
| 1xxx | SPU engine and SPURS |
| 2xxx | RSX, cellGcm and the D3D12 renderer |
| 3xxx | Lifter and system-library fixes, shared clock and benchmark support |
| 4xxx | Online play, network, controllers, file system |
| 5xxx | Data, the update path, trophies, key bindings, window title |
| 7xxx | Voice and chat |
| 9xxx | Changes layered on a ps3recomp pull request that is not merged yet; the number repeats the pull request's |

The header of a patch (the text before the first diff) says what the patch fixes and which switch controls it, if any.
A patch can depend on an earlier number.

### Adding one

1. Make your change in a scratch copy of the toolkit: run `tools/ps3recomp-patched.sh`, edit the files under
   `work/ps3recomp-patched`, and compare with the pinned source.
2. Produce a `git diff` style patch against the pinned submodule. Paths in the diff are relative to the submodule root
   (`a/libs/video/...`). Look at an existing patch for the exact shape.
3. Pick the next free number in the right block, name the file, and write a short header: what was wrong, what the
   patch does, which switch controls it.
4. Run `tools/ps3recomp-patched.sh` from a clean state. All patches must apply.
5. Add a host test that fails on the unpatched code and passes on the patched code. Put it in `tools/upstream/` for a
   general fix, or `tools/smoke/` or `tools/spu/` for a port-specific one, and list it in `tools/host-tests.txt`.
6. If the fix is not specific to this game, say so in the pull request. It will be offered to ps3recomp.

## 6. Build and test

The full steps are in [BUILDING.md](BUILDING.md); what each folder of game files must contain is in
[GETTING-FILES.md](GETTING-FILES.md). In short, from the repository root:

| Step | Command (inside the named Nix shell) |
|---|---|
| Patched toolkit | `nix develop .#re --command tools/sandbox.sh -- tools/ps3recomp-patched.sh` |
| PPU lift | `nix develop .#re --command tools/sandbox.sh -- tools/lift.sh` |
| SPU lift | `nix develop .#re --command tools/sandbox.sh -- tools/spu/lift_spu.sh` |
| Windows build | `nix develop .#win --command tools/sandbox.sh -- tools/build-kz3.sh build/kz3-win` |
| Run under Proton | `nix develop --command tools/proton-test.sh` |

Quote paths: the repository path may contain a space. Set `KZ3_EBOOT_VER=100` on every step to build the disc's
v1.00 EBOOT instead of 1.14; `tools/spu/kz3ver.py` decides the default and the lift folder names.

### Host tests

Host tests run without the game and without a GPU.

```sh
nix develop .#ci --command bash tools/ps3recomp-patched.sh
nix develop .#ci --command bash tools/run-host-tests.sh -j "$(nproc)"
```

- `tools/host-tests.txt` lists every test, one path per row. `tools/run-host-tests.sh` runs them from the repository
  root and prints one line per test and a summary.
- A test exits 0 for pass and 77 for skip (for example, no compiled game lift is present). Any other exit is a fail.
- Rows also listed in `tools/host-tests-linux.txt` need a Linux host and are skipped elsewhere.
- Tests write only to their own output folder and read the patched toolkit without changing it, so they can run
  side by side (`-j N`). A new test must keep that rule.
- `tools/release/test_*.py` test the release tools (payload assembly, first-run checks, version bump, launcher
  helpers). They also run on Windows in CI.
- Other test groups: `port/vfs/test_*` (archive and overlay), `tools/spu/test_*` (SPU lift and runtime),
  `tools/smoke/test_*` (compiled harnesses over the toolkit), `tools/upstream/` (fixes meant for ps3recomp),
  `tools/assets/test_*` (data helpers).

### CI

`.github/workflows/ci.yml` runs on every push and pull request:

| Job | What it checks |
|---|---|
| `checks` | `nix flake check`, shellcheck on every shell script, ruff on `tools` and `re`, that every patch applies to the pinned ps3recomp, the host tests, and that the project card `.recomp.json` is current |
| `release-tools-windows` | Every `tools/release/test_*.py` on Windows, and the mission-0 benchmark tests |
| `secrets` | A secret scan over the full history |

Other workflows: `codeql.yml` (code scanning), `pages.yml` (the project site), `release.yml` (installer and portable
zip on a version tag), `release-check.yml` (a release against the repository), `release-notify.yml`,
`issue-labels.yml`. Actions are pinned by commit hash.

Runs with the game (boot checks, level runs, performance runs) are done by hand under Proton with scripted pad
input from `tools/pad/`; they need your own game files and a GPU, so CI does not run them.

## 7. Environment switches

Switches are environment variables with the prefixes `KZ3_`, `RSX_` and `LD_`, plus a few names that ps3recomp
already used. They are read with `getenv` in the code that uses them: in `port/` for the glue, and in the toolkit
for the runtime. There is no central table in this tree, so search for the name:

```sh
git grep -n 'KZ3_NATIVE_JOB' port tools
```

Conventions:

- The patch header names the switch the patch adds or uses.
- A switch is read once, at start-up or at first use, not on every call.
- A change that alters gameplay is off by default. A display improvement may be on by default.
- A switch that selects a native replacement for recompiled code keeps the recompiled path available, so the two can
  be compared.
- Settings a player may want in the long run belong in `kz3.ini` (keys are listed in `port/kz3/kz3_ini.h` and handled
  in `kz3_boot_inputs`), not only in an environment variable.
- Logging and diagnostic switches are described in [BUILDING.md](BUILDING.md).

## See also

- [HOW-IT-WORKS.md](HOW-IT-WORKS.md): the pipeline and what runs natively.
- [BUILDING.md](BUILDING.md): the build steps, on Linux, macOS, and Windows with WSL2.
- [GLOSSARY.md](GLOSSARY.md): terms.
- [FORKING.md](FORKING.md): what to change when you copy this project.
- [CONTRIBUTING.md](../.github/CONTRIBUTING.md): how to send changes.
