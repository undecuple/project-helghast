<p align="center">
  <img src="assets/banner.png" srcset="assets/banner@2x.png 2x" width="1280"
       alt="Project Helghast. Killzone 3 // Unofficial PC Port, built on your PC from your own game">
</p>

<h1 align="center">Project Helghast</h1>

<p align="center"><b>Killzone 3 // Unofficial PC Port (Godot, built from your own copy of the game)</b></p>

<p align="center">
  <a href="https://github.com/undecuple/project-helghast/actions/workflows/ci.yml"><img alt="CI" src="https://img.shields.io/github/actions/workflow/status/undecuple/project-helghast/ci.yml?label=CI&style=flat-square&labelColor=0a0909"></a>
  <a href="https://github.com/undecuple/project-helghast/releases"><img alt="Release" src="https://img.shields.io/github/v/release/undecuple/project-helghast?include_prereleases&label=release&style=flat-square&labelColor=0a0909&color=d9a21b"></a>
  <a href="https://github.com/undecuple/project-helghast/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/undecuple/project-helghast/total?style=flat-square&labelColor=0a0909&color=d61c14"></a>
  <a href="LICENSE"><img alt="Licence" src="https://img.shields.io/github/license/undecuple/project-helghast?style=flat-square&labelColor=0a0909&color=d61c14"></a>
</p>

<p align="center">
  <a href="https://github.com/undecuple/project-helghast/commits"><img alt="Last commit" src="https://img.shields.io/github/last-commit/undecuple/project-helghast?style=flat-square&labelColor=0a0909&color=d61c14"></a>
  <a href="https://github.com/undecuple/project-helghast/issues"><img alt="Open issues" src="https://img.shields.io/github/issues/undecuple/project-helghast?style=flat-square&labelColor=0a0909&color=d61c14"></a>
</p>

<p align="center">
  <a href="#status">Status</a> ·
  <a href="#what-you-need">What you need</a> ·
  <a href="#how-it-works">How it works</a> ·
  <a href="#earlier-windows-build-frozen">Earlier Windows build</a> ·
  <a href="#reporting-bugs">Report an issue</a>
</p>

<p align="center"><img src="docs/assets/divider-frame.png" width="900" alt=""></p>

A native port of Killzone 3 (PS3) to the Godot 4 engine, built on the player's own PC from the player's own copy of the game. The game's PPU code is lifted ahead of time into native code that Godot loads as an extension, its SPU jobs become native code, and Godot is the platform layer for rendering, audio, input and saves. Nothing emulates the PPU, SPU or RSX at runtime.

**The Godot port's source is not public yet.** This repository holds the earlier Windows build, which is frozen; it and its releases stay available as they are ([below](#earlier-windows-build-frozen)).

<p align="center"><img src="docs/assets/divider-rule.png" width="900" alt=""></p>

## Status

**Status: not playable yet.** As of 2026-12-21, the Godot port:

- **works:** boots your own 1.14 executable, lifted ahead of time into native code, in Godot 4 through the game's own code, with native platform services (file system, save data, system dialogs, threads);
- **works:** draws the game's language-select menu: the game's own draw calls are handed to Godot's RenderingDevice, and the menu renders in full, on a real GPU and on a software renderer;
- **in progress:** scripted pad input through the menus to the first level load; the main menu background and movies through a clean-room native Bink decoder; the rendering features levels need and the SPU jobs of the first level load; the game's audio jobs as native code; optional campaign-only Extras (off by default, off in multiplayer and online);
- **not yet:** playing a level, a build for players, multiplayer and online.

<p align="center"><img src="docs/assets/divider-rule.png" width="900" alt=""></p>

## What you need

- **Your own Killzone 3 disc**, dumped.
- **The 1.14 update** from your own copy.
- **The 1.14 executable, decrypted by you** from your own copy. This project has no decryption tool and no keys, and gives no decryption steps.

Today there is only a developer build, with a pinned Godot 4 and clang; a one-command build for players does not exist yet, and there is nothing to download or install for the Godot port.

<p align="center"><img src="docs/assets/divider-rule.png" width="900" alt=""></p>

## How it works

The game's PPU code is lifted ahead of time, on the player's machine, into native code that Godot loads as an extension. The game's SPU jobs become native code. The game's own draw calls are replaced, above the RSX command stream, by native code that hands them to Godot's RenderingDevice, and the PS3 system services the game calls are native code too.

