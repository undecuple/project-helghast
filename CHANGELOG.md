# Changelog

All notable user-facing changes, newest first, in the style of [Keep a Changelog](https://keepachangelog.com/). The
project is a pre-release (partly playable): see [RELEASE-CRITERIA.md](docs/RELEASE-CRITERIA.md).

## [0.1.13] - 2026-12-14 (pre-release)

### Added
**Launcher and install**
- Opt-in download of the official 1.14 update. When setup or the first run finds no usable 1.14 update, it offers to download it from Sony's own update server. The default is No, and nothing is contacted unless you answer Yes. It contacts `a0.ww.np.dl.playstation.net` for the update list of your disc's serial, then the package server that list names. Apart from what every web request carries, such as your IP address, the only data sent is the game's serial, inside the address. The US package is `UP9000-BCUS98234_00-KZ3DISCPATVER188-A0114-V0100-PE.pkg` (129,533,792 bytes); other regions get their own package. Each package is checked for its size, the SHA-1 in Sony's list, its own trailer, and that it names your disc. If you chose an RPCS3 folder, setup can then install the package with that RPCS3 (a second Yes) and checks the result. Otherwise it tells you to install the package in RPCS3 (File, Install Packages).
- The download trusts only Sony's own root certificate, pinned in the port. If Sony changes its certificate chain, the download stops for everyone with a plain message to use RPCS3 instead, until a port update. Sony serves the package itself over plain HTTP; the size, SHA-1, trailer and serial checks above are what protect it. Tested: the update list and the full download against Sony's server in a Windows 10 virtual machine; the install with the real Windows RPCS3 (0.0.44-20769) under Proton on Linux. Not yet tested on a native Windows PC.
- If your RPCS3 cannot start because Windows is missing a library, setup says so and names the two usual causes: Microsoft's Visual C++ Redistributable (x64) and a graphics driver with Vulkan support. Before, it reported missing update folders instead. How this message looks in setup's own window has not been tested.
- The first build writes one result line at its end (or when it stops), naming the step that stopped, so a report shows why a build did not finish.

### Changed
**Performance**
- Post-processing (bloom, blur, colour) runs on the GPU by default on the 1.14 update, instead of the original SPU path. Its shaders compile on a worker thread, so they do not stall the game. This was measured under Proton on an NVIDIA GPU only. Native Windows has not been tested, and neither have AMD or Intel GPUs. If you try it there, please report whether post-processing looks right: setup's finish page has "Report a problem" (attach the install log), and the game's log is in the install folder.
- To turn it off, set `gpu_post = 0` under `[display]` in `kz3.ini` (in the install folder, next to `kz3.exe`). The game then uses the original SPU path, which is slower. The environment variable `KZ3_GPU_POST_STEPS` overrides the setting. The start of the log says which setting decided.
**Launcher and install**
- Each release publishes one `SHA256SUMS` file for the installer and the portable zip, instead of a `.sha256` file per download.

### Fixed
**Launcher and install**
- Setup handles game folders at a drive root (`D:\`).
- Setup no longer asks again about the update download after you answered No.
- Setup shows a plain message when a helper program exits early, and no longer waits for it.

## [0.1.12] - 2026-12-02 (pre-release)

### Changed
**Performance**
- SPU tasks run on a pool of reused host threads by default instead of a new thread per task. On a 6-core PC in Frozen Shores the in-level frame rate rose by about 5 % (10.9 to 11.5 fps) in three of three alternated pairs, and a 20-minute run stayed stable. `KZ3_SPU_TASK_POOL=0` turns it off (issue #69, reported by UncleAggro).
- The game's archives are decompressed on several threads (up to four, leaving two cores free) instead of one. The decompression time of a Frozen Shores load fell from about 12 s to about 4 s, with byte-identical output. `KZ3_PSARC_PAR=0` restores the single-threaded path.
- A set of renderer changes (occlusion queries split per segment, cheaper texture change tracking and others) runs by default. In Frozen Shores the frame rate window rose from 23.7 to 24.8 fps on average, higher in three of three alternated pairs; this measured the whole set against the previous build, while the figures in the individual patch notes come from earlier per-patch runs.

**Launcher and install**
- `recomplauncher.json` names the two inputs (your own disc dump and the optional 1.14 update), the game's save folder and the logs folder, so RecompLauncher can install the port, back up its saves and show its logs.
- Started from RecompLauncher, the launcher keeps its data, caches and `online.ini` in RecompLauncher's data folder and leaves the update check to RecompLauncher.
- The release zip is named for its system and CPU: `Project-Helghast-<version>-Windows-x64.zip`.

### Fixed
**Audio**
- Clicks at regular intervals in the audio: the native audio mixer stage added in 0.1.11 (K7a) started each 256-sample block from a wrong gain. It now passes the gain on as the original job code does. Its output matched the original job on 146 recorded mixer jobs; it has not been listened to in the game yet (issue #66, reported by UncleAggro).

**Launcher and install**
- The 0.1.11 package was missing `re/spu/native_gates.tsv`, which the first-run build needs for the native job table. It is packaged now, and the build stops with an error naming the file if it is missing (issue #65, reported by UncleAggro).

## [0.1.11] - 2026-11-23 (pre-release)

### Added
- Options > Graphics: a new page with a Quality preset row. High, the default, is the game's own look; changing a setting on the page turns the preset to Custom. Bloom moved here from the Display page. In multiplayer the page is locked and the game uses the High values. The choice is saved in `display.ini`.
- The release zip includes a `recomplauncher.json` so RecompLauncher can install and start the port.
- The project website is a console-style front-end menu (sections in a left-hand list, a details panel, controls legend; arrow keys, Enter, Esc, a game pad or touch), and every screenshot opens in an in-page viewer with previous and next, swipe, a counter and a shareable `#shot-N` link. A plain page (`plain.html`) carries the same content with no script and no animation. Without script the main page is still complete.
- Keyboard and mouse handling for the valve and charge motion sections (Flooded Pyrrhus burning gate, for example) is written and checked with host tests only; it has not been tried in the game yet, so it is not known to work there. The mouse points a virtual right stick and Mouse1 grabs, through the game's own controller code; holding Mouse1 while moving the mouse back and forth is meant to turn a valve (the grab is let go on the return sweep), and holding it at a charge feeds the final pull. The hint texts name the key for keyboard and mouse. `KZ3_MOUSE_STICK=0` turns the mouse stick off, `KZ3_VALVE_HOLD=0` the hold-and-move for valves.
- Optional autocomplete for those sections, off by default: set `autocomplete = hold` under `[motion]` in `keybinds.ini`, then holding L3 and R3 together for half a second finishes the valve or charge through the game's own completion, and releasing them returns the normal controls. Checked with host tests only.

### Changed
- When the game ends with an error, or its log shows that the update's patch folders or a Direct3D 12 graphics device were not found, the launcher says so in plain words, names the game's log file and what to do, instead of closing without a word.
- Setup, the console and the launcher check that the 1.14 update folder holds the two patch folders the game needs, `USRDIR/patch_data_ps3_sp` and `USRDIR/patch_data_ps3_mp`, with patch files in each (the installer's update page too). An update that was copied or extracted incompletely is refused with a message that names the missing folder and says to copy the whole update folder, instead of starting the game to a black screen (issue #47, reported by cklbk).
- The depth-of-field gather of the post-processing runs as native code by default with the 1.14 update (`KZ3_NATIVE_JOB_DOFGATHER=0` runs the original job code). Its output matched the original job on recorded jobs, and in a toggled test in Frozen Shores the frame rate window rose by about 2 % (24.03 to 24.53 fps).
- One audio mixer stage (the gain ramp of the K7a job) runs as native code by default with the 1.14 update (`KZ3_NATIVE_JOB_SND_K7A=0` runs the original job code). Its output matched the original job on 24 recorded mixer states, and in a toggled test in Frozen Shores each mixer call took about 14 % less time.
- Shader program lookups are cached by program identity, with every hit checked against the program bytes; in alternated test runs in Frozen Shores the frame rate window rose slightly (25.07 to 25.23 fps). `LD_PSO_MEMO_N=0` turns it off.
- The first-run check names a wrong region, a wrong game version, an encrypted file, or an unknown or modified `EBOOT` in plain words, and refuses unsupported or unknown ones.
- Online play: an `online.ini` whose server selection is ambiguous, or credentials without a clean configuration, are refused and the game stays offline. The network capture log no longer records tokens, certificate hashes or ticket offsets; `KZ3_NET_CAPTURE_PAYLOAD=1` logs the payload bytes again (#39, thanks @Tzeentchnet).

### Fixed
- First-run build steps now check that each step really wrote what it should, not only its exit code, and run in the install folder. When a build program cannot start because a runtime library (DLL) is missing or fails to load (Windows code 0xC0000135, 0xC0000142 and similar, or an "incorrectly installed" message), setup, the console and the launcher name the program and the likely cause (antivirus removal, incomplete install) instead of only showing an exit code. Install folders with spaces are covered by a test.
- Website: link buttons on the Channels page render as buttons again (and the section dividers have their rule back); the site check now fails when a class used in the page has no style rule.
- Importing from RPCS3 works when RPCS3 lists Killzone 3 as a single disc image (`.iso`) instead of a folder. The image is checked like one you pick by hand: a decrypted image is offered, an encrypted or unreadable one is refused with the reason.

## [0.1.10] - 2026-11-09 (pre-release)

### Fixed
- On Windows, game files with long names could not be written to the port's disk cache when the full path went past Windows' 260-character limit. The next area then failed to load, which showed as a black screen after the HAMR section in chapter 2 (Pyrrhus Evac). Cache files now have short fixed-length names, and the cache is filled again on the first start after updating; files cached by earlier versions are left in place and no longer used. Reported by TimothyDong (#38).

## [0.1.9] - 2026-11-04 (pre-release)

### Added
- The launcher creates `display.ini` (every display setting at its default) and `online.ini` (every key commented out, the game stays offline) in the settings folder at the first start when they are missing; an existing file is never changed.

### Changed
- The 3-bone vertex skinning of the animation SPU job runs as native code by default with the 1.14 update (`KZ3_NATIVE_JOB_SKIN=0` runs the original job code). Its output matched the original job bit for bit on recorded jobs, and in a toggled test in Frozen Shores each call took about a quarter less time.
- The Options > Display page keeps labels and values apart in languages with long labels: the value column is placed per language and stays one straight column, and a few rows added by the port use shorter labels. Checked on screen in Spanish, German, French, Italian and Russian; the other languages by measuring the text.
- The frame rate limit's tooltip on the Options > Display page now says the limit applies in missions, while menus and videos stay at 30.
- The log names the frame rate limit in force and its pacing tick (`[pace]` line) at the start and whenever the limit changes.

### Fixed
- After a language change, the menu pages the port rewrites (the Options pages) are no longer read back from the disk cache in the previous language, where they could show old text or fail to open.
- If the graphics driver cannot hand over the window's image for a frame, that frame is skipped and the window is resized again at the next one, instead of drawing into nothing.
- A DLC package without its licence key is skipped with one short line in the log.
- With FSR 1 upscaling on (`RSX_UPSCALE=fsr1`), a change of window size or resolution no longer leaves the upscaler working at the old size (from the Killzone 2 port).

### Removed
- The opt-in crash report upload (installer Advanced page option and the "Crash reports on or off" Start-menu entry). Nothing is sent after a crash any more; the game's own crash files and minidump stay on your PC.

## [0.1.8] - 2026-11-03 (pre-release)

### Added
- The main menu shows the port's name and version at the bottom right ("Project Helghast", then the version) in the game's own dim red text. When the launcher's optional new-version check has found a newer release, a second line says so in the game's language (18 languages, machine-translated; corrections are welcome). The launcher writes `port_version` and `newer_version` into `kz3.ini`; `KZ3_MENU_VERSION=0` hides the block. The game makes no network connection for it. Checked under Proton at 1280x720 with a translated line; host tests cover the text table.
- Game text that names PlayStation buttons (the Swap L1/L2 rows, "Hold down R2", START) follows the connected pad's glyph set, so an Xbox pad reads the Xbox names (`KZ3_TEXT_BUTTONS=0` turns this off). The motion tutorials show a stick text when the pad has no gyro. Checked with host tests and screenshots of the Advanced controls page under Proton with an Xbox and a PlayStation layout.

### Changed
- The upsample and depth-of-field passes of the post-processing SPU jobs run as native code by default with the 1.14 update (`KZ3_NATIVE_JOB_POST=0` runs the recompiled job instead). In a same-run toggle test on Frozen Shores a call took about 26-28 % less time (upsample) and 16-18 % less (depth of field), with identical output; no frame-rate change is claimed, because that scene is limited elsewhere.
- The renderer's vertex-reference step uses a faster path by default (`LD_REFS_FAST=0` switches it off). Its output was identical over 4000 vertex streams and the step fell from about 2.7 to 0.54 ms per frame. In scripted runs under Proton (three alternated pairs) the frame rate rose in two pairs and the slowest 1 % of frames and the frame-time spread were better in all three; hand play is not measured.
- The renderer runs the game's unscaled image copies a row at a time instead of a pixel at a time by default, also when a copy's source and destination overlap (`LD_NV3089_ROWS=0` restores the old loop), with output identical to the old copy on 20,000 random test copies. In scripted Frozen Shores runs under Proton (three alternated pairs) the time spent in these copies fell to about a fifth; no frame-rate change is claimed.
- The launcher log, the setup's kept log, the game log and the crash report keep no personal path. Your install folder shows as `%INSTALL%` (the rest of the path stays), your profile folder as `%USERPROFILE%`, and the `%APPDATA%` and `%LOCALAPPDATA%` folders keep those names. Every other absolute path (any drive such as `D:\` or `E:/`, a network share, or a Linux path such as `/mnt/...` or Proton's `Z:\home\...`) shows as `<path>\` plus only its last name, for example `<path>\EBOOT.BIN`. Relative paths and the game's own `/dev_bdvd/...` style paths are left alone. The setup's fallback (used when the bundled Python is missing) follows the same rule; it is covered by a source check, not yet run on Windows. The rule is covered by host tests.
- The saved pipeline list (`pso_keys.bin`) carries a header that names its layout. A list written by an older version is set aside and built again, so the first visit to each level after updating has some extra stutter once.

### Fixed
- When the update folder is wrong or incomplete, a start without the saved game inputs now says what is wrong with it (the same message the setup gives), instead of a general "inputs missing" line.
- `paths.json` and `kz3.ini` are written in one step, so an interrupted write cannot leave half a file; a hand-edited `kz3.ini` (repeated keys, comments, a non-UTF-8 byte) is read without an error and its other keys are kept. A `.copying` leftover of an interrupted move of your data or caches is cleaned on the next start.
- Switching between the install folder and the Windows user data folder no longer reports "%APPDATA% is not available" when only the `portable.txt` marker is missing, and if recording the new choice fails after the files moved, they are moved back and the message says so.
- `run.cmd` works in a folder whose path contains parentheses or spaces (checked with cmd.exe on Windows).
- A game-folder link that Windows only half made no longer leaves an empty folder behind: the next start clears it and tries again, and the message for Windows error 1392 names the possible causes (no junction support on that drive, or damage) and the safe step (an install folder on an NTFS drive such as C:).
- The first check's console line shows a log path that contains spaces in full, and the first check ends with one line, not a traceback, when its input ends early.

## [0.1.7] - 2026-10-29 (pre-release)

### Added
- The mouse works in the game's confirmation dialogs: hovering an option highlights it as the pad does (checked in Exit game, Quit to desktop and Reset to defaults) and a click picks it (checked in Exit game and Reset to defaults), under Proton on the 1.14 update.
- Optional gyro input from a DSU (cemuhook) server on this PC, for motion controls with pads that have sensors: off by default, set on the Layout and prompts page (checked with a test server only).

### Changed
- Motion Sensor Function now defaults to Off for a pad without motion sensors (an Xbox pad, for example), so the motion sections read the stick instead; the on-screen hint still says to turn the controller, and the change has not yet been tried at the valve section. A pad with sensors keeps the game's default.
- The light-probe SPU job runs as native code by default with the 1.14 update; `KZ3_NATIVE_JOB_LIGHTPROBES=0` runs the recompiled job instead. In a busy Frozen Shores scene it lowered that job's cost by about 40 % and raised the frame rate by about 0.7 frames/s (scripted runs, three alternated pairs under Proton; hand play is not measured).
- The Discord status text and the setting's help line now say "Playing Project Helghast", which is what Discord shows.

### Fixed
- A moved or renamed install folder (the portable zip unpacked, built, then moved) no longer reuses the build tree of the old folder: the next start empties `build/obj`, runs configure and compile again (the lifted code is kept) and says why in one line, instead of failing on the old paths or creating the old folder again. Recorded game paths below the old folder follow the move. The setup no longer proposes a previous install folder that holds `[`, `]` or `;` or no longer exists: it proposes the default folder and says why. Reported by @Rainy101 (#20).
- The setup and the portable zip's first check refuse an install or build folder whose path contains `[`, `]` or `;` with a plain message, instead of stopping at step 6 of 9 (configure) with a CMake compiler-detection error: the build tools cannot use such a folder name. Reported by @Rainy101 (#20).

## [0.1.6] - 2026-10-29 (pre-release)

### Added
- The setup finds a portable RPCS3 (an unzipped folder with `rpcs3.exe` beside its `config`) in Downloads, Desktop, Documents, the program-files and games folders, the drive roots and beside the installer, and accepts its `config` or `dev_hdd0` folder as the folder you pick. A moved, localised or OneDrive-redirected Desktop, Documents or Downloads folder is searched too (read from Windows' user shell folders; checked by host tests, not yet on Windows).
- The port's own screens follow the game's language through `lang\port_ui.tsv`, which the setup now installs next to `kz3.exe` (the translations are machine-made; corrections are welcome).
- Closing the window asks through the game's own exit dialog (in a level the pause menu opens first) instead of quitting at once.
- The window remembers its place and size between starts (`display.ini`). Maximizing the window switches to borderless full screen, and F11 toggles it.
- Options > Display > When unfocused (Keep running, Mute, Pause): what the game does when its window loses focus. Pausing does not apply in online play.
- Keyboard and mouse count as their own controller when a pad is connected, so local split-screen co-op can be played with one pad plus the keyboard and mouse (the keys act for player 1 until the game gives the keyboard a player).

### Fixed
- Exclusive full screen (Options > Display > Fullscreen, or `mode = fullscreen` in `display.ini`) resizes the picture after every switch, and if Windows refuses a frame in full screen the game drops to borderless full screen for the session and keeps drawing instead of freezing (the choice stays in `display.ini`; the Options row then reads Borderless). Checked under Proton, including forced failures; not yet confirmed on native Windows.
- In first person, the arms and weapon follow the view while you turn with the mouse instead of jittering against it. Checked under Proton in the jungle level: the arms stayed within about 1 pixel of the view (before: a spread of about 13 pixels, up to 66).
- The setup's log no longer keeps your Windows user name when a path is written in its escaped form (doubled backslashes, as in an error message or a list of paths) or URL-encoded. Reported by @feanor-noldorin (project-pyrrhus#9).
- `bump_version.py` keeps each file's line endings instead of writing Windows line endings when run on Windows. Reported by @feanor-noldorin (project-pyrrhus#9).
- The helmet visor keeps its authored field of view at any Field of view setting, and cinematics keep the game's own field of view (`KZ3_FOV_VISOR=0` and `KZ3_FOV_CINE=0` turn these off). Checked on the field-of-view test sheet and a start-up run.
- Audio: the audio thread is kept on the performance cores of hybrid CPUs. In our paired test runs the audio thread's missed deadlines fell from about 200 to about 41 per 10 seconds; the frame rate did not change.
- The game's clock calls use the Windows wall clock (an upstream ps3recomp fix, #633), so time reads advance as the game expects.
- On laptops with two GPUs, the game now asks Windows for the high-performance GPU instead of taking Windows' default adapter, and the log lists every GPU found and the one chosen. On the sister port, which shares this code, a player's log showed the integrated GPU chosen on a laptop that also has a dedicated GPU (reported by @feanor-noldorin, project-pyrrhus#13); not reproduced here. Checked under Proton; not yet confirmed on a hybrid laptop.
- Building the port from source on native Windows (Git Bash): the build scripts find a real Python (never the Microsoft Store shortcut), stop early with a clear message when git's line-ending conversion rewrote the sources, and the Linux-only host tests are skipped on Windows. Reported by @feanor-noldorin (project-pyrrhus#9).
- When the PC clock is behind the install's files (the build would repeat itself), the setup stops with a message that shows both times and how to set the clock.
- An update folder without `USRDIR\added_data_ps3.psarc.edat` is refused by the setup's first check as well as by its update page, with a message that names the file and says what it holds (the 1.14 menu screens, the multiplayer map scripts and files that override the disc's).
- The setup's folder hints offer only Killzone 3 dumps (other games' dumps on a drive root are not named), name every `.iso` file in the folder or one level down on a drive root beside the folder hints, and take the update's `USRDIR` as the update folder even when it holds a `PARAM.SFO` (reported by a player on Reddit). The interactive check stops with its FAIL lines when no input is left instead of repeating.

## [0.1.5] - 2026-10-28 (pre-release)

### Fixed
- Settings you add to `kz3.ini` by hand (for example `discord_presence = 1`) are kept when the game starts. Comments in the file are not kept.
- When the game opens a file to create, truncate or append to it, the request is read with the PS3's flag values. No visible change from this has been seen yet.
- When the setup stops, its message box says why (the same reason the log has), and the next start asks again for the file that was wrong. The EBOOT page refuses the disc's 1.00 EBOOT and names the update's USRDIR folder, where the 1.14 one is (#8, thanks @genericuser001).
- With a decrypted ISO as the disc dump, the first check no longer stops with "No module named 'iso9660'" (#15, thanks @MOW531).
- When a game-file check fails, the setup and the first start say which input failed (disc dump, 1.14 update or EBOOT), the path, what is there and what it must hold. They spot a swapped disc and update, or a drive root, and say which inputs passed. The README starts with a Windows quick start (#10, #12, #13, thanks @Tzeentchnet and @Jayinem).

### Added
- Options > Display > Discord status (On/Off, off by default): shows "Playing Killzone 3" and your chapter on your Discord profile through the Discord app on this PC; the choice is saved in kz3.ini (discord_presence).
- Start menu entry "Discord status on or off": shows whether the Discord status is on and switches it (the port tells the Discord app on this PC what to show on your profile; nothing is sent when it is off; the Discord app must be running).

## [0.1.4] - 2026-10-28 (pre-release)

### Fixed
- Mouse look no longer holds still and then jumps to a new direction in busy scenes (seen at the start of the first level): mouse, keyboard and pointer input is now read on every frame tick. In our tests at that spot the view follows the mouse without jumps.
- Opening Options > Wireless Controller or Options > Display after installing a new version no longer ends the level with error 20000: the game's file cache is rebuilt once when the installed version changes, so the first start after an update loads a little slower.
- The game log now records the scheduler and memory lines that tell us whether a fix is in your build.
- When the first start asks for the decrypted EBOOT, a folder is accepted too: the setup looks for EBOOT.elf in it and in its USRDIR folder, and says so when it is not there.

## [0.1.3] - 2026-10-28 (pre-release)

### Added
- A disc dump whose game archive is split into parts (data_ps3.psarc.66600, .66601, and so on, as a FAT32 drive stores it) is accepted as it is, by the setup, the first-run check and the game. A missing part is named.
- The Asian (BCAS25008) and Japanese (BCJS30066) discs are accepted as untested regions, and a 1.14 update from any of the four regions is accepted with any accepted disc (the setup shows a note when they differ; in our tests with US and EU discs it gave the same game data).
- The first run checks the disc's game archive against the known copy (A1) and says when it differs; the launcher log starts with the version line.
- A new page, docs/GETTING-FILES.md, shows what each of the three inputs must contain and what every first-run check code means.
- The game window shows the project's icon in its title bar and taskbar.

### Fixed
- The game stopped a few seconds after a level started (for example after the chapter 1 movie): the setup built the game with the wrong table of replaced functions for the 1.14 update. Install this version over the old one: it lifts and builds the game again.
- The game folders are given once: when the build is started later or a check fails, the first start checks the folders from the setup instead of asking for them again.

## [0.1.2] - 2026-10-28 (pre-release)

### Added
- A decrypted disc ISO works as the game source, next to a folder dump: the setup copies the game files it needs out of the image once (about 10 GB). An encrypted ISO is refused.
- The EU disc (BCES01007) is accepted as an untested region, with its own 1.14 update.
- The disc page reads the disc's title id and names it; picking PS3_GAME or USRDIR instead of the dump folder works too. Other games (for example Killzone Trilogy) are refused on that page, and the update must belong to the same release as the disc.
- Installing into a OneDrive folder is refused, and game files that are only online in OneDrive are named with what to do.

### Fixed
- On PCs in time zones west of UTC (the Americas) the build stopped with "manifest 'build.ninja' still dirty after 100 tries": installed files now carry the right local time. If an older install shows this, the first run now says so plainly; reinstall with this version.
- The setup log no longer lists the crash-report address.

## [0.1.1] - 2026-10-27 (pre-release)

### Added
- Opt-in crash reports: when turned on (installer, Advanced page, or "Crash reports on or off" in the Start menu), the launcher sends one scrubbed report after a crash; never a memory dump, never a crash from before you turned it on.

## [0.1.0] - 2026-10-27 (pre-release)

First published release: a Windows installer and a portable zip that check your own disc dump and 1.14 update, then
recompile and build the port on your machine.

### Added
- Windows installer and portable zip with a bundled compiler, one progress bar, a full install log, a desktop shortcut and an uninstaller.
- Opt-in check for a newer version (one anonymous request to GitHub, only when you turn it on).
- Update 1.14 as the base version, with its balance changes and Motion Sensor option (partial: not every 1.14 addition is checked yet).
- Ultrawide and widescreen: the 3D view follows the window's shape while the HUD, menus, subtitles and movies stay 16:9 and centred, with name tags on target (objective markers not yet checked).
- Field of view setting (Options > Display).
- Frame rate limit of 30, 60 or 120 (Options > Display).
- Bloom strength setting (Options > Display).
- Split-screen co-op campaign on one PC with two controllers (partial: the two views still sit slightly out of place).
- Botzone corner minimap drawn at 16:9 and 32:9 (checked in scripted runs).
- Gamepad support through SDL3, with the game's own controller options.
- Direct3D 12 renderer for NVIDIA GPUs; title screen, main menu, attract mode and in-level play (walk, aim, fire, cover, pause menu, HUD).
