# Requirements

What you need to play and to build the PC port of Killzone 3. Kept current as the port changes.
The port plays the campaign by hand but not yet at full speed (one chapter hand-played to its end, 2026-10-20), so each hardware figure below is marked measured or estimated;
measured values replace the estimates as they come in.

## What you need from your own copy of the game

| Item | Required | Details |
|---|---|---|
| **Killzone 3 disc, US release** | yes | Title ID **BCUS98234** (disc VERSION 01.01, needs PS3 system 3.55). The EU disc (**BCES01007**) is accepted as an untested region (the installer and `firstrun_check.py` warn; a player's report shows the same 1.14 EBOOT hash); the Asian disc (**BCAS25008**) and the Japanese disc (**BCJS30066**) are accepted as untested regions the same way (their 1.14 updates carry the same EBOOT as the US one, checked on our copy); other IDs (e.g. Killzone Trilogy) are refused, naming the id found and the four accepted ones. The update may be from any of the four regions: an update from another region gave the same game data in our tests (US and EU discs), the installer and `firstrun_check.py` (U1) warn, and an update with any other id is refused. It is staged under the disc's title id. A dump made on a FAT32 drive, where USRDIR holds `data_ps3.psarc.66600`, `.66601`, ... (numbered in order, no gap) instead of `data_ps3.psarc`, is accepted as it is: the installer, `firstrun_check.py` (the hash covers the parts joined in order) and the game (it reads the parts as one file) need no join step; a missing part is named. You make your own dump (a decrypted folder, as made by a PS3 or a disc dumper, or a decrypted ISO file; an encrypted ISO is refused); the port ships none of the game. Dump size: 41.4 GiB. |
| **Game update 1.14** | yes | The 1.14 update from your own console. The port is built on 1.14, the game's last version; it adds the option to turn off the mandatory SIXAXIS sections. |
| **Decrypted 1.14 EBOOT** | yes | The game's `EBOOT.BIN` is encrypted; the port needs `EBOOT.elf`, its decrypted form, made from your own copy of the 1.14 update (this project gives no decryption tools or instructions). No firmware is needed for this step. |
| **PS3 system firmware** | not currently (optional fonts) | Only for Chinese, Korean and Japanese text: an optional PS3 font folder from your own firmware files; Latin and Cyrillic use an open font. The port answers the PS3 system libraries itself (high-level emulation) and loads no firmware modules. If that changes (e.g. running Sony's SPURS module), the firmware file on the game disc (`PS3_UPDATE/PS3UPDAT.PUP`, 3.55) is enough. |
| **PlayStation Network account** | no | Single player needs no account. Online play runs on servers players host; no PSN account. |
| **DLC map packs** | optional (not supported yet) | Killzone 3's paid multiplayer map packs: **Retribution**, **Decimation** and **From the Ashes**. Update 1.14 looks for their levels (multiplayer levels 9 to 16) at startup and runs normally without them. Support is planned: the port would read your own installed packs the way it reads the update. Which pack holds which level is not yet checked. |
| **PlayStation Move, 3D TV** | no | Move + Sharpshooter is on the roadmap (a Move controller over USB/Bluetooth; a PS Eye or another camera for tracking). 3D output (side by side or top and bottom, from the game's own 3D mode) is on the roadmap too. |

## Hardware to play

The port is a native Windows x64 program using Direct3D 12. It is developed on Linux and tested mostly through Proton; native Windows 11 runs too.

**What limits the speed is the CPU, not the graphics card.** The game's main thread, the thread that records graphics commands and the threads that stand in for the PS3's six SPU processors each want a fast core. On every PC we measured, the graphics card was only 15 to 35 % busy. A faster graphics card adds no frames today; a faster CPU does. No tested PC holds 30 frames per second everywhere yet.

The example parts named in the CPU and GPU rows (Ryzen 5 5600X, Core i5-12400, Core i5-13600K, Radeon RX 570, Radeon RX 5700, GeForce GTX 1660 Super) are class estimates, not tested hardware; the tested parts are listed in each Basis column.

"Measured" below means a number from our own runs or from a player's log; "estimated" means we inferred it, with the reason in the Basis column.

| | Minimum: starts and runs, below 30 fps | Recommended: first levels near 29 fps, later levels about 23 to 27 | Basis |
|---|---|---|---|
| **OS** | Windows 10 64-bit, or Linux with Proton | Windows 11, or GE-Proton 11-14 | Measured: the installer-built game reached the menus on Windows 11 and on a Windows 10 test machine that had no graphics card, using Windows' software renderer; Windows 10 with a real graphics card has not been tested. Every frame-rate figure below is from Linux with GE-Proton 11-14 (players) or a similar Proton (our tests); no frame rate has been logged on native Windows. GE-Proton 11.15 draws green squares in one player's report (#73), so 11-14 is the known-good version. A native Linux build is planned |
| **CPU** | 6 cores / 12 threads, 2020 or newer, about 4.5 GHz or more (Ryzen 5 5600X, Core i5-12400 class). SSE4.1 required; AVX and FMA are not needed | 6 cores / 12 threads or more at about 5 GHz (Ryzen 5 7600X, Core i5-13600K, Core i7-12700KF) | Recommended row, measured: Ryzen 5 7600X + RTX 4060 Ti, first mission 29 fps average (45 to 56 % of 5-second windows at 29 or more, 8 to 11 % under 25), later levels 23 to 27 fps average; Core i7-12700KF + RTX 4060, Frozen Shores 24 to 30 fps. Minimum row, estimated: we measured nothing between Core i7-8700 (6 cores, 2017) + RTX 2060 at 9 to 12 fps in Frozen Shores and the two machines above, so the 2020-class chip is interpolated. Below that, measured: Core i7-7700HQ (4 cores / 8 threads) about 6 fps (an older build). A slower CPU runs the game, at those lower rates |
| **RAM** | 8 GB | 16 GB | Measured: the running game uses about 3.4 GB (4 GB guest memory window plus the runtime). Tested on PCs with 23 to 48 GB; the 8 GB figure is estimated from that use, not from a frame-rate run on an 8 GB PC |
| **GPU** | Direct3D 12 card with 4 GB VRAM (GeForce GTX 1050, Radeon RX 570 class or better) | GeForce RTX 2060 / GTX 1660 Super, Radeon RX 5700 or newer, 6 GB VRAM or more | Measured: the game rendered without graphics errors on GTX 1050 Mobile 4 GB, RTX 2060 6 GB, RTX 4060 8 GB, RTX 4060 Ti 8 GB and Radeon RX 5500 XT 8 GB. Graphics-card load was 15 % (GTX 1050 Mobile), 33 % (RTX 2060) and about 30 % (RTX 4060, 4060 Ti). Estimated: the recommended card is a safety margin for higher internal resolutions, which are planned; AMD and Intel GPU speed is untested, and so is VRAM use |
| **Disk** | 45 GB | 60 GB on an SSD | Measured: 41.4 GiB game dump + 0.1 GiB update + the port. Level streaming reads the game archive; an SSD is estimated to help, no hard-disk run was made |
| **First-run build** (installer) | 8 GB RAM, about 2 GB disk for the install and the build (measured 1.7 GB: 0.55 GB installed files + 1.1 GB build folder), plus about 1.5 GB of game data unpacked while playing (measured 1.4 GB after four sessions), about 10 minutes on a fast PC, longer on slower ones | 16 GB RAM, 8+ cores (the first build of the portable zip took 567 to 647 s in Proton test runs on our test machine, 2026-10-29; an optional shader warm-up adds about 17 min and is off by default because it does not yet carry over to the next session) | The installer lifts and compiles the game's code from your own EBOOT once with the bundled clang: about 0.75 GB per compile job and 2.3 GB for the lift, so 4 jobs fit in under 4 GB; jobs follow free memory and cores. Slower CPUs take longer. On PCs with 8 GB or less the installer picks a low-memory build (one compile job, chosen automatically): measured 2026-10-15 under Proton inside an 8 GB memory cap with no swap, it finished with a 2.8 GB peak in 49 min on 20 fast cores (the default 4-job build: about 3.6 GB of process memory, 10.6 min); slower PCs take longer. |
| **Controller** | keyboard and mouse | a gamepad (XInput; DualShock/DualSense through Steam Input) | Keyboard and mouse work in the menus and in levels (mouse look; sensitivity under Options > Mouse). In the confirmation dialogs the mouse hovers in Exit game, Quit to desktop and Reset to defaults and clicks in Exit game and Reset to defaults; other dialogs are not checked with the mouse yet. Button prompts follow the device in use: PS3, PS4/PS5, Xbox or keyboard keys (Options > Controller > Button prompts). Keyboard and mouse count as their own controller when a pad is connected, so split-screen co-op can be played with one pad plus the keyboard and mouse (the keys act for player 1 until the game gives the keyboard a player); two pads work as before. |

## Hardware to build the port yourself

The port's executable is generated from the game's own code, so a public release may have to be "bring your own disc,
build it yourself" (see the end). Building needs more than playing:

| | Minimum | Recommended | Basis |
|---|---|---|---|
| **OS** | Linux with Nix (the toolchain is a Nix flake; NixOS is the developer's system) | same | The installer and portable zip build the port on Windows with a bundled compiler (native Windows 11, 2026-10-21); the Nix flake steps here are the Linux developer build |
| **RAM** | 16 GB (builds with 1-2 compiler jobs) | 32 GB | Each generated code chunk peaks at 2.4-2.8 GB while compiling; the build keeps 8 GB free and runs at most 4 jobs |
| **CPU / time** | any x86-64 | 8+ cores | First-run build: about 10 minutes on a fast PC, longer on slower ones (567 to 647 s for the portable zip in Proton test runs, 2026-10-29); incremental builds after a change 5-7 minutes at 4 jobs |
| **Disk** | 60 GB free beyond the game dump | 100 GB, SSD | Generated code 0.3 GB, build tree 1.7 GB, plus analysis data (optional extracted assets add ~31 GB) |

## Distribution and online play
- **Distribution model** (decided): sources, plus an installer that builds on the player's machine: the Inno
  Setup setup .exe (checks the disc dump, update and decrypted EBOOT) and a portable zip for Proton/Steam Deck
  ship our runtime, lifter and compiler but no game code, and lift and compile from the player's own EBOOT on first
  run. A pre-built exe would contain the game's code in translated form, so it stays out unless decided otherwise after
  legal advice. Licences (ps3recomp MIT; no RPCS3 code) allow either. The first-run build's time and RAM are in the
  "First-run build" row above.
- **Online play**: the game's own network code against a self-hosted Medius-compatible server that players or
  the community run; a self-hosted Nakama server (with instructions) is the alternative. The port does not connect
  to PS Rewired, the community service that keeps the original PS3 game online. Multiplayer is in progress.
- **Other regions** (European and other releases): untested. The EU disc (BCES01007) is accepted as an untested
  region: a player's first-run log (2026-10-28) shows the same 1.14 EBOOT hash as the US version. The Asian disc
  (BCAS25008) and the Japanese disc (BCJS30066) are accepted as untested regions too: their 1.14 updates carry the same
  EBOOT as the US one (checked on our copy). Other regions are not accepted yet.
