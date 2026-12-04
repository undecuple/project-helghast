# Windows portable build window

Open `Helghast Setup.exe` manually. Select your game files and follow the existing build script's progress. The window shows **Resume** for an unfinished build, **Rebuild** when the recorded build needs recompiling, and **Already built** when the game is ready. `run.cmd` still works as the console fallback.

## Packaging proposal

The person preparing the Windows portable release runs `build.ps1` from the release commit against the staging folder of that release. PowerShell and the Windows .NET Framework C# compiler are used to produce the EXE. The script places it beside `run.cmd` and copies the Spanish catalog to `helghast-setup/locales/`.

Run this from the source checkout, using the release staging directory for PortableRoot:

    .\tools\release\portable-setup\build.ps1 -PortableRoot "C:\path\to\portable-stage"

Before publishing, verify that the build succeeded, compare the SHA-256 of the EXE in the archive with the staged EXE, and extract the archive to a clean folder. On Windows, check that the window opens, reads the first-run script's progress, and that `run.cmd` still opens the console flow. The release manifest and any automated packaging changes are for a follow-up agreed with the maintainer.

## Asset and source attribution

- `header.png` is undecuple's Project Helghast banner, identical to `assets/banner.png`. The project NOTICE documents Rajdhani under SIL OFL 1.1. Attribution and terms for redistribution of the artwork in the executable are pending confirmation with the maintainer.
- `setup.ico` is based on artwork supplied by the maintainer. The exact source variant and redistribution terms are pending confirmation.
- The Spanish catalog and template are original contributions developed with Codex assistance. They carry MIT SPDX headers.
- `FolderPicker.cs` is an MIT-licensed C# wrapper developed for this contribution with Codex assistance. It uses Microsoft's documented IFileDialog and IShellItem interfaces. Windows provides the dialog at runtime.