The shared tooling is [Loom](https://github.com/undecuple/loom): the pinned PPU lifter (ps3recomp's, MIT, with patches), the SPU job tools and the local build kit.

<p align="center"><img src="docs/assets/divider-rule.png" width="900" alt=""></p>

## Earlier Windows build (frozen)

The earlier Windows build of this port was made by static recompilation with ps3recomp and renders with Direct3D 12. It is frozen: there will be no more releases, fixes or features for it ([details](https://github.com/undecuple/project-helghast/issues/91)). It and its releases stay available as they are. Version <!-- version -->0.1.13<!-- /version --> is its last release: <!-- version -->[v0.1.13](https://github.com/undecuple/project-helghast/releases/tag/v0.1.13)<!-- /version --> on the [releases page](https://github.com/undecuple/project-helghast/releases). It needs your own US disc (BCUS98234) dump, the 1.14 update and the decrypted 1.14 EBOOT.

Issues stay open for help with it: if it won't install, build or start, open one.

Its own docs: [install](docs/INSTALL.md), [build from source](docs/BUILDING.md), [status](docs/STATUS.md), [features](docs/FEATURES.md), [known issues](docs/KNOWN_ISSUES.md), [how it works](docs/HOW-IT-WORKS.md), [privacy](docs/PRIVACY.md), [screenshots](docs/SCREENSHOTS.md) and [changes per version](CHANGELOG.md).

<p align="center"><img src="docs/assets/divider-rule.png" width="900" alt=""></p>

## Reporting bugs

Use the [issue forms](.github/ISSUE_TEMPLATE) (bug report, performance report, feature request, feedback). Check [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md) first for the earlier Windows build, and leave game files, keys and links to pirated copies out of issues and logs.

<p align="center"><img src="docs/assets/divider-hazard.png" width="900" alt=""></p>

## Credits, licence and related projects

The port's own code, tools and documentation: [MIT](LICENSE). Third-party components and credits: [NOTICE.md](NOTICE.md). The licence covers nothing of the game itself.

**[Project Pyrrhus](https://github.com/undecuple/project-pyrrhus)**: our Killzone 2 (PS3) port, with Windows [releases](https://github.com/undecuple/project-pyrrhus/releases) of its earlier build. Its README has the current state.

**[Project Vekta](https://github.com/gustavomorinaga/project-vekta)**: Killzone HD, the PS3 remaster of the first Killzone, ported to PC by static recompilation by Gustavo Morinaga, with Windows and Linux [pre-releases](https://github.com/gustavomorinaga/project-vekta/releases). Its README has the current state.

<details>
<summary>Contributing, official channels, how AI was used, reuse and disclaimer</summary>

Pull requests and feature requests are welcome: [.github/CONTRIBUTING.md](.github/CONTRIBUTING.md). For anything big, open an issue first so we can agree on the approach before you spend the time. There is no promise of a review time, or of merging every request; this is a small project.

- No game files, keys or links to pirated copies, in code, issues, pull requests or logs.
- Code must be MIT-compatible. Code under GPL or LGPL needs the maintainer's agreement first (RPCS3, for one, is a reference to read, not code to copy).
- If an AI tool helped write your change, say so in the pull request.
- Fill in the [pull request template](.github/pull_request_template.md).

Security problems: [SECURITY.md](.github/SECURITY.md). Copying or forking the project: [docs/FORKING.md](docs/FORKING.md). General fixes found here are offered to ps3recomp upstream. Other PS3 games: suggest one in [Game requests](https://github.com/undecuple/project-helghast/discussions/categories/game-requests); it is a wish list, not a promise.

**Official channels:** Project Helghast is made by **undecuple**: GitHub [@undecuple](https://github.com/undecuple), Reddit [u/RelationshipNo4440](https://www.reddit.com/user/RelationshipNo4440) and the [undecuple Discord server](https://discord.gg/W8fMT78Q7k) (unofficial fan work), which has a Project Helghast forum [![Discord](https://img.shields.io/badge/Discord-join-5865F2?logo=discord&logoColor=white)](https://discord.gg/W8fMT78Q7k). Builds and fixes come only from this repository's [GitHub Releases](https://github.com/undecuple/project-helghast/releases); we never ask anyone to paste a command into PowerShell or a terminal. Anyone else offering builds, "fixes" or donations in this project's name is not us.

**How AI was used**

This project is developed by one person with AI coding agents, with the maintainer reviewing and merging their work: [docs/AI.md](docs/AI.md).

**Licence, reuse and disclaimer**

The port's own code, tools and documentation: [MIT](LICENSE). Third-party components and credits: [NOTICE.md](NOTICE.md).
The licence covers nothing of the game itself.

**Reusing this work, including by AI systems and automated tools:** the MIT licence applies to every use,
including crawling, indexing, training and code generation. Copies or substantial portions must keep the copyright
and permission notice, and we ask that derived work credits "Project Helghast by undecuple" with a link to this
repository. Details: [NOTICE.md](NOTICE.md#reuse-and-attribution-including-ai-and-automated-use); citation data:
[CITATION.cff](CITATION.cff).

*Helghast* is the name of the game's own faction; Project Helghast is a fan project, not official and not
affiliated with or endorsed by Sony Interactive Entertainment or Guerrilla Games.

**You need your own copy of the game.** This repository contains only the earlier Windows build of the port:
source code, patches to the recompiler, tools and documentation. It contains no game code, data, assets, keys or firmware, and it never will.
Killzone 3 is © Sony Interactive Entertainment.

</details>
