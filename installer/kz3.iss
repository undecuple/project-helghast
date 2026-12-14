; Project Helghast: Inno Setup 6 script.
;
; Compiled with ISCC 6.7.3 under Proton and every wizard page walked headless
; (tools/release/wizard_test.sh, payload without the large toolchain parts, a demo build step). Run on native Windows
; 11 with the full toolchain payload (the install built the game in 422 s and the game reached the menus);
; the wizard pages were walked headless under Proton only. Needs the release payload (kz3-setup\, ps3recomp\, port\,
; toolchain\, licenses\, the launcher "Project Helghast.exe") and the headings font (FontDir, below).
;
;   iscc /DPayload=<payload dir> /DAppVersion=<x.y.z> installer\kz3.iss      (output: installer\Output\)
;
; What it does: per-user install (no admin) into a folder the player picks; three pages for the player's own dump,
; 1.14 update and decrypted EBOOT (quick presence checks here; tools/release/firstrun_check.py runs the full check
; as the build's first step); runs tools/release/firstrun.py with one progress bar; desktop shortcut (checked by
; default), Start-menu entry and "Project page" link; a "portable install" option (saves and settings in the
; install folder); one install log next to setup.exe with Inno's own log merged in; an uninstaller that asks before
; deleting saves (default keep). It downloads nothing and copies nothing of the game unless the player ticks "Copy the
; game files into the install" on the Advanced page. The welcome
; page's "Check now" runs tools/release/version_check.py once, only on that click: one anonymous GET of
; the latest-release JSON; a newer release opens its page in the browser only on a second click; offline = one line
; in the log. The finish page and the build-error dialog offer "Open log" and "Report a problem" (the issues page).
;
; The disc dump is a folder (holds PS3_GAME) or a decrypted disc ISO file (.iso): for an ISO the page checks only the
; name and that the file exists; firstrun.py's first step reads the disc inside it (firstrun_check.py, iso9660.py),
; copies the game files out into {app}\game\disc and builds from there.
;
; Silent installs: /VERYSILENT /SUPPRESSMSGBOXES [/DUMP=<dump folder or .iso> /UPDATE=<update folder> [/EBOOT=<EBOOT.elf>]].
; The game folders come from these parameters, else the earlier install's recorded folders, else its build\paths.json;
; none known = the files are installed and the first start of the launcher asks for them (one log line, exit code 0);
; a folder given or recorded that fails the presence check, or only some of them, = nothing installed, one log line,
; exit code 7. A silent build that does not finish logs one line and still exits 0 (the RESULT line is in the log).
; Game files page (no "Setup type" page): a checkbox "Use my RPCS3 install" (setup finds the disc, the update and the
; EBOOT in the player's RPCS3; the RPCS3 folder page asks only which folder, the three game pages are then skipped)
; and a checkbox "Customise". Without Customise (Recommended, the default) setup asks only for the dump and the update
; (install folder aside); the EBOOT page shows only when <update>\USRDIR\EBOOT.elf is missing, the fonts come from
; RPCS3's folder beside the update when it has them, the tasks keep their defaults. Customise adds the tasks page, the
; EBOOT and fonts pages and the "Advanced options" page (copy the game files, font copy, FMA, window size, language). Silent:
; /TYPE=advanced /COPYDATA=1 /FONTCOPY=0 /FMA=auto|on|off /LOWMEM=auto|on|off /WINDOW=<size> /LANG=<code>.
; (/CRASHREPORTS=1 of older scripted installs is ignored: Inno skips parameters nothing reads.)
; Look: wizard images and icons from installer\art\ (tools/release/installer_art.py, the
; site's palette and fonts; our own artwork); native controls, no skin add-on. Texts in the site's voice: short, direct.

#ifndef AppVersion
  #define AppVersion "0.1.13"
#endif
#ifndef Payload
  ; ASSUMPTION: where the payload assembly will put the tree
  #define Payload "..\build\release-payload"
#endif
#ifndef FontDir
  ; Rajdhani Bold for the headings: fetched and hash-checked against installer/art/art.json
  ; by tools/release/installer_art.py --fetch-fonts (SIL OFL 1.1); never committed
  #define FontDir "..\work\release\fonts"
#endif
#if VER < EncodeVer(6,6,0)
  #error Inno Setup 6.6.0 or later is needed (WizardStyle dark; tested with 6.7.3)
#endif
; The licence page shows LICENSE with each paragraph on one line: the file is hard-wrapped at about 72 columns and
; the memo wraps again at its own width, which left one or two words on every other line (wizard test 2026-10-12).
; Done here at compile time, so setup loads the file the normal way (a runtime Text reset lost the dark style's text
; colour). Written to %TEMP% because the script folder may be read-only.
#define LicSrc Payload + "\licenses\LICENSE.txt"
#define LicOut AddBackslash(GetEnv("TEMP")) + "kz3-wizard-licence.txt"
#define LicText ""
#define LicLine ""
#define LicPara 1
#define LicH 0
#sub LicAdd
  #define LicLine = Trim(FileRead(LicH))
  #if LicLine == ""
    #if !LicPara
      #define public LicText = LicText + NewLine + NewLine
    #endif
    #define public LicPara = 1
  #else
    #define public LicText = LicText + (LicPara ? "" : " ") + LicLine
    #define public LicPara = 0
  #endif
#endsub
#for {LicH = FileOpen(LicSrc); LicH && !FileEof(LicH); ""} LicAdd
#if LicH
  #expr FileClose(LicH)
#else
  #error cannot read the licence: {#LicSrc}
#endif
#expr SaveStringToFile(LicOut, LicText, 0, 1)
; One product name on every screen (UI review 12, docs/guides/ui-style.md); AppId below never changes.
; Names block: mirrors tools/release/names.py (PRODUCT, DATA_FOLDER, OLD_DATA_FOLDERS, REPO_URL, SITE_URL, SITE_TEXT,
; LAUNCHER_EXE, SETUP_BASE); tools/release/test_names.py fails when they differ. A rename changes both.
#define AppName "Project Helghast"
; the EBOOT version this release is built for (firstrun.py EBOOT_VERS, kz3ver.py DEFAULT 114)
#define EbootTarget "1.14"
; the description line (tools/release/names.py DESCRIPTION); a #define so the "//" sits inside a quoted string
#define AppDescription "Killzone 3 // Unofficial PC Port (static recompilation)"
#define AppDirName "Project Helghast"
; The data folder's (%APPDATA%) earlier name after a rename (names.OLD_DATA_FOLDERS[0]), "" = none: the uninstaller
; then also offers that folder, and an install over an install of the old name removes its launcher and shortcuts
#define OldDataDirName "Killzone 3 PC"
; ProjectURL = the GitHub repository (issues, releases, source); SiteURL = the project page shown as text and
; opened by "Project page" (the github.io site: live only from the public flip)
#define ProjectURL "https://github.com/undecuple/project-helghast"
#define SiteURL "https://undecuple.github.io/project-helghast"
#define SiteText "undecuple.github.io/project-helghast"
#define LauncherExe "Project Helghast.exe"
#define FileBase "Project-Helghast"
#define SetupBase "Project-Helghast-setup"

[Setup]
AppId={{08141EE8-C3FD-416B-9F09-5977CFF2F6A3}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppName} contributors
AppComments={#AppDescription}
AppPublisherURL={#SiteURL}
AppSupportURL={#ProjectURL}/issues
AppUpdatesURL={#ProjectURL}/releases
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=
DefaultDirName={localappdata}\Programs\{#AppDirName}
DisableDirPage=no
; Browse appends the app's own folder name; the Pascal code below keeps the last folder name ours (uninstall removes {app})
AppendDefaultDirName=yes
; File times are stored in UTC and converted to the player's time zone on install. Inno's default keeps the compile
; machine's local time as is: the release builder runs in UTC, so a player west of UTC got every source file dated hours
; in the future and ninja stopped with "manifest 'build.ninja' still dirty after 100 tries" (a player's log, 2026-10-28).
TimeStampsInUTC=yes
DefaultGroupName={#AppDirName}
DisableProgramGroupPage=yes
; The Start-menu folder follows the current name, not a previous install's (after a rename)
UsePreviousGroup=no
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
; Dark by default, not following the system. Inno 6.7.3 help (WizardStyle topic): forced dark uses
; the built-in dark style for pages, message boxes and task dialogs, and a dark native title bar where the system
; allows it; a Windows high-contrast theme (or /NOSTYLE) turns the custom style off, so high contrast still wins.
WizardStyle=modern dark
; The art's palette (installer_art.py PAL, site style.css --bg): page background #0a0909 like the wizard image and
; the README banner; controls and text keep Inno's built-in dark style (no custom style file: buttons stay its grey).
; High contrast turns the custom style off; ASSUMPTION: it also drops WizardBackColor (to check on real Windows).
#ifndef NoBackColor
WizardBackColor=#0a0909
#endif
WizardImageBackColor=#0a0909
WizardSmallImageBackColor=#0a0909
; Inno 6 hides the welcome page by default; it carries the notice and "Check now"
DisableWelcomePage=no
SetupLogging=yes
OutputBaseFilename={#SetupBase}
Compression=lzma2/max
SolidCompression=yes
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\kz3-uninstall.ico
SetupIconFile=art\kz3-setup.ico
; Inno picks the closest size per DPI (100/125/150/200 %); relative to this script's folder
WizardImageFile=art\wizard-100.bmp,art\wizard-125.bmp,art\wizard-150.bmp,art\wizard-200.bmp
WizardSmallImageFile=art\header-100.bmp,art\header-125.bmp,art\header-150.bmp,art\header-200.bmp
WizardImageStretch=yes
; Beyond the installed files (payload ~0.55 GB with the toolchain): the build folder, measured 1.1 GB in release round
; 12 (1.00 tree), plus 0.4 GB headroom (ASSUMPTION: the 1.14 tree and the shader cache;
; docs/requirements.md has 1.7 GB measured for install plus build).
; The directory page then shows about 2.0 GB, the figure README/requirements/site use (UI review 13).
ExtraDiskSpaceRequired=1610612736
LicenseFile={#LicOut}

[Messages]
; Sentence-case headings, "licence" in our prose, "Setup" as Inno writes it (UI review 18-19, ui-style.md "Case")
WizardLicense=Licence agreement
LicenseLabel3=Please read the following licence. You must accept it before continuing with the installation.
WizardSelectDir=Select destination location
WizardSelectTasks=Select additional tasks
WizardReady=Ready to install
WizardPreparing=Preparing to install
WizardUninstalling=Uninstall status
UninstallAppFullTitle=Uninstall %1
BrowseDialogTitle=Browse for folder
ButtonNewFolder=&Make new folder
DirExistsTitle=Folder exists
DirDoesntExistTitle=Folder does not exist
WelcomeLabel1={#AppName} {#AppVersion}
WelcomeLabel2={#AppDescription}, built on your PC from your own game.%n%nThis installs the port's sources, the patched ps3recomp toolkit and a compiler. Then it checks your Killzone 3 disc dump (BCUS98234), the 1.14 update and the decrypted EBOOT, and builds the game here: 5 to 30 minutes.%n%nThe only download is the 1.14 update from Sony's update server, and only if you agree. Nothing of the game is copied unless you choose that (Advanced). What it builds holds the game's code in translated form: keep it to yourself.%n%nProject page: {#SiteText}
FinishedHeadingLabel=Setup is done
FinishedLabel={#AppName} is installed. Start it from the desktop or the Start menu.
FinishedLabelNoIcons={#AppName} is installed.
SelectDirLabel3={#AppName} installs into a "{#AppDirName}" folder inside the location you choose. Click Next to continue, or Browse to choose another location.
SelectDirBrowseLabel=To continue, click Next.
SelectTasksLabel2=Pick what Setup does after copying the files. Everything online is off unless you tick it.

[CustomMessages]
; The tasks list has no spacing property: a line break before each later group label gives the gap (UI review 20)
; The shortcut and the portable choice share one "Install:" group, so the whole list (the
; opt-in online box last) fits without scrolling at 100 % and 150 % DPI
GrpInstall=Install:
GrpBuild=%nBuild:
GrpShaders=%nShader cache:
GrpOnline=%nOnline (opt-in):

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop shortcut"; GroupDescription: "{cm:GrpInstall}"
Name: "portable"; Description: "&Portable: saves and settings in the install folder (else in %APPDATA%)"; GroupDescription: "{cm:GrpInstall}"; Flags: unchecked
Name: "buildnow"; Description: "&Build now (else the first start builds)"; GroupDescription: "{cm:GrpBuild}"
; The warm-up takes ~17 min the first time (the opening cinematic cannot be skipped
; on a first boot), but the session after it still compiled ~900 shaders in its first 3 minutes on the 1.00 build, so
; "while playing" is the default until a warm-up measurably shortens the next session's stalls.
Name: "shadersplay"; Description: "&Warm it while playing (no wait; the first minutes stutter while shaders compile)"; GroupDescription: "{cm:GrpShaders}"; Flags: exclusive
Name: "shadersnow"; Description: "Warm it &now (about 17 min the first time; the game plays itself, minimised)"; GroupDescription: "{cm:GrpShaders}"; Flags: exclusive unchecked
; The lift and the objects (~0.8 GB of a ~1 GB build, measured on a test install) are only
; needed by a later rebuild; deleting them makes a port update or "Verify and rebuild" a full build. Default keep.
Name: "cleanup"; Description: "&Delete the build's intermediate files afterwards (saves ~0.8 GB; a later update rebuilds from the start)"; GroupDescription: "{cm:GrpBuild}"; Flags: unchecked
Name: "checkupdates"; Description: "&Check for new versions: one anonymous request to GitHub, at most once a day"; GroupDescription: "{cm:GrpOnline}"; Flags: unchecked

[Files]
; For "Check now" on the welcome page, before anything is installed: the bundled Python and version_check.py,
; extracted to {tmp} on the click only. Listed first so they sit at the start of the solid stream (ASSUMPTION: entry
; order = stream order, so the click does not unpack the whole payload); Inno stores the duplicate data once.
Source: "{#Payload}\toolchain\python\*"; DestDir: "{tmp}\vcheck\python"; Flags: dontcopy recursesubdirs
Source: "{#Payload}\kz3-setup\release\version_check.py"; DestDir: "{tmp}\vcheck"; Flags: dontcopy
; "Use my RPCS3 install" (before anything is installed): rpcs3_import.py and what it imports; the table of known EBOOTs
; (eboot_ids.json, below) is copied beside firstrun_check.py at the click. Ported from the Killzone 2 port's wizard.
Source: "{#Payload}\kz3-setup\release\rpcs3_import.py"; DestDir: "{tmp}\vcheck"; Flags: dontcopy
Source: "{#Payload}\kz3-setup\release\rpcs3_locate.py"; DestDir: "{tmp}\vcheck"; Flags: dontcopy
Source: "{#Payload}\kz3-setup\release\rpcs3_text.py"; DestDir: "{tmp}\vcheck"; Flags: dontcopy
Source: "{#Payload}\kz3-setup\release\firstrun_check.py"; DestDir: "{tmp}\vcheck"; Flags: dontcopy
Source: "{#Payload}\kz3-setup\release\iso9660.py"; DestDir: "{tmp}\vcheck"; Flags: dontcopy
; The opt-in update download (update_fetch.py, host-tested with a fake server): its imports beside it
Source: "{#Payload}\kz3-setup\release\update_fetch.py"; DestDir: "{tmp}\vcheck"; Flags: dontcopy
Source: "{#Payload}\kz3-setup\release\rpcs3_proc.py"; DestDir: "{tmp}\vcheck"; Flags: dontcopy
Source: "{#Payload}\kz3-setup\release\pathrules.py"; DestDir: "{tmp}\vcheck"; Flags: dontcopy
Source: "{#Payload}\kz3-setup\release\firstrun_result.py"; DestDir: "{tmp}\vcheck"; Flags: dontcopy
; The EBOOT page's version test reads firstrun_check's own table of known EBOOTs (size, SHA-256), not a copy of it
Source: "{#Payload}\kz3-setup\release\eboot_ids.json"; Flags: dontcopy
; run.cmd is the portable zip's entry point (firstrun.py --interactive); the installed copy uses the launcher
Source: "{#Payload}\*"; DestDir: "{app}"; Excludes: "run.cmd"; Flags: ignoreversion recursesubdirs createallsubdirs
; Apps & features icon (UninstallDisplayIcon) and the Start menu's Uninstall entry
Source: "art\kz3-uninstall.ico"; DestDir: "{app}"; Flags: ignoreversion
; Headings font: a temporary file for setup's own process only (AddFontResourceEx FR_PRIVATE in InitializeSetup),
; never installed on the system. The payload itself carries fonts\Rajdhani-Medium.ttf and -Bold.ttf (the game's error
; notice; firstrun.py and the launcher copy them next to build\kz3.exe) and licenses\Rajdhani-OFL.txt
; (assemble_payload.py FONTS, hash-checked against art\art.json like this one).
; The payload also carries runtime\SDL3.dll (zlib; licenses\SDL3-LICENSE.txt): installed by the line above with the rest
; of {app}, copied next to build\kz3.exe by firstrun.py and the launcher (place_sdl3); the game loads it for native pads.
Source: "{#FontDir}\Rajdhani-Bold.ttf"; Flags: dontcopy
; Advanced: "Copy the game files into the install" (opt-in, ~33 GB) with Inno's own progress, so the
; originals may go. The update keeps RPCS3's dev_hdd0\game\<disc title id> layout (BCUS98234, or BCES01007 / BCAS25008 / BCJS30066 for the other regions) (launch.rpcs3_hdd0). Never removed
; by the uninstaller on its own: it asks (CurUninstallStepChanged), the copy may be the player's only one.
Source: "{code:DumpSrc}\*"; DestDir: "{app}\game\disc"; Flags: external recursesubdirs createallsubdirs ignoreversion uninsneveruninstall; Check: CopyDumpFolder
Source: "{code:UpdateSrc}\*"; DestDir: "{app}\game\dev_hdd0\game\{code:DiscTitleId}"; Flags: external recursesubdirs createallsubdirs ignoreversion uninsneveruninstall; Check: CopyGameData
Source: "{code:EbootSrc}"; DestDir: "{app}\game"; DestName: "EBOOT.elf"; Flags: external ignoreversion uninsneveruninstall; Check: CopyEbootFile

[InstallDelete]
; Install over an earlier version: the payload's own folders are replaced whole, so a file a newer version
; dropped cannot linger and be compiled or run. Inno keeps each file's own time stamp, so ninja recompiles only the
; sources that changed. Never listed here: build (the lift and objects; firstrun.py's markers decide what re-runs),
; vfs (the link to the dump), logs, gamedata, game (the copied game files), keybinds.ini, cache, kz3-install.ini.
Type: filesandordirs; Name: "{app}\kz3-setup"
Type: filesandordirs; Name: "{app}\port"
Type: filesandordirs; Name: "{app}\ps3recomp"
Type: filesandordirs; Name: "{app}\re"
Type: filesandordirs; Name: "{app}\cmake"
Type: filesandordirs; Name: "{app}\toolchain"
#if OldDataDirName != ""
; Install over an install of the earlier name: its launcher and shortcuts go, the new ones are made under the new
; name; the install folder itself stays where it was (AppId unchanged, Inno reuses the previous folder).
Type: files; Name: "{app}\{#OldDataDirName}.exe"
Type: files; Name: "{autodesktop}\{#OldDataDirName}.lnk"
Type: filesandordirs; Name: "{autoprograms}\{#OldDataDirName}"
#endif

[Dirs]
Name: "{app}\logs"

[INI]
; Read by the launcher (planned). Paths go to build\paths.json, written by firstrun.py.
Filename: "{app}\kz3-install.ini"; Section: "install"; Key: "portable"; String: "1"; Tasks: portable
Filename: "{app}\kz3-install.ini"; Section: "install"; Key: "portable"; String: "0"; Tasks: not portable
Filename: "{app}\kz3-install.ini"; Section: "online"; Key: "check_updates"; String: "1"; Tasks: checkupdates
Filename: "{app}\kz3-install.ini"; Section: "online"; Key: "check_updates"; String: "0"; Tasks: not checkupdates
; firstrun.py --shaders auto reads it; also after a launcher rebuild
Filename: "{app}\kz3-install.ini"; Section: "shaders"; Key: "prepare"; String: "1"; Tasks: shadersnow
Filename: "{app}\kz3-install.ini"; Section: "shaders"; Key: "prepare"; String: "0"; Tasks: not shadersnow

[Icons]
Name: "{group}\{#AppDirName}"; Filename: "{app}\{#LauncherExe}"; WorkingDir: "{app}"
; --repair: launch.py checks the install against manifest.json, re-runs the game-file checks, rebuilds what changed
Name: "{group}\Verify and rebuild"; Filename: "{app}\{#LauncherExe}"; Parameters: "--repair"; WorkingDir: "{app}"
Name: "{group}\Prepare shaders again"; Filename: "{app}\{#LauncherExe}"; Parameters: "--prepare-shaders"; WorkingDir: "{app}"
; The saves folder in Explorer, and the move between the install folder and %APPDATA% (copy, check, remove)
Name: "{group}\Open saves folder"; Filename: "{app}\{#LauncherExe}"; Parameters: "--open-data"; WorkingDir: "{app}"
Name: "{group}\Move saves and settings"; Filename: "{app}\{#LauncherExe}"; Parameters: "--switch-data"; WorkingDir: "{app}"
; Runs the game with LD_PSO_TEMPLATE_OUT in the saves folder; the file holds only hashes and render-state numbers
Name: "{group}\Export pipeline template"; Filename: "{app}\{#LauncherExe}"; Parameters: "--export-template"; WorkingDir: "{app}"
; One zip of logs and settings (user names removed) for a bug report; text in tools/release/support_text.py
Name: "{group}\Discord status on or off"; Filename: "{app}\{#LauncherExe}"; Parameters: "--discord-status"; WorkingDir: "{app}"
Name: "{group}\Make a support package"; Filename: "{app}\{#LauncherExe}"; Parameters: "--support-package"; WorkingDir: "{app}"
Name: "{group}\Project page"; Filename: "{#SiteURL}"
Name: "{group}\Uninstall {#AppDirName}"; Filename: "{uninstallexe}"; IconFilename: "{app}\kz3-uninstall.ico"
Name: "{autodesktop}\{#AppDirName}"; Filename: "{app}\{#LauncherExe}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#LauncherExe}"; Description: "Start {#AppDirName}"; Flags: nowait postinstall skipifsilent; Check: BuildSucceeded
Filename: "{code:InstallLogPath}"; Description: "Open the install log"; Flags: shellexec postinstall skipifsilent unchecked
Filename: "{#ProjectURL}/issues"; Description: "Report a problem (attach the install log)"; Flags: shellexec postinstall skipifsilent unchecked; Check: BuildBroke
Filename: "{#SiteURL}"; Description: "Open the project page ({#SiteText})"; Flags: shellexec postinstall skipifsilent unchecked

[UninstallDelete]
; The generated derivative goes with the port; the player's dump, update and RPCS3 folder are never touched.
Type: filesandordirs; Name: "{app}\build"
Type: filesandordirs; Name: "{app}\logs"
; The game's writable VFS root (launch.py ensure_vfs): vfs\PS3_GAME is a directory junction to the
; player's dump and is removed as a link by CurUninstallStepChanged(usUninstall) before this list runs; nothing
; here recurses into vfs itself, so the dump is never reached even when the junction could not be removed.
Type: filesandordirs; Name: "{app}\vfs\psarc-cache"
Type: filesandordirs; Name: "{app}\vfs\cache"
Type: files; Name: "{app}\vfs\link.json"
Type: dirifempty; Name: "{app}\vfs"
; Portable layout: the shader cache and the warm-up folder sit in the install folder (saves: AskDeleteSaves).
Type: filesandordirs; Name: "{app}\cache"
Type: files; Name: "{app}\kz3-install.ini"
Type: files; Name: "{app}\kz3-uninstall.ico"
; What the launcher, firstrun.py and shaders.py write into {app}
; and Inno did not install; tools/release/test_uninstall_covers.py keeps this list complete. The first-run and setup
; logs with their time-stamped earlier copies, a support zip written here with --out, the portable marker, and the
; payload's own folders, where Python writes __pycache__ (the embedded toolchain\python as well as kz3-setup).
Type: files; Name: "{app}\{#FileBase}-firstrun*.log"
Type: files; Name: "{app}\{#SetupBase}*.log"
Type: files; Name: "{app}\{#FileBase}-support-*.zip"
Type: files; Name: "{app}\portable.txt"
Type: filesandordirs; Name: "{app}\port"
Type: filesandordirs; Name: "{app}\ps3recomp"
Type: filesandordirs; Name: "{app}\re"
Type: filesandordirs; Name: "{app}\cmake"
Type: filesandordirs; Name: "{app}\toolchain"
; Uninstall run: Python's byte-code caches (kz3-setup\release\__pycache__, written when the
; launcher imports firstrun.py) kept the install folder alive, and the shader caches in the data folder outlived a
; "keep my saves" answer. Caches are not saves: they go either way; gamedata and keybinds.ini stay unless asked.
Type: filesandordirs; Name: "{app}\kz3-setup"
Type: filesandordirs; Name: "{userappdata}\{#AppDirName}\cache"
; Caches live in %LOCALAPPDATA% now (launch.py cache_dir); the folder holds nothing else
Type: filesandordirs; Name: "{localappdata}\{#AppDirName}"
Type: files; Name: "{userappdata}\{#AppDirName}\vkd3d-proton.cache*"
Type: dirifempty; Name: "{userappdata}\{#AppDirName}"

[Code]
var
  ProgPageID: Integer;        { the progress page being shown (rpcs3-lookup, update-download, build) and its stable name;
                              declared first: RunRpcs3Import and the fetch page set it before PageName is defined }
  ProgPageName: String;
  DumpPage, UpdatePage: TInputDirWizardPage;
  DumpInfo: TNewStaticText;
  EuNoted, AsiaNoted, JpNoted, MixNoted: Boolean;
  { A query page with its own Browse button: Inno's dir page refuses an empty field ("You must enter a
    full path"), and this page is optional }
  FontPage: TInputQueryWizardPage;
  SourcePage: TInputOptionWizardPage;   { Values[0] = use my RPCS3 install, Values[1] = Customise }
  RpcsPage: TInputDirWizardPage;
  Rpcs3Filled: Boolean;                 { the three game paths came from the player's RPCS3 (pages skipped) }
  AdvPage: TWizardPage;
  CopyDataChk, FontCopyChk: TNewCheckBox;
  FmaCombo, MemCombo, WinCombo, LangCombo: TNewComboBox;
  EbootPage: TInputFileWizardPage;
  BuildOK, BuildStopped: Boolean;
  StopBtn, FontBrowse, DumpIsoBtn: TNewButton;
  StopFile: String;
  OurLog: String;
  CheckBtn, ReleaseBtn: TNewButton;
  CheckLbl: TNewStaticText;
  ReleaseURL: String;
  SilentNoBuild: Boolean;
  { why the build stopped: firstrun.py's REASON lines after RESULT ok=0 in the status file (pass 63, issue #8) }
  BuildReason, BuildFailStep: String;
  { the EBOOT page's version test, once per picked file (hashing 21 MB on every page change would stall the wizard) }
  EbootTested, EbootTestResult, EbootTableText: String;

function LogName: String;
begin
  { <setup name>.log, e.g. Project-Helghast-setup.log next to the started setup.exe }
  Result := ChangeFileExt(ExtractFileName(ExpandConstant('{srcexe}')), '.log');
end;

function InstallLogPath(Param: String): String;
begin
  if OurLog <> '' then Result := OurLog
  else Result := AddBackslash(ExpandConstant('{src}')) + LogName;
end;

function BuildSucceeded: Boolean;
begin
  Result := BuildOK or not WizardIsTaskSelected('buildnow');
end;

function BuildFailed: Boolean;
begin
  Result := not BuildSucceeded;
end;

{ "Report a problem" on the finish page: a failed build, not one the player stopped }
function BuildBroke: Boolean;
begin
  Result := BuildFailed and not BuildStopped;
end;

{ One quoted command-line argument. Windows reads \" as a literal quote, so a path that ends in a backslash ("D:\" at a drive
  root) swallows the closing quote and the next argument: every trailing backslash is doubled (the C runtime turns 2n
  backslashes before a quote into n). Every quoted path argument this script builds goes through here. }
function QArg(S: String): String;
var
  N: Integer;
begin
  N := 0;
  while (Length(S) - N > 0) and (S[Length(S) - N] = '\') do N := N + 1;
  Result := '"' + S + Copy(S, Length(S) - N + 1, N) + '"';
end;

{ Has the helper process (the python the wizard started with ewNoWait) exited? It writes its PID to <result file>.pid at
  start. False while it runs or before the file exists. }
function WinOpenProcess(Access: Cardinal; Inherit: Integer; Pid: Cardinal): Cardinal;
  external 'OpenProcess@kernel32.dll stdcall';
function WinGetExitCodeProcess(H: Cardinal; var Code: Cardinal): Integer;
  external 'GetExitCodeProcess@kernel32.dll stdcall';
function WinCloseHandle(H: Cardinal): Integer;
  external 'CloseHandle@kernel32.dll stdcall';

var
  FetchDeclined: Boolean;      { the player said No to the update download offer: not asked again in this setup run }

{ The sentence added to the plain "update not found" help after a No: how to get the offer back. }
function FetchHint: String;
begin
  Result := '';
  if FetchDeclined then
    Result := #13#10#13#10 + 'You chose not to download the update from Sony. To get that offer again, run setup again and answer Yes.';
end;

function HelperGone(PidFile: String): Boolean;
var
  Lines: TArrayOfString;
  Pid: Integer;
  H, Code: Cardinal;
begin
  Result := False;
  if not (FileExists(PidFile) and LoadStringsFromFile(PidFile, Lines) and (GetArrayLength(Lines) >= 1)) then Exit;
  Pid := StrToIntDef(Trim(Lines[0]), 0);
  if Pid <= 0 then Exit;
  H := WinOpenProcess($1000, 0, Pid);       { PROCESS_QUERY_LIMITED_INFORMATION }
  if H = 0 then begin Result := True; Exit; end;
  Code := 0;
  if WinGetExitCodeProcess(H, Code) <> 0 then Result := Code <> 259;   { STILL_ACTIVE }
  WinCloseHandle(H);
end;

function Field(Line, Key: String): String;
var
  P: Integer;
begin
  Result := '';
  P := Pos(' ' + Key + '=', Line);
  if P = 0 then Exit;
  Result := Copy(Line, P + Length(Key) + 2, MaxInt);
  P := Pos(' ', Result);
  if P > 0 then Result := Copy(Result, 1, P - 1);
end;

procedure OpenURL(URL: String);
var
  ErrorCode: Integer;
begin
  ShellExec('open', URL, '', '', SW_SHOWNORMAL, ewNoWait, ErrorCode);
end;

procedure ReleaseClick(Sender: TObject);
begin
  { The download happens in the browser, from the release page, on the player's own click. }
  if ReleaseURL <> '' then OpenURL(ReleaseURL);
end;

procedure CheckNowClick(Sender: TObject);
var
  Py, Script, Res, L, Status: String;
  Lines: TArrayOfString;
  RC: Integer;
begin
  { One click = consent for one check. Nothing is sent but the request (version_check.py docstring). }
  CheckBtn.Enabled := False;
  CheckLbl.Caption := 'Asking GitHub...';
  WizardForm.Refresh;
  ExtractTemporaryFiles('{tmp}\vcheck\*');
  { ASSUMPTION: ExtractTemporaryFiles keeps the entries' relative folders under the temp folder (Inno 6 help); untested. }
  Py := ExpandConstant('{tmp}\vcheck\python\python.exe');
  Script := ExpandConstant('{tmp}\vcheck\version_check.py');
  Res := ExpandConstant('{tmp}\vcheck.result');
  L := '';
  if Exec(Py, QArg(Script) + ' --current "{#AppVersion}" --timeout 8 --result-file ' + QArg(Res), '',
          SW_HIDE, ewWaitUntilTerminated, RC) then
    if LoadStringsFromFile(Res, Lines) and (GetArrayLength(Lines) >= 1) then L := Lines[0];
  { The one log line (merged into the install log next to setup.exe); offline is not an error dialog. }
  if L = '' then L := 'VERSION status=error (the check could not run)';
  Log('version check: ' + L);
  Status := Field(L, 'status');
  if Status = 'newer' then begin
    ReleaseURL := Field(L, 'url');
    if (ReleaseURL = '') or (ReleaseURL = '-') then ReleaseURL := '{#ProjectURL}/releases';
    CheckLbl.Caption := 'Version ' + Field(L, 'latest') + ' is out (this setup is {#AppVersion}).';
    ReleaseBtn.Visible := True;
  end else if Status = 'current' then
    CheckLbl.Caption := 'This is the latest version ({#AppVersion}).'
  else
    CheckLbl.Caption := 'GitHub did not answer (offline or blocked). Nothing else changes.';
  CheckBtn.Enabled := True;
end;

procedure ShowBuildError;
var
  R: Integer;
  Why, Again: String;
begin
  { Shown while the build page is still up (its header, not "Installing", behind it; UI review 11). Three labels
    for Yes/No/Cancel: the third is "Close" (wizard test 2026-10-12). The failing check's own reason comes first
    (issue #8: the box said only where the log is, and the reason was never on screen). }
  Why := '';
  if BuildReason <> '' then Why := BuildReason + #13#10;
  if BuildFailStep = 'check' then
    Again := 'Fix this, then start {#AppName} again: it checks your game files first and asks again for the ' +
      'ones that are wrong. To report it, attach this log on the issues page; it holds no personal folders and ' +
      'nothing of the game.'
  else
    Again := 'Start {#AppName} again: it resumes where it stopped. To report it, attach this log on the issues ' +
      'page; it holds no personal folders and nothing of the game.';
  repeat
    R := TaskDialogMsgBox('The build did not finish.',
      { A path has no spaces to wrap at: it ran past the dialog's edge (wizard test 2026-10-12); "Open log" opens it }
      Why + 'The log is at:' + #13#10 + MinimizePathName(InstallLogPath(''), WizardForm.Font, ScaleX(380)) + #13#10 + #13#10 +
      Again,
      mbError, MB_YESNOCANCEL, ['Open log', 'Report a problem', 'Close'], 0);
    if R = IDYES then OpenURL(InstallLogPath(''))
    else if R = IDNO then OpenURL('{#ProjectURL}/issues');
  until (R <> IDYES) and (R <> IDNO);
end;

const
  FR_PRIVATE = $10;
  HeadFont = 'Rajdhani';

var
  HeadFontFile: String;

function AddFontResourceEx(FileName: String; Flags: Cardinal; Reserved: Integer): Integer;
  external 'AddFontResourceExW@gdi32.dll stdcall';
function RemoveFontResourceEx(FileName: String; Flags: Cardinal; Reserved: Integer): Integer;
  external 'RemoveFontResourceExW@gdi32.dll stdcall';

{ Rajdhani Bold for the headings only; body text, buttons and pickers keep the Windows UI font
  for readability, DPI, high contrast and screen readers. Loaded for this process only (FR_PRIVATE). }
function InitializeSetup: Boolean;
var
  F: String;
begin
  Result := True;
  try
    ExtractTemporaryFile('Rajdhani-Bold.ttf');
    F := ExpandConstant('{tmp}\Rajdhani-Bold.ttf');
    if AddFontResourceEx(F, FR_PRIVATE, 0) > 0 then HeadFontFile := F;
  except
    HeadFontFile := '';
  end;
  if HeadFontFile <> '' then Log('headings font: Rajdhani loaded (private)')
  else Log('headings font: Rajdhani did not load; the headings keep the Windows UI font');
end;

procedure DeinitializeSetup;
begin
  if HeadFontFile <> '' then RemoveFontResourceEx(HeadFontFile, FR_PRIVATE, 0);
end;

procedure HeadingFont(F: TFont; Size: Integer);
begin
  F.Name := HeadFont;
  F.Style := [fsBold];
  if Size > 0 then F.Size := Size;
end;

procedure ApplyHeadingFonts;
begin
  if HeadFontFile = '' then Exit;
  { Rajdhani is set smaller than Segoe UI at the same point size (lower x-height); a few points more keeps the
    titles' visual size. ASSUMPTION: sizes checked in the Proton screenshots, not on Windows yet. }
  HeadingFont(WizardForm.WelcomeLabel1.Font, 0);
  HeadingFont(WizardForm.FinishedHeadingLabel.Font, 0);
  HeadingFont(WizardForm.PageNameLabel.Font, WizardForm.PageNameLabel.Font.Size + 2);
  { The label keeps the Windows font's height: at +2 pt Rajdhani's descenders (g, y, p) were cut off (wizard test
    2026-10-12). Give it room above and below; the description moves down a little. }
  WizardForm.PageNameLabel.Top := WizardForm.PageNameLabel.Top - ScaleY(2);
  WizardForm.PageNameLabel.Height := WizardForm.PageNameLabel.Height + ScaleY(6);
  WizardForm.PageDescriptionLabel.Top := WizardForm.PageDescriptionLabel.Top + ScaleY(2);
end;

{ Quick checks only; firstrun_check.py (D1-D3, U1-U3, E1) runs as the build's first step and repeats them. }
function EndsWithName(Dir, Name: String): Boolean;
begin
  Result := CompareText(ExtractFileName(RemoveBackslashUnlessRoot(Dir)), Name) = 0;
end;

{ The pick is a decrypted disc ISO: an existing file whose name ends in .iso. The page does not open it (Pascal here
  cannot seek in a 10 GB file); firstrun_check.py reads the image's PARAM.SFO, EBOOT.BIN and data_ps3.psarc in the
  first build step and says "this ISO is encrypted; use a decrypted dump" or what else is wrong }
function IsIsoPick(Path: String): Boolean;
begin
  Path := Trim(Path);
  Result := (Path <> '') and (CompareText(ExtractFileExt(Path), '.iso') = 0) and FileExists(Path) and not DirExists(Path);
end;

{ What a wrong folder holds, for the page messages (pass 64, issues #8 and #10): 'it holds 3 folders and 1 files',
  'it is empty' or 'there is no such folder' }
function FolderSummary(Dir: String): String;
var
  FR: TFindRec;
  NDirs, NFiles: Integer;
begin
  if not DirExists(Dir) then begin
    Result := 'there is no such folder';
    Exit;
  end;
  NDirs := 0;
  NFiles := 0;
  if FindFirst(AddBackslash(Dir) + '*', FR) then begin
    try
      repeat
        if (FR.Name <> '.') and (FR.Name <> '..') then begin
          if (FR.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then NDirs := NDirs + 1 else NFiles := NFiles + 1;
        end;
      until not FindNext(FR);
    finally
      FindClose(FR);
    end;
  end;
  if NDirs + NFiles = 0 then Result := 'it is empty'
  else Result := 'it holds ' + IntToStr(NDirs) + ' folders and ' + IntToStr(NFiles) + ' files';
end;

{ The first subfolder of Dir that holds Rel (PS3_GAME\PARAM.SFO, PARAM.SFO), else '': a pick one level too high }
function SubWith(Dir, Rel: String): String;
var
  FR: TFindRec;
  More: Boolean;
begin
  Result := '';
  if not DirExists(Dir) then Exit;
  if FindFirst(AddBackslash(Dir) + '*', FR) then begin
    try
      More := True;
      while More and (Result = '') do begin
        if (FR.Name <> '.') and (FR.Name <> '..') and ((FR.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0) and
           FileExists(AddBackslash(Dir) + FR.Name + '\' + Rel) then
          Result := AddBackslash(Dir) + FR.Name;
        More := FindNext(FR);
      end;
    finally
      FindClose(FR);
    end;
  end;
end;

{ A pick of PS3_GAME or PS3_GAME\USRDIR (one or two levels too deep) becomes the folder that holds PS3_GAME }
function ResolveDump(Dir: String): String;
var
  D: String;
begin
  D := RemoveBackslashUnlessRoot(Trim(Dir));
  Result := D;
  if IsIsoPick(D) then Exit;
  if (D = '') or FileExists(AddBackslash(D) + 'PS3_GAME\PARAM.SFO') then Exit;
  if EndsWithName(D, 'USRDIR') and EndsWithName(ExtractFileDir(D), 'PS3_GAME') then D := ExtractFileDir(D);
  if EndsWithName(D, 'PS3_GAME') then begin
    D := RemoveBackslashUnlessRoot(ExtractFileDir(D));
    if FileExists(AddBackslash(D) + 'PS3_GAME\PARAM.SFO') then Result := D;
  end;
end;

{ A pick of USRDIR inside the update folder becomes the update folder }
function ResolveUpdate(Dir: String): String;
var
  D: String;
begin
  D := RemoveBackslashUnlessRoot(Trim(Dir));
  Result := D;
  if (D <> '') and EndsWithName(D, 'USRDIR') and FileExists(AddBackslash(ExtractFileDir(D)) + 'PARAM.SFO') then
    Result := RemoveBackslashUnlessRoot(ExtractFileDir(D));
end;

{ Little-endian integer of Bytes bytes at the 0-based offset P of S; 0 past the end (the same reader as
  firstrun_check.py read_sfo) }
function SfoInt(S: AnsiString; P, Bytes: Integer): Integer;
var
  B: Integer;
begin
  Result := 0;
  if (P < 0) or (P + Bytes > Length(S)) then Exit;
  for B := Bytes - 1 downto 0 do Result := Result * 256 + Ord(S[P + B + 1]);
end;

{ A NUL-terminated string at the 0-based offset P of S, at most Max bytes }
function SfoText(S: AnsiString; P, Max: Integer): String;
var
  I: Integer;
begin
  Result := '';
  I := P + 1;
  while (I <= Length(S)) and (I <= P + Max) and (Ord(S[I]) <> 0) do begin
    Result := Result + Chr(Ord(S[I]));
    I := I + 1;
  end;
end;

{ One field of a PARAM.SFO (magic NUL P S F, key table start at 8, data table start at 12, entry count at 16, 16-byte
  entries from 20: key offset u16, format u16, length u32, max length u32, data offset u32); '' when absent }
function SfoField(Path, Key: String): String;
var
  S: AnsiString;
  KT, DT, N, I, E: Integer;
begin
  Result := '';
  if not LoadStringFromFile(Path, S) then Exit;
  if (Length(S) < 20) or (Ord(S[1]) <> 0) or (Ord(S[2]) <> 80) or (Ord(S[3]) <> 83) or (Ord(S[4]) <> 70) then Exit;
  KT := SfoInt(S, 8, 4);
  DT := SfoInt(S, 12, 4);
  N := SfoInt(S, 16, 4);
  if N > 200 then N := 200;
  for I := 0 to N - 1 do begin
    E := 20 + 16 * I;
    if SfoText(S, KT + SfoInt(S, E, 2), 32) = Key then begin
      Result := SfoText(S, DT + SfoInt(S, E + 12, 4), SfoInt(S, E + 4, 4));
      Exit;
    end;
  end;
end;

function RegionOf(Id: String): String;
begin
  if Id = 'BCUS98234' then Result := 'US'
  else if Id = 'BCES01007' then Result := 'EU'
  else if Id = 'BCAS25008' then Result := 'Asia'
  else if Id = 'BCJS30066' then Result := 'JP'
  else Result := '';
end;

function DiscIdOf(Dump: String): String;
begin
  Result := '';
  if IsIsoPick(Dump) then Exit;      { an ISO: the id is read inside the image by the first build step }
  Result := SfoField(AddBackslash(Dump) + 'PS3_GAME\PARAM.SFO', 'TITLE_ID');
end;

{ The first subfolder of Dir that holds a Killzone 3 PS3_GAME (PARAM.SFO with one of the four title ids), else '': other
  games' dumps on a drive root are not offered (public report 2026-10) }
function SubDisc(Dir: String): String;
var
  FR: TFindRec;
  More: Boolean;
begin
  Result := '';
  if not DirExists(Dir) then Exit;
  if FindFirst(AddBackslash(Dir) + '*', FR) then begin
    try
      More := True;
      while More and (Result = '') do begin
        if (FR.Name <> '.') and (FR.Name <> '..') and ((FR.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0) and
           (RegionOf(DiscIdOf(AddBackslash(Dir) + FR.Name)) <> '') then
          Result := AddBackslash(Dir) + FR.Name;
        More := FindNext(FR);
      end;
    finally
      FindClose(FR);
    end;
  end;
end;

{ The title id of the picked disc dump; the update goes under it (dev_hdd0\game\<id>) }
function DiscTitleId(Param: String): String;
begin
  Result := DiscIdOf(DumpPage.Values[0]);
  { an ISO: the update's own id (the build step checks that it is the disc's) }
  if (Result = '') and IsIsoPick(DumpPage.Values[0]) then
    Result := SfoField(AddBackslash(UpdatePage.Values[0]) + 'PARAM.SFO', 'TITLE_ID');
  if RegionOf(Result) = '' then Result := 'BCUS98234';
end;

{ '' when the disc archive is there, as USRDIR\data_ps3.psarc or as the parts a FAT32 dump makes of a file over 4 GiB
  (data_ps3.psarc.66600, .66601, ... in order, no gap; the port reads them as one file), else the message naming the
  missing file. Usr = the folder's USRDIR with a trailing backslash. As firstrun_check.py split_parts. }
function ArchiveProblem(Usr: String): String;
var
  N, K: Integer;
begin
  Result := '';
  if FileExists(Usr + 'data_ps3.psarc') then Exit;
  N := 66600;
  while FileExists(Usr + 'data_ps3.psarc.' + IntToStr(N)) do N := N + 1;
  if N > 66600 then begin
    { parts 66600 up to N-1 exist; a later one means the numbering has a gap at N }
    for K := N + 1 to N + 40 do
      if FileExists(Usr + 'data_ps3.psarc.' + IntToStr(K)) then begin
        Result := 'the dump is incomplete: PS3_GAME\USRDIR\data_ps3.psarc.' + IntToStr(N) + ' is missing (the archive ' +
          'is split into parts data_ps3.psarc.66600, .66601, ... that must be numbered without a gap).';
        Exit;
      end;
    Exit;
  end;
  for K := 66601 to 66640 do
    if FileExists(Usr + 'data_ps3.psarc.' + IntToStr(K)) then begin
      Result := 'the dump is incomplete: PS3_GAME\USRDIR\data_ps3.psarc.66600 is missing (the archive is split into ' +
        'parts data_ps3.psarc.66600, .66601, ... that must be numbered without a gap).';
      Exit;
    end;
  Result := 'the dump is incomplete: PS3_GAME\USRDIR\data_ps3.psarc is missing.';
end;

{ '' when the dump is Killzone 3 (US, or EU, Asia, JP as untested regions), else the message; Id = the title id found }
function DumpProblem(Dir: String; var Id: String): String;
var
  Sub: String;
begin
  Id := '';
  Result := '';
  if IsIsoPick(Dir) then Exit
  else if (CompareText(ExtractFileExt(Dir), '.iso') = 0) and not DirExists(Dir) then
    Result := 'The ISO file ' + Dir + ' was not found.'
  else if not DirExists(AddBackslash(Dir) + 'PS3_GAME') then begin
    { pass 64: say what is there (a drive root given as the dump read as an EBOOT problem) }
    Result := Dir + ' holds no PS3_GAME folder (' + FolderSummary(Dir) + ')';
    Sub := SubDisc(Dir);
    if Sub <> '' then Result := Result + '; PS3_GAME is one folder down: pick ' + Sub;
    { issue #12: the update folder given as the dump (PARAM.SFO and USRDIR\EBOOT.BIN, no PS3_GAME) }
    if FileExists(AddBackslash(Dir) + 'PARAM.SFO') and FileExists(AddBackslash(Dir) + 'USRDIR\EBOOT.BIN') then
      Result := Result + '. It looks like the 1.14 update folder: give it as the update, and the disc dump here';
    Result := Result + '. Select the folder that holds PS3_GAME (picking PS3_GAME itself also works), or a ' +
      'decrypted .iso file (picked as a file).';
  end else if not FileExists(AddBackslash(Dir) + 'PS3_GAME\PARAM.SFO') then
    Result := 'This folder does not look like a Killzone 3 disc dump: PS3_GAME\PARAM.SFO is missing. Select the ' +
      'folder that holds PS3_GAME (picking PS3_GAME itself also works), or a decrypted .iso file.'
  else begin
    Id := DiscIdOf(Dir);
    if Id = '' then
      Result := 'PS3_GAME\PARAM.SFO in this folder has no readable TITLE_ID, so it is not a game dump.'
    else if RegionOf(Id) = '' then
      Result := 'This is ' + Id + ', not Killzone 3 (US BCUS98234, EU BCES01007, Asia BCAS25008 or JP BCJS30066).'
    else begin
      Result := ArchiveProblem(AddBackslash(Dir) + 'PS3_GAME\USRDIR\');
      if Result <> '' then Result := 'This is Killzone 3 (' + Id + ') but ' + Result;
    end;
  end;
end;

function DumpOK(Dir: String): Boolean;
var
  Id: String;
begin
  Result := DumpProblem(Dir, Id) = '';
end;

{ firstrun_check U4: USRDIR\<Name> holds at least one .pspatch file (the 1.14 update's patch folders; without them the
  game starts into a black screen, issue #47) }
function PatchDirOK(Dir, Name: String): Boolean;
var
  FR: TFindRec;
begin
  Result := FindFirst(AddBackslash(Dir) + 'USRDIR\' + Name + '\*.pspatch', FR);
  if Result then FindClose(FR);
end;

function UpdateOK(Dir: String): Boolean;
begin
  Dir := AddBackslash(Dir);
  Result := FileExists(Dir + 'PARAM.SFO') and FileExists(Dir + 'USRDIR\EBOOT.BIN') and
    FileExists(Dir + 'USRDIR\added_data_ps3.psarc.edat') and
    PatchDirOK(Dir, 'patch_data_ps3_sp') and PatchDirOK(Dir, 'patch_data_ps3_mp');
end;

{ Why a folder is not the update (pass 64, issues #8 and #10): the path, what is missing or what is there instead;
  '' when UpdateOK }
function UpdateProblem(Dir: String): String;
var
  D, Miss, Sub: String;
begin
  Result := '';
  if UpdateOK(Dir) then Exit;
  D := AddBackslash(Dir);
  if not DirExists(Dir) then
    Result := Dir + ': there is no such folder.'
  else if DirExists(D + 'PS3_GAME') then
    Result := Dir + ' holds PS3_GAME: that is a disc dump, not the update.'
  else begin
    Miss := '';
    if not FileExists(D + 'PARAM.SFO') then Miss := 'PARAM.SFO';
    if not FileExists(D + 'USRDIR\EBOOT.BIN') then begin
      if Miss <> '' then Miss := Miss + ', ';
      Miss := Miss + 'USRDIR\EBOOT.BIN';
    end;
    if not FileExists(D + 'USRDIR\added_data_ps3.psarc.edat') then begin
      if Miss <> '' then Miss := Miss + ', ';
      Miss := Miss + 'USRDIR\added_data_ps3.psarc.edat';
    end;
    if not PatchDirOK(D, 'patch_data_ps3_sp') then begin
      if Miss <> '' then Miss := Miss + ', ';
      Miss := Miss + 'USRDIR\patch_data_ps3_sp (the folder with its .pspatch files)';
    end;
    if not PatchDirOK(D, 'patch_data_ps3_mp') then begin
      if Miss <> '' then Miss := Miss + ', ';
      Miss := Miss + 'USRDIR\patch_data_ps3_mp (the folder with its .pspatch files)';
    end;
    Result := Dir + ' does not hold ' + Miss;
    if FileExists(D + 'PARAM.SFO') or FileExists(D + 'USRDIR\EBOOT.BIN') then
      Result := Result + '.'
    else begin
      Result := Result + ' (' + FolderSummary(Dir) + ')';
      Sub := SubWith(Dir, 'PARAM.SFO');
      if Sub <> '' then Result := Result + '; PARAM.SFO is one folder down: pick ' + Sub;
      Result := Result + '.';
    end;
  end;
end;

{ '' when the update's PARAM.SFO names the disc's TITLE_ID and APP_VER 01.14 (as firstrun_check.py U1), else the message }
function UpdateIdProblem(Dir, DiscId: String): String;
var
  Id, Ver: String;
begin
  Result := '';
  Id := SfoField(AddBackslash(Dir) + 'PARAM.SFO', 'TITLE_ID');
  Ver := SfoField(AddBackslash(Dir) + 'PARAM.SFO', 'APP_VER');
  if Id = '' then
    Result := 'The update''s PARAM.SFO has no readable TITLE_ID.'
  else if RegionOf(Id) = '' then
    Result := 'This update is for ' + Id + ', not a Killzone 3 update (US BCUS98234, EU BCES01007, Asia BCAS25008 ' +
      'or JP BCJS30066).'
  else if Ver <> '01.14' then
    Result := 'This update is version ' + Ver + '; the port is built on 01.14.';
end;

{ '' when the update is the disc's own region, else the note for a mixed pair (as firstrun_check.py U1) }
function UpdateMixNote(Dir, DiscId: String): String;
var
  Id: String;
begin
  Result := '';
  Id := SfoField(AddBackslash(Dir) + 'PARAM.SFO', 'TITLE_ID');
  if (Id <> '') and (DiscId <> '') and (Id <> DiscId) and (RegionOf(Id) <> '') then
    Result := 'This update is from another region (' + Id + ') than your disc (' + DiscId + '). In our tests (US and EU discs) it ' +
      'gave the same game data. Setup goes on.';
end;

{ "key": "value" of firstrun.py's build\paths.json (json.dump, ASCII): \\ and \" unescaped; '' when absent or when
  the value has other escapes (\u.... for a non-ASCII path: then that folder is asked for again) }
function JsonField(Text, Key: String): String;
var
  P, I: Integer;
  S, R: String;
begin
  Result := '';
  P := Pos('"' + Key + '": "', Text);
  if P = 0 then Exit;
  S := Copy(Text, P + Length(Key) + 5, MaxInt);
  R := '';
  I := 1;
  while I <= Length(S) do begin
    if S[I] = '"' then begin
      Result := R;
      Exit;
    end;
    if S[I] = '\' then begin
      I := I + 1;
      if I > Length(S) then Exit;
      if not ((S[I] = '\') or (S[I] = '"') or (S[I] = '/')) then Exit;
    end;
    R := R + S[I];
    I := I + 1;
  end;
end;

{ eboot_ids.json (firstrun_check.py's table, extracted from the setup on first use): a list of entries, each with
  title_id, region, app_ver, size and sha256 (the segment hash is for firstrun_check, not read here). '' when it cannot be read (then no EBOOT is refused). }
function EbootTable: String;
var
  A: AnsiString;
begin
  if EbootTableText = '' then begin
    try
      ExtractTemporaryFile('eboot_ids.json');
      if LoadStringFromFile(ExpandConstant('{tmp}\eboot_ids.json'), A) then EbootTableText := String(A);
    except
      Log('EBOOT table: not readable (' + GetExceptionMessage + '); the EBOOT page checks only that the file exists');
    end;
    if EbootTableText = '' then EbootTableText := '-';
  end;
  Result := EbootTableText;
  if Result = '-' then Result := '';
end;

{ The digits after '"Key": ' in Text ('' if none) }
function JsonNumber(Text, Key: String): String;
var
  P, I: Integer;
begin
  Result := '';
  P := Pos('"' + Key + '": ', Text);
  if P = 0 then Exit;
  I := P + Length(Key) + 4;
  while (I <= Length(Text)) and (Text[I] >= '0') and (Text[I] <= '9') do begin
    Result := Result + Text[I];
    I := I + 1;
  end;
end;

{ app_ver is the PARAM.SFO string ('01.14'); the page and #EbootTarget say '1.14' }
function EbootLabel(AppVer: String): String;
begin
  Result := AppVer;
  if (Length(Result) > 1) and (Result[1] = '0') then Result := Copy(Result, 2, MaxInt);
end;

{ The known version (app_ver) of the EBOOT at Path from the table's entries: an entry whose sha256 matches wins, else the
  first whose size does (firstrun_check E1 / H1 tell it the same way); How says which. Entries are flat objects, so each
  one runs from its opening brace to the next closing one. '' = not a known EBOOT. }
function EbootVersionOf(Path: String; var How: String): String;
var
  T, S, Want, Got: String;
  P, E: Integer;
  Size: Int64;
begin
  Result := '';
  How := '';
  T := EbootTable;
  { ASSUMPTION: FileSize64 (Inno 6.2+) gives the size of a file over 2 GB as well; the EBOOTs are ~21 MB }
  if (T = '') or not FileSize64(Path, Size) then Exit;
  P := Pos('"entries": [', T);
  if P = 0 then Exit;
  T := Copy(T, P, MaxInt);
  Got := '-';
  P := Pos(#123, T);
  while P > 0 do begin
    S := Copy(T, P, MaxInt);
    E := Pos('}', S);
    if E > 0 then S := Copy(S, 1, E);
    if (JsonNumber(S, 'size') <> '') and (StrToInt64Def(JsonNumber(S, 'size'), -1) = Size) then begin
      if Got = '-' then begin
        try
          Got := Lowercase(GetSHA256OfFile(Path));
        except
          Got := '';
        end;
      end;
      Want := Lowercase(JsonField(S, 'sha256'));
      if (Want <> '') and (Got = Want) then begin
        Result := EbootLabel(JsonField(S, 'app_ver'));
        How := 'size and SHA-256';
        Exit;
      end;
      if Result = '' then begin
        Result := EbootLabel(JsonField(S, 'app_ver'));
        How := 'size only, SHA-256 ' + Got;
      end;
    end;
    if E = 0 then Exit;
    T := Copy(T, P + E, MaxInt);
    P := Pos(#123, T);
  end;
end;

{ '' when the EBOOT may be used; else why not, for the EBOOT page (pass 63, issue #8: the page took the disc's
  1.00 EBOOT and the build stopped later, with the reason only in the log). An unknown EBOOT passes, as before
  (the build's first step checks it). Tested once per file name. }
function EbootProblem(Path: String): String;
var
  V, How, Usr: String;
begin
  if CompareText(Path, EbootTested) = 0 then begin
    Result := EbootTestResult;
    Exit;
  end;
  Result := '';
  V := EbootVersionOf(Path, How);
  if V <> '' then Log('EBOOT: ' + V + ' (by ' + How + ')') else Log('EBOOT: not a known size; the build checks it');
  if (V <> '') and (V <> '{#EbootTarget}') then begin
    if UpdatePage.Values[0] <> '' then Usr := AddBackslash(UpdatePage.Values[0]) + 'USRDIR'
    else Usr := 'dev_hdd0\game\BCUS98234\USRDIR';
    if V = '1.00' then Result := 'This is the disc''s 1.00 EBOOT.' else Result := 'This is the ' + V + ' EBOOT.';
    Result := Result + ' This release needs the EBOOT of the {#EbootTarget} update: EBOOT.elf, the decrypted form of ' +
      'EBOOT.BIN in the update''s USRDIR folder:' + #13#10 + Usr + #13#10 + '(usually dev_hdd0\game\BCUS98234\USRDIR).' + #13#10 + #13#10 +
      'Pick that file, then press Next.';
  end;
  EbootTested := Path;
  EbootTestResult := Result;
end;

{ The game folders, first found wins: /DUMP= /UPDATE= /EBOOT= on the command line, the earlier install's recorded
  folders (RegisterPreviousData), its build\paths.json (firstrun.py; older installs recorded
  nothing else: a silent upgrade stopped at the dump page for it) }
procedure LoadGamePaths;
var
  JA: AnsiString;
  J, Src: String;
begin
  DumpPage.Values[0] := ExpandConstant('{param:DUMP|}');
  UpdatePage.Values[0] := ExpandConstant('{param:UPDATE|}');
  EbootPage.Values[0] := ExpandConstant('{param:EBOOT|}');
  FontPage.Values[0] := ExpandConstant('{param:FONTS|}');
  if FontPage.Values[0] = '' then FontPage.Values[0] := GetPreviousData('FontDir', '');
  if (FontPage.Values[0] = '') and (WizardForm.PrevAppDir <> '') and
     LoadStringFromFile(AddBackslash(WizardForm.PrevAppDir) + 'build\paths.json', JA) then
  begin
    FontPage.Values[0] := JsonField(String(JA), 'font_src');   { the folder the copy came from }
    if FontPage.Values[0] = '' then FontPage.Values[0] := JsonField(String(JA), 'font_dir');
  end;
  Src := 'command line';
  if (DumpPage.Values[0] = '') and (UpdatePage.Values[0] = '') and (EbootPage.Values[0] = '') then begin
    DumpPage.Values[0] := GetPreviousData('DumpDir', '');
    UpdatePage.Values[0] := GetPreviousData('UpdateDir', '');
    EbootPage.Values[0] := GetPreviousData('EbootFile', '');
    Src := 'earlier install';
  end;
  if (DumpPage.Values[0] = '') and (UpdatePage.Values[0] = '') and (EbootPage.Values[0] = '') and
     (WizardForm.PrevAppDir <> '') and
     LoadStringFromFile(AddBackslash(WizardForm.PrevAppDir) + 'build\paths.json', JA) then begin
    J := String(JA);
    DumpPage.Values[0] := JsonField(J, 'dump');
    UpdatePage.Values[0] := JsonField(J, 'update');
    EbootPage.Values[0] := JsonField(J, 'eboot');
    Src := 'earlier build (build\paths.json)';
  end;
  if (DumpPage.Values[0] = '') and (UpdatePage.Values[0] = '') and (EbootPage.Values[0] = '') then
    Log('game folders: none given or recorded')
  else
    Log('game folders from the ' + Src);
end;

procedure FontBrowseClick(Sender: TObject);
var
  D: String;
begin
  D := FontPage.Values[0];
  if BrowseForFolder('Pick the folder that holds SCE-PS3-*.TTF:', D, False) then FontPage.Values[0] := D;
end;

function IsAdvanced: Boolean;
begin
  Result := SourcePage.Values[1];     { the "Customise" checkbox }
end;

{ The Customise choice is remembered from an earlier setup (previous data), so a test walk (and a support log) must see it:
  "customise: on|off" is logged when the page opens and after every click on a box. }
procedure LogCustomise;
begin
  if IsAdvanced then Log('customise: on') else Log('customise: off');
end;

procedure CustomiseClick(Sender: TObject);
begin
  LogCustomise;
end;

function NewCheck(Page: TWizardPage; ATop: Integer; ACaption: String): TNewCheckBox;
begin
  Result := TNewCheckBox.Create(Page);
  Result.Parent := Page.Surface;
  Result.Top := ATop;
  Result.Width := Page.SurfaceWidth;
  Result.Height := ScaleY(18);
  Result.Caption := ACaption;
end;

function NewCombo(Page: TWizardPage; ATop: Integer; ACaption: String; Items: array of String): TNewComboBox;
var
  I: Integer;
  L: TNewStaticText;
begin
  L := TNewStaticText.Create(Page);
  L.Parent := Page.Surface;
  L.Top := ATop + ScaleY(3);
  L.Caption := ACaption;
  Result := TNewComboBox.Create(Page);
  Result.Parent := Page.Surface;
  Result.Style := csDropDownList;
  Result.Left := ScaleX(150);
  Result.Top := ATop;
  Result.Width := Page.SurfaceWidth - Result.Left;
  for I := 0 to GetArrayLength(Items) - 1 do Result.Items.Add(Items[I]);
  Result.ItemIndex := 0;
end;

{ Step 9s: the Advanced page. The combo texts start with the value firstrun.py takes (ComboValue). }
procedure CreateAdvancedPage;
var
  Y: Integer;
begin
  AdvPage := CreateCustomPage(FontPage.ID, 'Advanced options', 'Everything here is optional; the defaults suit most PCs.');
  Y := 0;
  CopyDataChk := NewCheck(AdvPage, Y, 'Copy the game files into the install (about 33 GB; then the originals may go)');
  Y := Y + ScaleY(24);
  FontCopyChk := NewCheck(AdvPage, Y, 'Copy the PS3 fonts into the install (else read from their folder)');
  FontCopyChk.Checked := True;
  Y := Y + ScaleY(24);
  FmaCombo := NewCombo(AdvPage, Y, 'CPU code (FMA3):', ['auto: test this CPU', 'on: AVX + FMA3 (faster)',
    'off: any 64-bit CPU']);
  Y := Y + ScaleY(28);
  MemCombo := NewCombo(AdvPage, Y, 'Build memory:', ['auto: low-memory at 8 GB of RAM or less',
    'on: Low-memory build (slower)', 'off: all cores']);
  Y := Y + ScaleY(28);
  WinCombo := NewCombo(AdvPage, Y, 'Window size:', ['default (1280x720)', '720p', '900p', '1080p', '1440p', '2160p']);
  Y := Y + ScaleY(28);
  LangCombo := NewCombo(AdvPage, Y, 'Game language:', ['default: the system language', 'en: English',
    'fr: French', 'de: German', 'it: Italian', 'es: Spanish', 'nl: Dutch', 'pt: Portuguese', 'ru: Russian',
    'pl: Polish']);
  Y := Y + ScaleY(28);
  with TNewStaticText.Create(AdvPage) do begin
    Parent := AdvPage.Surface;
    Top := Y;
    AutoSize := False;
    WordWrap := True;
    Width := AdvPage.SurfaceWidth;
    Height := ScaleY(32);
    Caption := 'Shader warm-up and the build cleanup are on the previous page.';
  end;
end;

{ 'on: AVX + FMA3 (faster)' -> 'on'; the default entries (index 0) -> '' }
function ComboValue(C: TNewComboBox): String;
var
  P: Integer;
begin
  Result := '';
  if C.ItemIndex <= 0 then Exit;
  Result := C.Items[C.ItemIndex];
  P := Pos(':', Result);
  if P > 0 then Result := Copy(Result, 1, P - 1);
end;

procedure SelectByValue(C: TNewComboBox; V: String);
var
  I: Integer;
begin
  if V = '' then Exit;
  for I := 0 to C.Items.Count - 1 do
    if (C.Items[I] = V) or (Pos(V + ':', C.Items[I]) = 1) then C.ItemIndex := I;
end;

{ Silent installs and installs over an earlier one: the type and the Advanced choices from the command line }
procedure LoadSetupChoices;
var
  T: String;
begin
  T := Lowercase(ExpandConstant('{param:TYPE|}'));
  if T = '' then T := GetPreviousData('SetupType', '');   { an install over an earlier one: its choice }
  SourcePage.Values[1] := T = 'advanced';
  CopyDataChk.Checked := ExpandConstant('{param:COPYDATA|0}') = '1';
  FontCopyChk.Checked := ExpandConstant('{param:FONTCOPY|1}') <> '0';
  SelectByValue(FmaCombo, Lowercase(ExpandConstant('{param:FMA|}')));
  SelectByValue(MemCombo, Lowercase(ExpandConstant('{param:LOWMEM|}')));
  SelectByValue(WinCombo, ExpandConstant('{param:WINDOW|}'));
  SelectByValue(LangCombo, Lowercase(ExpandConstant('{param:LANG|}')));
end;

function CopyGameData: Boolean;
begin
  Result := IsAdvanced and CopyDataChk.Checked;
end;

{ The dump folder is copied by Inno; an ISO is not (firstrun.py extracts it into the same game\disc folder) }
function CopyDumpFolder: Boolean;
begin
  Result := CopyGameData and not IsIsoPick(DumpPage.Values[0]);
end;

function DumpSrc(Param: String): String;
begin
  Result := DumpPage.Values[0];
end;

function UpdateSrc(Param: String): String;
begin
  Result := UpdatePage.Values[0];
end;

function EbootSrc(Param: String): String;
begin
  Result := EbootPage.Values[0];
end;

{ The EBOOT is copied on its own only when it is not inside the update folder (the update copy carries it) }
function EbootInUpdate: Boolean;
begin
  Result := Pos(Lowercase(AddBackslash(UpdatePage.Values[0])), Lowercase(EbootPage.Values[0])) = 1;
end;

function CopyEbootFile: Boolean;
begin
  Result := CopyGameData and not EbootInUpdate;
end;

{ The game paths firstrun.py gets: the picked folders, or their copies in the install }
function BuildDump: String;
begin
  if CopyGameData and not IsIsoPick(DumpPage.Values[0]) then Result := ExpandConstant('{app}\game\disc')
  else Result := DumpPage.Values[0];
end;

function BuildUpdate: String;
begin
  if CopyGameData then Result := ExpandConstant('{app}\game\dev_hdd0\game\') + DiscTitleId('')
  else Result := UpdatePage.Values[0];
end;

function BuildEboot: String;
begin
  Result := EbootPage.Values[0];
  if not CopyGameData then Exit;
  if EbootInUpdate then
    Result := AddBackslash(BuildUpdate) + Copy(Result, Length(AddBackslash(UpdatePage.Values[0])) + 1, Length(Result))
  else Result := ExpandConstant('{app}\game\EBOOT.elf');
end;

{ The font answer firstrun.py gets: "-" = no fonts (not the last build folder), "auto" = Recommended: the
  earlier install's font folder (build\paths.json, issue #60), else the RPCS3 dev_flash\data\font folder beside the
  update, if any (firstrun.py font_auto) }
function BuildFontArg: String;
begin
  Result := FontPage.Values[0];
  if Result = '' then Result := '-';
  if not IsAdvanced then Result := 'auto';
end;

{ The page names what it found in the picked folder (the title id), so a wrong pick is clear before Next }
procedure DumpIsoClick(Sender: TObject);
var
  F: String;
begin
  F := DumpPage.Values[0];
  if not IsIsoPick(F) then F := '';
  if GetOpenFileName('Pick your decrypted Killzone 3 disc image', F, '', 'ISO images (*.iso)|*.iso|All files|*.*', 'iso') then
    DumpPage.Values[0] := F;
end;

procedure DumpEditChange(Sender: TObject);
var
  D, Id: String;
begin
  D := ResolveDump(DumpPage.Values[0]);
  if Trim(D) = '' then DumpInfo.Caption := ''
  else if IsIsoPick(D) then
    DumpInfo.Caption := 'ISO image ' + ExtractFileName(D) + '. Setup checks the disc inside it when the build starts, ' +
      'then copies its game files (about 10 GB) into the install folder.'
  else if DumpProblem(D, Id) = '' then begin
    if RegionOf(Id) = 'EU' then DumpInfo.Caption := 'Found: ' + Id + ' (EU disc, untested region)'
    else if RegionOf(Id) = 'Asia' then DumpInfo.Caption := 'Found: ' + Id + ' (Asian disc, untested region)'
    else if RegionOf(Id) = 'JP' then DumpInfo.Caption := 'Found: ' + Id + ' (Japanese disc, untested region)'
    else DumpInfo.Caption := 'Found: ' + Id + ' (US disc)';
  end else if Id <> '' then DumpInfo.Caption := 'Found: ' + Id + '. ' + DumpProblem(D, Id)
  else DumpInfo.Caption := 'No Killzone 3 dump found here: PS3_GAME\PARAM.SFO is missing.';
end;

{ The first of [ ] ; in Dir, or '' when there is none: a CMake installed under such a folder fails its own compiler
  detection while configuring (public issue 20) }
function HasCMakeBadChar(Dir: String): String;
var
  I: Integer;
begin
  Result := '';
  for I := 1 to Length(Dir) do
    if (Dir[I] = '[') or (Dir[I] = ']') or (Dir[I] = ';') then begin
      Result := Dir[I];
      Exit;
    end;
end;

var
  StaleDirNote: String;

{ The folder an earlier install of this app recorded (Inno's uninstall key, per-user or machine-wide), or '' }
function PreviousInstallDir: String;
var
  K, S: String;
begin
  Result := '';
  K := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{08141EE8-C3FD-416B-9F09-5977CFF2F6A3}_is1';
  if RegQueryStringValue(HKCU, K, 'Inno Setup: App Path', S) or RegQueryStringValue(HKLM, K, 'Inno Setup: App Path', S) then
    Result := RemoveBackslashUnlessRoot(S);
end;

{ Public issue 20 follow-up: Inno proposes the folder of the previous install. When that folder holds [ ] ; (the
  build fails there) or no longer exists (renamed or moved by hand), the folder page proposes the default folder
  instead and says why; the old folder is never recreated. A normal previous folder stays (upgrade in place). Only
  acts on the proposal itself: a folder typed or passed with /DIR= that differs from the recorded one is left alone;
  /DIR= naming the recorded folder itself, when it holds [ ] ; or no longer exists, is replaced by the default too
  (logged). }
procedure DropStalePreviousDir;
var
  Prev, Why: String;
begin
  Prev := PreviousInstallDir;
  if (Prev = '') or (CompareText(RemoveBackslashUnlessRoot(WizardDirValue), Prev) <> 0) then Exit;
  if HasCMakeBadChar(Prev) <> '' then
    Why := 'contains the character "' + HasCMakeBadChar(Prev) + '", which the build tools cannot use'
  else if not DirExists(Prev) then
    Why := 'no longer exists'
  else
    Exit;
  WizardForm.DirEdit.Text := ExpandConstant('{localappdata}\Programs\{#AppDirName}');
  StaleDirNote := 'The folder of the earlier install (' + Prev + ') ' + Why + ', so the default folder is proposed.';
  WizardForm.SelectDirBrowseLabel.Caption := StaleDirNote + ' ' + WizardForm.SelectDirBrowseLabel.Caption;
  Log('install folder: the previous folder ' + Prev + ' ' + Why + '; proposing the default');
end;

{ ---- "Use my RPCS3 install": the logic is tools/release/rpcs3_import.py (host-tested, test_rpcs3_import.py); this only
  runs it from the temp folder (before anything is installed) and passes the answers on. Results are key=value
  files. Ported from the Killzone 2 port's installer (same author, MIT). ASSUMPTION: ExtractTemporaryFiles keeps the
  entries' relative folders (the Check now button already relies on it); the wizard walk under Proton/VM confirms it. }
function KVAll(Lines: TArrayOfString; Key: String; Sep: String): String;
var
  I: Integer;
begin
  Result := '';
  for I := 0 to GetArrayLength(Lines) - 1 do
    if Pos(Key + '=', Lines[I]) = 1 then begin
      if Result <> '' then Result := Result + Sep;
      Result := Result + Copy(Lines[I], Length(Key) + 2, MaxInt);
    end;
end;

function KV(Lines: TArrayOfString; Key: String): String;
var
  P: Integer;
begin
  Result := KVAll(Lines, Key, #13#10);
  P := Pos(#13#10, Result);
  if P > 0 then Result := Copy(Result, 1, P - 1);
end;

{ Runs rpcs3_import.py with Args and waits for its --out file (the window keeps answering). False = it did not run
  or stopped on an unexpected error (status=error). Lines holds the result. }
function Rpcs3Run(Args, Caption: String; var Lines: TArrayOfString): Boolean;
var
  Pg: TOutputMarqueeProgressWizardPage;
  ResFile: String;
  RC, I: Integer;
begin
  Result := False;
  ResFile := ExpandConstant('{tmp}\rpcs3-result.txt');
  DeleteFile(ResFile);
  DeleteFile(ResFile + '.pid');
  try
    ExtractTemporaryFiles('{tmp}\vcheck\*');
    ExtractTemporaryFile('eboot_ids.json');
    FileCopy(ExpandConstant('{tmp}\eboot_ids.json'), ExpandConstant('{tmp}\vcheck\eboot_ids.json'), False);
  except
    Log('rpcs3_import: could not unpack its files (' + GetExceptionMessage + ')');
    Exit;
  end;
  { the command name only: the arguments hold the player's paths }
  Log('rpcs3_import: ' + Copy(Args, 1, Pos(' ', Args + ' ') - 1));
  if not Exec(ExpandConstant('{tmp}\vcheck\python\python.exe'),
      '-I ' + QArg(ExpandConstant('{tmp}\vcheck\rpcs3_import.py')) + ' ' + Args + ' --out ' + QArg(ResFile), '',
      SW_HIDE, ewNoWait, RC) then Exit;
  Pg := CreateOutputMarqueeProgressPage('Your RPCS3', Caption);
  ProgPageID := Pg.ID;
  ProgPageName := 'rpcs3-lookup';
  Log('page: rpcs3-lookup');
  Pg.Show;
  try
    for I := 1 to 3000 do begin     { up to 5 minutes: a sleeping disk spins up first }
      if FileExists(ResFile) then Break;
      if (HelperGone(ResFile + '.pid') or ((I > 300) and not FileExists(ResFile + '.pid'))) and not FileExists(ResFile) then begin
        Log('rpcs3_import: the helper ended without a result');     { it exited, or never started }
        Break;
      end;
      Pg.Animate;
      Sleep(100);
    end;
  finally
    Pg.Hide;
  end;
  Result := FileExists(ResFile) and LoadStringsFromFile(ResFile, Lines) and (GetArrayLength(Lines) >= 1) and
    (Pos('status=error', Lines[0]) = 0);
  if not Result then Log('rpcs3_import: no result, or it stopped on an unexpected error');
end;

function RpcsLooksRight(Dir: String): Boolean;
var
  D: String;
begin
  D := AddBackslash(Dir);
  Result := (Dir = '') or FileExists(D + 'rpcs3.exe') or FileExists(D + 'config\games.yml') or
    FileExists(D + 'games.yml') or FileExists(D + 'config\vfs.yml') or FileExists(D + 'vfs.yml');
end;

{ The Next click on the RPCS3 folder page: find RPCS3, read the three game paths from it. True = go on (the three
  pages are then skipped, or the player chose to pick the folders by hand). False = stay here. }
function ResolveRpcs3: Boolean;
var
  Lines: TArrayOfString;
  Root, Probs, Msg: String;
  I: Integer;
begin
  Result := False;
  Rpcs3Filled := False;
  Root := RpcsPage.Values[0];
  if Root = '' then begin
    if not (Rpcs3Run('--detect', 'Looking for your RPCS3...', Lines) and (KV(Lines, 'status') = 'ok')) then begin
      Result := MsgBox('No RPCS3 folder was found in the usual places. Pick its folder on this page, or pick the ' +
        'game folders yourself.' + #13#10 + #13#10 + 'Pick the game folders yourself now?', mbInformation,
        MB_YESNO) = IDYES;
      if Result then SourcePage.Values[0] := False;
      Exit;
    end;
    Root := KV(Lines, 'root');
    if MsgBox('Found RPCS3 at ' + Root + #13#10#13#10 + 'Use it for the game files? Setup looks only at Killzone 3 ' +
        '(BCUS98234, BCES01007, BCAS25008, BCJS30066) in it, in place.', mbConfirmation, MB_YESNO) <> IDYES then Exit;
  end;
  if not Rpcs3Run('--resolve --rpcs3 ' + QArg(Root), 'Looking for Killzone 3 in your RPCS3...',
      Lines) then begin
    MsgBox('The RPCS3 lookup did not run. You can pick the game folders yourself (untick the RPCS3 box on the ' +
      'previous page).', mbError, MB_OK);
    Exit;
  end;
  if KV(Lines, 'status') = 'ok' then begin
    DumpPage.Values[0] := KV(Lines, 'dump');
    UpdatePage.Values[0] := KV(Lines, 'update');
    EbootPage.Values[0] := KV(Lines, 'eboot');
    Rpcs3Filled := True;
    Log('rpcs3 import: disc dump, update and EBOOT found in RPCS3');
    Result := True;
    Exit;
  end;
  Probs := '';
  for I := 0 to GetArrayLength(Lines) - 1 do
    if (Pos('problem=', Lines[I]) = 1) and (Pos('|', Lines[I]) < Length(Lines[I])) then   { empty text: the help says it }
      Probs := Probs + Copy(Lines[I], Pos('|', Lines[I]) + 1, MaxInt) + #13#10;
  Log('rpcs3 import: ' + KV(Lines, 'status') + ' (' + KVAll(Lines, 'problem', ', ') + ')');
  if KV(Lines, 'status') = 'not_found' then
    Msg := 'That folder does not look like an RPCS3 install.'
  else
    Msg := Probs + #13#10 + KVAll(Lines, 'help', #13#10#13#10);
  if MsgBox(Msg + #13#10#13#10 + 'Yes picks the game folders yourself now. No stays here: fix it in RPCS3, then Next ' +
      'checks again.', mbError, MB_YESNO or MB_DEFBUTTON2) = IDYES then begin
    SourcePage.Values[0] := False;
    Result := True;
  end;
end;

procedure InitializeWizard;
begin
  ApplyHeadingFonts;
  DropStalePreviousDir;
  { One page for the two choices (no "Setup type" page): Recommended is the default flow; the tasks, fonts and
    Advanced pages appear only with "Customise" ticked. The RPCS3 checkbox and its folder page are ported from the
    Killzone 2 port's wizard (same author, MIT). }
  SourcePage := CreateInputOptionPage(wpLicense, 'Your game files',
    'Where are your Killzone 3 files?',
    'Setup needs your own disc dump, the 1.14 update and the decrypted EBOOT. It reads them in place: never ' +
    'changed, never copied (an ISO is the one exception: its files are copied out of it).', False, False);
  SourcePage.Add('Use my RPCS3 install (setup finds the disc, the update and the EBOOT for you)');
  SourcePage.Add('Customise: copy the game files, fonts, CPU, window, language, shaders, cleanup');
  SourcePage.CheckListBox.OnClickCheck := @CustomiseClick;
  RpcsPage := CreateInputDirPage(SourcePage.ID, 'Your RPCS3 folder',
    'Setup looks at Killzone 3 in your RPCS3.',
    'Pick the folder of your RPCS3 (the one with rpcs3.exe or its config folder). Leave it empty to look in ' +
    'RPCS3''s usual places; setup asks before it uses one. Setup looks only at Killzone 3 (BCUS98234, BCES01007, ' +
    'BCAS25008, BCJS30066) in its files, and reads them in place. RPCS3''s documentation: https://rpcs3.net/quickstart', False, '');
  RpcsPage.Add('RPCS3 folder:');
  DumpPage := CreateInputDirPage(wpSelectTasks, 'Your disc dump',
    'Killzone 3, US disc (BCUS98234; the EU BCES01007, Asian BCAS25008 and Japanese BCJS30066 discs are untested), decrypted.',
    'Pick the folder that holds PS3_GAME (picking PS3_GAME itself also works), or a decrypted .iso file. Setup never ' +
    'changes it, and reads a folder in place unless you choose to copy it (Customise); the files of an ISO are copied ' +
    'out of it into the install folder (about 10 GB).', False, '');
  DumpPage.Add('Disc dump folder (holds PS3_GAME) or decrypted ISO file:');
  DumpIsoBtn := TNewButton.Create(DumpPage);
  DumpIsoBtn.Parent := DumpPage.Surface;
  DumpIsoBtn.Left := 0;
  DumpIsoBtn.Top := DumpPage.Edits[0].Top + DumpPage.Edits[0].Height + ScaleY(8);
  DumpIsoBtn.Width := ScaleX(150);
  DumpIsoBtn.Height := ScaleY(24);
  DumpIsoBtn.Caption := 'Browse for &ISO file...';
  DumpIsoBtn.OnClick := @DumpIsoClick;
  DumpInfo := TNewStaticText.Create(DumpPage);
  DumpInfo.Parent := DumpPage.Surface;
  DumpInfo.Left := 0;
  DumpInfo.Top := DumpIsoBtn.Top + DumpIsoBtn.Height + ScaleY(10);
  DumpInfo.AutoSize := False;
  DumpInfo.WordWrap := True;
  DumpInfo.Width := DumpPage.SurfaceWidth;
  DumpInfo.Height := ScaleY(48);
  DumpPage.Edits[0].OnChange := @DumpEditChange;
  UpdatePage := CreateInputDirPage(DumpPage.ID, 'Update 1.14',
    'The port is built on 1.14.',
    'Pick the folder that holds the 1.14 update (named BCUS98234, BCES01007, BCAS25008 or BCJS30066; an update from another region gave the same game data in our tests).' + #13#10 +
    'RPCS3: once you install the update in RPCS3 (see its documentation), it is in RPCS3''s dev_hdd0\game folder.' + #13#10 +
    'PS3: copy dev_hdd0\game\<title id> from the console.', False, '');
  UpdatePage.Add('1.14 update folder (named like the disc, e.g. BCUS98234):');
  EbootPage := CreateInputFilePage(UpdatePage.ID, 'Decrypted EBOOT',
    'The 1.14 update''s EBOOT, decrypted.',
    'EBOOT.elf, the decrypted form of EBOOT.BIN in the 1.14 update''s USRDIR folder (dev_hdd0\game\BCUS98234\USRDIR ' +
    'or your region''s id), made from your own copy. Not the disc''s PS3_GAME\USRDIR\EBOOT: that one is 1.00, and ' +
    'this release needs the 1.14 one. This installer includes no decryption tools.');
  EbootPage.Add('EBOOT.elf:', 'ELF files (*.elf)|*.elf|All files|*.*', '.elf');
  { The kz3.ini font_dir (KZ3_FONT_DIR, patch 5005); empty = the port's own font choice }
  FontPage := CreateInputQueryPage(EbootPage.ID, 'PS3 fonts (optional)',
    'The PS3''s own fonts for the game''s text.',
    'Your PS3 firmware''s dev_flash\data\font folder, e.g. from an emulator install (RPCS3: dev_flash\data\font ' +
    'in its folder). Optional: leave it empty to skip. Its font files are copied into the install unless you untick ' +
    'that on the next page.');
  FontPage.Add('Font folder (holds SCE-PS3-*.TTF):', False);
  FontPage.Edits[0].Width := FontPage.SurfaceWidth - ScaleX(90);
  FontBrowse := TNewButton.Create(FontPage);
  FontBrowse.Parent := FontPage.Surface;
  FontBrowse.Left := FontPage.SurfaceWidth - ScaleX(80);
  FontBrowse.Top := FontPage.Edits[0].Top - ScaleY(1);
  FontBrowse.Width := ScaleX(80);
  FontBrowse.Height := FontPage.Edits[0].Height + ScaleY(2);
  FontBrowse.Caption := 'B&rowse...';
  FontBrowse.OnClick := @FontBrowseClick;
  CreateAdvancedPage;
  { Install over an earlier version: the folders picked last time }
  LoadGamePaths;
  LoadSetupChoices;
  { RPCS3 is offered first when its usual folder exists here (display only; rpcs3_import.py does the real search) }
  if DirExists(ExpandConstant('{userappdata}\rpcs3')) then RpcsPage.Values[0] := ExpandConstant('{userappdata}\rpcs3')
  else if DirExists(ExpandConstant('{localappdata}\Programs\rpcs3')) then
    RpcsPage.Values[0] := ExpandConstant('{localappdata}\Programs\rpcs3');
  SourcePage.Values[0] := RpcsPage.Values[0] <> '';
  if GetPreviousData('UseRpcs3', '') <> '' then SourcePage.Values[0] := GetPreviousData('UseRpcs3', '') = '1';
  if GetPreviousData('Rpcs3Dir', '') <> '' then RpcsPage.Values[0] := GetPreviousData('Rpcs3Dir', '');

  { Welcome page: "Check now" (one-shot, opt-in by the click) and, after a newer release is found, its page. }
  CheckBtn := TNewButton.Create(WizardForm);
  CheckBtn.Parent := WizardForm.WelcomePage;
  CheckBtn.Left := WizardForm.WelcomeLabel2.Left;
  { Two text lines of room under the button (wizard test 2026-10-12: one line ran past the page's right edge) }
  CheckBtn.Top := WizardForm.WelcomePage.Height - ScaleY(72);
  CheckBtn.Width := ScaleX(160);
  CheckBtn.Height := ScaleY(24);
  CheckBtn.Caption := 'Check for a new version';
  CheckBtn.OnClick := @CheckNowClick;
  ReleaseBtn := TNewButton.Create(WizardForm);
  ReleaseBtn.Parent := WizardForm.WelcomePage;
  ReleaseBtn.Left := CheckBtn.Left + CheckBtn.Width + ScaleX(8);
  ReleaseBtn.Top := CheckBtn.Top;
  ReleaseBtn.Width := ScaleX(140);
  ReleaseBtn.Height := CheckBtn.Height;
  ReleaseBtn.Caption := 'Open release page';
  ReleaseBtn.Visible := False;
  ReleaseBtn.OnClick := @ReleaseClick;
  CheckLbl := TNewStaticText.Create(WizardForm);
  CheckLbl.Parent := WizardForm.WelcomePage;
  CheckLbl.Left := CheckBtn.Left;
  CheckLbl.Top := CheckBtn.Top + CheckBtn.Height + ScaleY(6);
  CheckLbl.AutoSize := False;
  CheckLbl.WordWrap := True;
  CheckLbl.Width := WizardForm.WelcomePage.Width - CheckLbl.Left - ScaleX(16);
  CheckLbl.Height := ScaleY(30);
  CheckLbl.Caption := 'One anonymous request to GitHub, only on your click. Nothing about you or the game is sent.';

  { Directory page: Inno's folder icon left an empty gap under Proton (UI review 21) and the page reads the same
    without it, so the text starts at the icon's left edge on every system. }
  WizardForm.SelectDirBitmapImage.Visible := False;
  WizardForm.SelectDirLabel.Width := WizardForm.SelectDirLabel.Left + WizardForm.SelectDirLabel.Width -
    WizardForm.SelectDirBitmapImage.Left;
  WizardForm.SelectDirLabel.Left := WizardForm.SelectDirBitmapImage.Left;
  Log('page: welcome');     { the first page is shown right after this; the walk and support logs start from here }
end;

{ Kept with the uninstall entry for the next install over this one }
procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  SetPreviousData(PreviousDataKey, 'DumpDir', DumpPage.Values[0]);
  SetPreviousData(PreviousDataKey, 'UpdateDir', UpdatePage.Values[0]);
  SetPreviousData(PreviousDataKey, 'EbootFile', EbootPage.Values[0]);
  SetPreviousData(PreviousDataKey, 'FontDir', FontPage.Values[0]);
  if SourcePage.Values[0] then SetPreviousData(PreviousDataKey, 'UseRpcs3', '1')
  else SetPreviousData(PreviousDataKey, 'UseRpcs3', '0');
  SetPreviousData(PreviousDataKey, 'Rpcs3Dir', RpcsPage.Values[0]);
  if IsAdvanced then SetPreviousData(PreviousDataKey, 'SetupType', 'advanced')
  else SetPreviousData(PreviousDataKey, 'SetupType', 'recommended');
end;

{ Ready page: the picked game folders too (UI review 15) }
function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo,
  MemoGroupInfo, MemoTasksInfo: String): String;
begin
  if CopyGameData then
    Result := MemoDirInfo + NewLine + NewLine + 'Your game files (copied into the install, about 33 GB):' + NewLine
  else if IsIsoPick(DumpPage.Values[0]) then
    Result := MemoDirInfo + NewLine + NewLine +
      'Your game files (the ISO''s files are copied into the install, about 10 GB; the update is read in place):' + NewLine
  else
    Result := MemoDirInfo + NewLine + NewLine + 'Your game files (read in place, never copied):' + NewLine;
  Result := Result +
    Space + 'Disc dump: ' + DumpPage.Values[0] + NewLine +
    Space + '1.14 update: ' + UpdatePage.Values[0] + NewLine +
    Space + 'Decrypted EBOOT: ' + EbootPage.Values[0];
  if IsAdvanced and (FontPage.Values[0] <> '') then begin
    Result := Result + NewLine + Space + 'PS3 fonts: ' + FontPage.Values[0];
    if FontCopyChk.Checked then Result := Result + ' (copied)';
  end;
  if IsAdvanced then begin
    Result := Result + NewLine + NewLine + 'Advanced options:' + NewLine + Space + 'CPU code: ' +
      FmaCombo.Items[FmaCombo.ItemIndex] + NewLine + Space + 'Build memory: ' + MemCombo.Items[MemCombo.ItemIndex] + NewLine + Space + 'Window: ' + WinCombo.Items[WinCombo.ItemIndex] + NewLine +
      Space + 'Language: ' + LangCombo.Items[LangCombo.ItemIndex];
  end;
  if MemoGroupInfo <> '' then Result := Result + NewLine + NewLine + MemoGroupInfo;
  { The group labels' leading line break (UI review 20) comes after Inno's indent: move the indent past it }
  StringChangeEx(MemoTasksInfo, Space + NewLine, NewLine + Space, True);
  if MemoTasksInfo <> '' then Result := Result + NewLine + NewLine + MemoTasksInfo;
end;

{ A stable name for each page (support logs and the Proton walk read "page: <name>" lines from the setup log; never a numeric id,
  which changes with the page list). }

function PageName(PageID: Integer): String;
begin
  if (ProgPageID <> 0) and (PageID = ProgPageID) then Result := ProgPageName
  else if PageID = wpWelcome then Result := 'welcome'
  else if PageID = wpLicense then Result := 'licence'
  else if PageID = SourcePage.ID then Result := 'gamefiles'
  else if PageID = RpcsPage.ID then Result := 'rpcs3'
  else if PageID = wpSelectDir then Result := 'dir'
  else if PageID = wpSelectTasks then Result := 'tasks'
  else if PageID = DumpPage.ID then Result := 'dump'
  else if PageID = UpdatePage.ID then Result := 'update'
  else if PageID = EbootPage.ID then Result := 'eboot'
  else if PageID = FontPage.ID then Result := 'fonts'
  else if PageID = AdvPage.ID then Result := 'advanced'
  else if PageID = wpReady then Result := 'ready'
  else if PageID = wpPreparing then Result := 'preparing'
  else if PageID = wpInstalling then Result := 'installing'
  else if PageID = wpFinished then Result := 'finish'
  else Result := 'other-' + IntToStr(PageID);
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  Log('page: ' + PageName(CurPageID));
  if CurPageID = SourcePage.ID then LogCustomise;
  if (CurPageID = wpSelectDir) and (StaleDirNote = '') then DropStalePreviousDir;
  if (CurPageID = wpFinished) and BuildFailed then begin
    if BuildStopped then
      WizardForm.FinishedLabel.Caption := '{#AppName} is installed; the build was stopped. Start {#AppName} ' +
        'to resume it where it stopped.'
    else
      WizardForm.FinishedLabel.Caption := '{#AppName} is installed, but the build did not finish. Start ' +
        '{#AppName} to try again from where it stopped, or report the problem with the install log.';
  end;
  if (CurPageID = EbootPage.ID) and (EbootPage.Values[0] = '') then
    EbootPage.Values[0] := AddBackslash(UpdatePage.Values[0]) + 'USRDIR\EBOOT.elf';
end;

{ Recommended: the update's own decrypted EBOOT when it is there (the EBOOT page shows only when it is not) }
procedure DefaultEboot;
var
  E: String;
begin
  E := AddBackslash(UpdatePage.Values[0]) + 'USRDIR\EBOOT.elf';
  { a recorded EBOOT of another version (issue #8: the disc's 1.00 one) gives way to the update's own one too }
  if (not IsAdvanced) and ((EbootPage.Values[0] = '') or not FileExists(EbootPage.Values[0]) or
      (EbootProblem(EbootPage.Values[0]) <> '')) and FileExists(E) then
    EbootPage.Values[0] := E;
end;

function FontsOK(Dir: String): Boolean;
var
  FR: TFindRec;
begin
  Result := FindFirst(AddBackslash(Dir) + 'SCE-PS3-*.TTF', FR);
  if Result then FindClose(FR);
end;

{ Install folder rules: uninstall removes the whole install folder, so the last folder name is always ours and an
  existing foreign non-empty folder is refused. The player picks the parent only. }
function DirHasFiles(Dir: String): Boolean;
var
  FR: TFindRec;
begin
  Result := False;
  if not FindFirst(AddBackslash(Dir) + '*', FR) then Exit;
  try
    repeat
      if (FR.Name <> '.') and (FR.Name <> '..') then Result := True;
    until Result or (not FindNext(FR));
  finally
    FindClose(FR);
  end;
end;

function IsProtectedFolder(Dir: String): Boolean;
var
  D, Prof: String;
begin
  D := Lowercase(RemoveBackslashUnlessRoot(Dir));
  Prof := RemoveBackslashUnlessRoot(ExpandConstant('{%USERPROFILE|}'));
  Result := (D = Lowercase(RemoveBackslashUnlessRoot(ExtractFileDrive(Dir)))) or
    (D = Lowercase(RemoveBackslashUnlessRoot(ExpandConstant('{win}')))) or
    (D = Lowercase(RemoveBackslashUnlessRoot(ExpandConstant('{commonpf}')))) or
    (D = Lowercase(RemoveBackslashUnlessRoot(ExpandConstant('{userdocs}')))) or
    (D = Lowercase(RemoveBackslashUnlessRoot(ExpandConstant('{userdesktop}')))) or
    ((Prof <> '') and ((D = Lowercase(Prof)) or (D = Lowercase(Prof + '\Downloads'))));
end;

{ True when Dir is OneDrive's folder or inside it (the OneDrive, OneDriveConsumer and OneDriveCommercial
  environment variables, case-insensitive prefix match on whole path components; the same for silent installs) }
function InOneDrive(Dir: String): Boolean;
var
  D, B: String;
  I: Integer;
  Vars: array of String;
begin
  Result := False;
  D := Lowercase(RemoveBackslashUnlessRoot(Dir));
  SetArrayLength(Vars, 3);
  Vars[0] := 'OneDrive';
  Vars[1] := 'OneDriveConsumer';
  Vars[2] := 'OneDriveCommercial';
  for I := 0 to 2 do begin
    B := Lowercase(RemoveBackslashUnlessRoot(GetEnv(Vars[I])));
    if (B <> '') and ((D = B) or (Pos(B + '\', D) = 1)) then
      Result := True;
  end;
end;

{ '' when Dir (the final install folder) is acceptable, else the reason }
function InstallDirProblem(Dir: String): String;
var
  D: String;
begin
  Result := '';
  D := RemoveBackslashUnlessRoot(Dir);
  if HasCMakeBadChar(D) <> '' then
    Result := 'The folder ' + D + ' contains the character "' + HasCMakeBadChar(D) + '". The build tools (CMake) cannot ' +
      'use a folder name with [ ] or ; and would stop while configuring. Choose a folder whose whole path has none of ' +
      '[ ] ; (the default, %LOCALAPPDATA%\Programs\{#AppDirName}, is fine).'
  else if CompareText(ExtractFileName(D), '{#AppDirName}') <> 0 then
    Result := 'The install folder must be called "{#AppDirName}" (it is: ' + D + ').'
  else if InOneDrive(D) then
    Result := 'The folder ' + D + ' is inside OneDrive, which syncs the build''s thousands of files while it runs ' +
      'and locks them. Choose a folder outside OneDrive (the default, %LOCALAPPDATA%\Programs\{#AppDirName}, is fine).'
  else if IsProtectedFolder(D) then
    Result := 'This folder cannot be used as the install folder: ' + D
  else if DirExists(D) and DirHasFiles(D) and (not FileExists(AddBackslash(D) + 'unins000.exe')) then
    Result := 'The folder ' + D + ' already exists and holds files that are not from {#AppDirName}. Uninstalling ' +
      'removes the whole install folder, so choose another location or an empty one.';
end;

{ The opt-in update download (tools/release/update_fetch.py, host-tested; UNTESTED here: this Pascal was not compiled).
  Offered only when the update page found no usable update. Nothing is contacted before the player's Yes in the box
  (default No). Two questions: the download, and (only with an RPCS3 folder) starting that RPCS3 to install the package.
  True = the update folder now passes UpdateOK. }
function OfferUpdateFetch: Boolean;
var
  Lines: TArrayOfString;
  Py, Script, Disc, Offer, ResFile, Work, Rp, Args, Text, Reasons, Res, Upd: String;
  Pg: TOutputMarqueeProgressWizardPage;
  RC, I: Integer;
  Install: Boolean;
begin
  Result := False;
  Disc := RemoveBackslashUnlessRoot(DumpPage.Values[0]);
  if Disc = '' then Exit;
  if FetchDeclined then begin
    Log('update fetch: not offered again (declined earlier in this setup)');
    Exit;
  end;
  try
    ExtractTemporaryFiles('{tmp}\vcheck\*');
    ExtractTemporaryFile('eboot_ids.json');
    FileCopy(ExpandConstant('{tmp}\eboot_ids.json'), ExpandConstant('{tmp}\vcheck\eboot_ids.json'), False);
  except
    Log('update fetch: could not unpack its files (' + GetExceptionMessage + ')');
    Exit;
  end;
  Py := ExpandConstant('{tmp}\vcheck\python\python.exe');
  Script := ExpandConstant('{tmp}\vcheck\update_fetch.py');
  Offer := ExpandConstant('{tmp}\update-offer.txt');
  DeleteFile(Offer);
  { offer: no network; fails (no offer) when the disc's serial is not a known region }
  if not Exec(Py, '-I ' + QArg(Script) + ' offer --disc ' + QArg(Disc) + ' --out ' + QArg(Offer), '', SW_HIDE, ewWaitUntilTerminated, RC) then Exit;
  if (RC <> 0) or not LoadStringsFromFile(Offer, Lines) then begin
    Log('update fetch: not offered (the disc''s serial is not a known one)');
    Exit;
  end;
  Text := '';
  for I := 0 to GetArrayLength(Lines) - 1 do Text := Text + Lines[I] + #13#10;
  if MsgBox('No usable 1.14 update was found. ' + #13#10#13#10 + Text + #13#10 + 'Download it now? (No is the default; nothing is contacted until you say Yes.)',
      mbConfirmation, MB_YESNO or MB_DEFBUTTON2) <> IDYES then begin
    FetchDeclined := True;
    Log('update fetch: declined');
    Exit;
  end;
  Rp := RemoveBackslashUnlessRoot(RpcsPage.Values[0]);
  Install := (Rp <> '') and FileExists(AddBackslash(Rp) + 'rpcs3.exe') and
    (MsgBox('After the download, setup can start your RPCS3 (' + AddBackslash(Rp) + 'rpcs3.exe) to install the update, ' +
      'with no window. RPCS3 must be closed. Start it?', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES);
  Work := ExpandConstant('{localappdata}\Project-Helghast');
  ResFile := ExpandConstant('{tmp}\update-run.txt');
  DeleteFile(ResFile);
  DeleteFile(ResFile + '.pid');
  Args := '-I ' + QArg(Script) + ' run --disc ' + QArg(Disc) + ' --work ' + QArg(Work) + ' --yes --out ' + QArg(ResFile);
  if Install then Args := Args + ' --rpcs3 ' + QArg(Rp) + ' --yes-install';
  Log('update fetch: started (install through RPCS3: ' + IntToStr(Ord(Install)) + ')');
  if not Exec(Py, Args, '', SW_HIDE, ewNoWait, RC) then Exit;
  Pg := CreateOutputMarqueeProgressPage('Update 1.14', 'Downloading and checking the update (about 130 MB)...');
  ProgPageID := Pg.ID;
  ProgPageName := 'update-download';
  Log('page: update-download');
  Pg.Show;
  try
    for I := 1 to 36000 do begin      { up to an hour on a slow line }
      if FileExists(ResFile) then Break;
      if (HelperGone(ResFile + '.pid') or ((I > 300) and not FileExists(ResFile + '.pid'))) and not FileExists(ResFile) then begin
        Log('update fetch: the helper ended without a result');       { it exited, or never started }
        Break;
      end;
      Pg.Animate;
      Sleep(100);
    end;
  finally
    Pg.Hide;
  end;
  if not (FileExists(ResFile) and LoadStringsFromFile(ResFile, Lines)) then begin
    Log('update fetch: no result');
    Exit;
  end;
  Reasons := '';
  Res := '';
  Upd := '';
  for I := 0 to GetArrayLength(Lines) - 1 do begin
    if Pos('REASON ', Lines[I]) = 1 then Reasons := Reasons + Copy(Lines[I], 8, MaxInt) + #13#10
    else if Pos('RESULT ', Lines[I]) = 1 then Res := Lines[I]
    else if Pos('UPDATE ', Lines[I]) = 1 then Upd := Copy(Lines[I], 8, MaxInt);
  end;
  Log('update fetch: ' + Res);      { RESULT ok=.. step=.. elapsed=..: no paths }
  if Pos('RESULT ok=1', Res) = 1 then begin
    if Upd <> '' then UpdatePage.Values[0] := Upd;
    Result := UpdateOK(UpdatePage.Values[0]);
    if not Result then Reasons := 'The update was installed, but this folder is not the complete update yet.' + #13#10 + Reasons;
  end;
  if Reasons <> '' then MsgBox(Reasons, mbInformation, MB_OK);
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  FreeB, TotalB: Int64;
  Problem, D: String;
begin
  Result := True;
  { not in silent mode: a False here would wait for a click nobody gives; PrepareToInstall refuses a bad /DIR= }
  if (CurPageID = wpSelectDir) and (not WizardSilent) then begin
    D := RemoveBackslashUnlessRoot(WizardDirValue);
    if (D <> '') and (CompareText(ExtractFileName(D), '{#AppDirName}') <> 0) then begin
      WizardForm.DirEdit.Text := AddBackslash(D) + '{#AppDirName}';
      Log('install folder: appended "{#AppDirName}" to ' + D);
    end;
    Problem := InstallDirProblem(WizardDirValue);
    if Problem <> '' then begin
      MsgBox(Problem, mbError, MB_OK);
      Result := False;
    end;
  end else if CurPageID = RpcsPage.ID then begin
    if not RpcsLooksRight(RpcsPage.Values[0]) then begin
      MsgBox('This does not look like an RPCS3 folder (rpcs3.exe or config\games.yml is needed). Select the folder ' +
        'of your RPCS3, or leave it empty to look in the usual places.', mbError, MB_OK);
      Result := False;
    end else if not WizardSilent then
      Result := ResolveRpcs3;
  end else if CurPageID = DumpPage.ID then begin
    { The folder that holds PS3_GAME is used from here on, whichever level was picked }
    DumpPage.Values[0] := ResolveDump(DumpPage.Values[0]);
    Problem := DumpProblem(DumpPage.Values[0], D);
    if Problem <> '' then begin
      MsgBox(Problem, mbError, MB_OK);
      Result := False;
    end else begin
      if IsIsoPick(DumpPage.Values[0]) then begin
        Log('disc dump: decrypted ISO ' + DumpPage.Values[0] + ' (read by the build''s first step)');
        { the copy out of the ISO: about 10 GB for the game files, room for the build }
        if GetSpaceOnDisk64(ExtractFileDrive(WizardDirValue), FreeB, TotalB) and
           (FreeB < Int64(14) * 1024 * 1024 * 1024) then
          Result := MsgBox('The install folder''s drive has less than 14 GB free; copying the game files out of the ' +
            'ISO needs about 10 GB and the build about 4 GB more. Go on anyway?', mbConfirmation,
            MB_YESNO or MB_DEFBUTTON2) = IDYES;
      end else
        Log('disc dump: ' + DumpPage.Values[0] + ', TITLE_ID ' + D + ' (' + RegionOf(D) + ')');
      if (RegionOf(D) = 'EU') and (not EuNoted) then begin
        EuNoted := True;
        MsgBox('EU disc (BCES01007): untested region. A player''s report shows the same 1.14 EBOOT as the US ' +
          'version, but nobody has played it yet. Setup goes on.', mbInformation, MB_OK);
      end;
      if (RegionOf(D) = 'Asia') and (not AsiaNoted) then begin
        AsiaNoted := True;
        MsgBox('Asian disc (BCAS25008): untested region. Its 1.14 update carries the same EBOOT as the US one (checked on our copy), ' +
          'but nobody has played it yet. Setup goes on.', mbInformation, MB_OK);
      end;
      if (RegionOf(D) = 'JP') and (not JpNoted) then begin
        JpNoted := True;
        MsgBox('Japanese disc (BCJS30066): untested region. Its 1.14 update carries the same EBOOT as the US ' +
          'one (checked on our copy), but nobody has played it yet. Setup goes on.', mbInformation, MB_OK);
      end;
    end;
  end else if CurPageID = AdvPage.ID then begin
    { ~33 GB of game files + ~1 GB build + room (ASSUMPTION: the dump is the 31.2 GiB disc archive plus the update) }
    if CopyDataChk.Checked and GetSpaceOnDisk64(ExtractFileDrive(WizardDirValue), FreeB, TotalB) and
       (FreeB < Int64(40) * 1024 * 1024 * 1024) then
      Result := MsgBox('The install folder''s drive has less than 40 GB free; copying the game files needs about ' +
        '35 GB. Copy anyway?', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
  end else if CurPageID = UpdatePage.ID then begin
    UpdatePage.Values[0] := ResolveUpdate(UpdatePage.Values[0]);
    DefaultEboot;
    Problem := '';
    if UpdateOK(UpdatePage.Values[0]) then Problem := UpdateIdProblem(UpdatePage.Values[0], DiscIdOf(DumpPage.Values[0]));
    if Problem <> '' then begin
      MsgBox(Problem, mbError, MB_OK);
      Result := False;
    end else if UpdateOK(UpdatePage.Values[0]) and (UpdateMixNote(UpdatePage.Values[0], DiscIdOf(DumpPage.Values[0])) <> '')
                and (not MixNoted) then begin
      MixNoted := True;
      MsgBox(UpdateMixNote(UpdatePage.Values[0], DiscIdOf(DumpPage.Values[0])), mbInformation, MB_OK);
    end else if (not UpdateOK(UpdatePage.Values[0])) and not OfferUpdateFetch then begin
      { A missing 1.14 update stops here (after the opt-in download offer, only when no update was found); Next again = check again. }
      MsgBox('The 1.14 update was not found in this folder: ' + UpdateProblem(UpdatePage.Values[0]) + #13#10 + #13#10 +
        'The update folder is the installed update (dev_hdd0\game\BCUS98234, or your region''s id) and holds ' +
        'PARAM.SFO, USRDIR\EBOOT.BIN, USRDIR\added_data_ps3.psarc.edat (the update''s data archive: the 1.14 menu screens, the multiplayer map scripts ' +
        'and files that override the disc''s) and the two folders USRDIR\patch_data_ps3_sp and USRDIR\patch_data_ps3_mp with their ' +
        '.pspatch files. Copy the whole update folder, every folder inside USRDIR: without the patch folders the game starts into a black screen. ' +
        'The port is built on 1.14.' + #13#10 + #13#10 +
        'Use the 1.14 update from your own console, or the one installed in RPCS3 ' +
        '(see RPCS3''s documentation).' + #13#10 + #13#10 +
        'Then select the folder again and press Next to check again.' + FetchHint, mbError, MB_OK);
      Result := False;
    end;
  end else if (CurPageID = FontPage.ID) and (FontPage.Values[0] <> '') then begin
    if not FontsOK(FontPage.Values[0]) then begin
      MsgBox('No PS3 fonts (SCE-PS3-*.TTF) in this folder. Pick your firmware''s dev_flash\data\font folder, ' +
        'or leave the field empty to skip.', mbError, MB_OK);
      Result := False;
    end;
  end else if CurPageID = EbootPage.ID then begin
    if not FileExists(EbootPage.Values[0]) then begin
      MsgBox('No file at ' + EbootPage.Values[0] + ': EBOOT.elf is missing. Pick EBOOT.elf, the decrypted form of ' +
        'the update''s USRDIR\EBOOT.BIN made from your own copy (how to get your files ready: ' +
        'https://github.com/undecuple/project-helghast/blob/main/docs/GETTING-FILES.md).', mbError, MB_OK);
      Result := False;
    end else begin
      Problem := EbootProblem(EbootPage.Values[0]);
      if Problem <> '' then begin
        MsgBox(Problem, mbError, MB_OK);
        Result := False;
      end;
    end;
  end;
end;

{ Silent installs: the three game pages are never validated by the wizard (an empty one stopped a silent
  install with Inno's "You must enter a full path"); PrepareToInstall checks them instead. }
function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := WizardSilent and ((PageID = SourcePage.ID) or (PageID = RpcsPage.ID) or (PageID = DumpPage.ID) or
    (PageID = UpdatePage.ID) or (PageID = EbootPage.ID) or (PageID = FontPage.ID));
  { The RPCS3 folder page only for the RPCS3 box; the three game pages not when RPCS3 gave all three paths }
  if (not Result) and (PageID = RpcsPage.ID) then Result := not SourcePage.Values[0];
  if (not Result) and Rpcs3Filled and SourcePage.Values[0] and
     ((PageID = DumpPage.ID) or (PageID = UpdatePage.ID) or (PageID = EbootPage.ID)) then Result := True;
  { Recommended (no "Customise"): only the game folders (and the EBOOT when the update has no USRDIR\EBOOT.elf) }
  if (not Result) and (not IsAdvanced) then
    Result := (PageID = wpSelectTasks) or (PageID = FontPage.ID) or (PageID = AdvPage.ID) or
      ((PageID = EbootPage.ID) and FileExists(EbootPage.Values[0]) and (EbootProblem(EbootPage.Values[0]) = ''));
  if PageID = AdvPage.ID then Result := Result or WizardSilent;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Missing: String;
begin
  { Silent installs skip the dir page, so NextButtonClick never runs for /DIR=: the same rules are checked here
    (before any file is written) and a bad folder stops the install with the reason; nothing is appended silently. }
  Result := InstallDirProblem(ExpandConstant('{app}'));
  if Result <> '' then Exit;
  if not WizardSilent then Exit;
  DumpPage.Values[0] := ResolveDump(DumpPage.Values[0]);
  UpdatePage.Values[0] := ResolveUpdate(UpdatePage.Values[0]);
  DefaultEboot;
  if (EbootPage.Values[0] = '') and (UpdatePage.Values[0] <> '') then
    EbootPage.Values[0] := AddBackslash(UpdatePage.Values[0]) + 'USRDIR\EBOOT.elf';
  if (DumpPage.Values[0] = '') and (UpdatePage.Values[0] = '') then begin
    SilentNoBuild := True;
    Log('silent install: no game folders given (/DUMP= /UPDATE= /EBOOT=) or recorded by an earlier install; ' +
      'installing the files only, the first start of {#AppDirName} asks for them and builds');
    Exit;
  end;
  Missing := '';
  if DumpPage.Values[0] = '' then Missing := '/DUMP= (the disc dump folder or ISO)'
  else if UpdatePage.Values[0] = '' then Missing := '/UPDATE= (the 1.14 update folder)';
  if Missing <> '' then
    Result := 'Silent install stopped: ' + Missing + ' is missing; give /DUMP= and /UPDATE= (and /EBOOT= when the ' +
      'decrypted EBOOT is not the update''s USRDIR\EBOOT.elf), or neither'
  else if DumpProblem(DumpPage.Values[0], Missing) <> '' then
    Result := 'Silent install stopped: ' + DumpPage.Values[0] + ': ' + DumpProblem(DumpPage.Values[0], Missing)
  else if not UpdateOK(UpdatePage.Values[0]) then
    Result := 'Silent install stopped: not the 1.14 update: ' + UpdateProblem(UpdatePage.Values[0]) + ' (PARAM.SFO, ' +
      'USRDIR\EBOOT.BIN, USRDIR\added_data_ps3.psarc.edat and the folders USRDIR\patch_data_ps3_sp and ' +
      'USRDIR\patch_data_ps3_mp with their .pspatch files are needed: copy the whole update folder)'
  else if UpdateIdProblem(UpdatePage.Values[0], DiscIdOf(DumpPage.Values[0])) <> '' then
    Result := 'Silent install stopped: ' + UpdatePage.Values[0] + ': ' +
      UpdateIdProblem(UpdatePage.Values[0], DiscIdOf(DumpPage.Values[0]))
  else if not FileExists(EbootPage.Values[0]) then
    Result := 'Silent install stopped: no decrypted EBOOT at ' + EbootPage.Values[0]
  else if EbootProblem(EbootPage.Values[0]) <> '' then
    Result := 'Silent install stopped: ' + EbootPage.Values[0] + ': ' + EbootProblem(EbootPage.Values[0]);
  if Result <> '' then begin
    { Exit code 7 (Inno: "Preparing to Install" said no); nothing is installed. One line in the log next to setup.exe. }
    SaveStringToFile(InstallLogPath(''), Result + #13#10, True);
    Log(Result);
  end else
    Log('silent install: game folders checked (dump ' + DiscIdOf(DumpPage.Values[0]) + ', update, EBOOT present)');
end;

{ "key=value" field of a PROGRESS/RESULT line }
function StepLabel(Name: String): String;
begin
  { The labels of firstrun.py's step table }
  if Name = 'check' then Result := 'Checking the game files'
  else if Name = 'load' then Result := 'Loading the EBOOT'
  else if Name = 'inventory' then Result := 'Finding SPU programs'
  else if Name = 'ppu-lift' then Result := 'Lifting PPU code'
  else if Name = 'spu-lift' then Result := 'Lifting SPU code'
  else if Name = 'configure' then Result := 'Configuring the build'
  else if Name = 'compile' then Result := 'Compiling'
  else if Name = 'shaders' then Result := 'Preparing shaders (the game runs minimised)'
  else Result := 'Finishing';
end;

function Clock(Secs: Integer): String;
begin
  Result := Format('%d:%.2d:%.2d', [Secs div 3600, (Secs div 60) mod 60, Secs mod 60]);
end;

procedure StopClick(Sender: TObject);
begin
  { firstrun.py --stop-file: it ends the running tool (the whole process tree), leaves no marker for that step and
    writes RESULT step=cancelled; the next start resumes at that step. }
  if MsgBox('Stop the build now?' + #13#10 + #13#10 + 'The steps already done are kept: the next start of ' +
            '{#AppName} resumes where it stopped.', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) <> IDYES then Exit;
  SaveStringToFile(StopFile, 'stop', False);
  Log('build: stop requested by the player');
  StopBtn.Enabled := False;
  StopBtn.Caption := 'Stopping...';
end;

procedure RunBuild;
var
  Page: TOutputProgressWizardPage;
  Py, Script, Status, Params, L, Name, Pct, FontDirArg: String;
  Lines: TArrayOfString;
  RC, Elapsed, P, I: Integer;
  Finished: Boolean;
  Ticks, GoneTicks: Integer;
begin
  Py := ExpandConstant('{app}\toolchain\python\python.exe');
  Script := ExpandConstant('{app}\kz3-setup\release\firstrun.py');
  FontDirArg := BuildFontArg;
  Status := ExpandConstant('{tmp}\firstrun.status');
  StopFile := ExpandConstant('{tmp}\firstrun.stop');
  Params := QArg(Script) + ' --root ' + QArg(ExpandConstant('{app}')) +
    ' --dump ' + QArg(BuildDump) + ' --update ' + QArg(BuildUpdate) +
    ' --eboot ' + QArg(BuildEboot) +
    ' --font-dir ' + QArg(FontDirArg) +
    ' --toolchain ' + QArg(ExpandConstant('{app}\toolchain\llvm-mingw')) +
    ' --log-dir ' + QArg(ExpandConstant('{src}')) + ' --log-name "' + LogName + '"' +
    ' --status-file ' + QArg(Status) + ' --stop-file ' + QArg(StopFile);
  if WizardIsTaskSelected('cleanup') then Params := Params + ' --cleanup yes' else Params := Params + ' --cleanup no';
  if IsAdvanced then begin   { the Advanced page's choices }
    if not FontCopyChk.Checked then Params := Params + ' --font-copy no';
    if ComboValue(FmaCombo) <> '' then Params := Params + ' --spu-fma ' + ComboValue(FmaCombo);
    if ComboValue(MemCombo) <> '' then Params := Params + ' --low-memory ' + ComboValue(MemCombo);
    if ComboValue(WinCombo) <> '' then Params := Params + ' --window-size ' + ComboValue(WinCombo);
    if ComboValue(LangCombo) <> '' then Params := Params + ' --lang ' + ComboValue(LangCombo);
  end;
  Log('firstrun: ' + Py + ' ' + Params);
  Page := CreateOutputProgressPage('Building {#AppName}', 'From your own game files: usually 5 to 30 minutes.');
  { The wizard has no Cancel after the files are copied: our own Stop (UI review 10). Buttons and the note sit
    under the progress bar; SetProgress in the loop below keeps them answering clicks. }
  StopBtn := TNewButton.Create(Page);
  StopBtn.Parent := Page.Surface;
  StopBtn.Left := Page.ProgressBar.Left;
  StopBtn.Top := Page.ProgressBar.Top + Page.ProgressBar.Height + ScaleY(16);
  StopBtn.Width := ScaleX(110);
  StopBtn.Height := ScaleY(24);
  StopBtn.Caption := 'Stop the build';
  StopBtn.OnClick := @StopClick;
  with TNewStaticText.Create(Page) do begin
    Parent := Page.Surface;
    Left := StopBtn.Left + StopBtn.Width + ScaleX(12);
    Top := StopBtn.Top + ScaleY(4);
    AutoSize := False;
    WordWrap := True;
    Width := Page.SurfaceWidth - Left;
    Height := ScaleY(30);
    Caption := 'Stopping keeps the finished steps: the next start of {#AppName} resumes the build.';
  end;
  Page.SetProgress(0, 1000);
  ProgPageID := Page.ID;
  ProgPageName := 'build';
  Log('page: build');
  Page.Show;
  try
    { delete a stale pid file BEFORE starting the build program: after Exec it could remove the one the program just
      wrote, and the exit check would then report a crash at 30 s while the build runs (as the other two loops do) }
    DeleteFile(Status + '.pid');
    if not Exec(Py, Params, ExpandConstant('{app}'), SW_HIDE, ewNoWait, RC) then begin
      Log('build: could not start (' + SysErrorMessage(RC) + ')');
      SuppressibleMsgBox('Could not start the build (' + SysErrorMessage(RC) + ').', mbError, MB_OK, IDOK);
      Exit;
    end;
    Finished := False;
    Ticks := 0;
    GoneTicks := 0;
    { SetProgress processes the window's messages (the Stop button's click, repaints); Sleep alone would not. }
    while not Finished do begin
      Sleep(250);
      Ticks := Ticks + 1;
      Page.SetProgress(Page.ProgressBar.Position, 1000);
      if LoadStringsFromFile(Status, Lines) and (GetArrayLength(Lines) >= 2) then begin
        if Pos('LOG path=', Lines[0]) = 1 then OurLog := Copy(Lines[0], 10, MaxInt);
        L := Lines[1];
        if Pos('RESULT ', L) = 1 then begin
          Finished := True;
          BuildOK := Field(L, 'ok') = '1';
          BuildStopped := Field(L, 'step') = 'cancelled';
          BuildFailStep := Field(L, 'step');
          { firstrun.py writes the RESULT line and its REASON lines in one replace of the file }
          BuildReason := '';
          for I := 2 to GetArrayLength(Lines) - 1 do
            if Pos('REASON ', Lines[I]) = 1 then begin
              if BuildReason <> '' then BuildReason := BuildReason + #13#10;
              BuildReason := BuildReason + Copy(Lines[I], 8, MaxInt);
            end;
        end else if Pos('PROGRESS ', L) = 1 then begin
          Name := Field(L, 'name');
          Elapsed := StrToIntDef(Field(L, 'elapsed'), 0);
          Pct := Field(L, 'pct');
          P := Pos('.', Pct);
          if P > 0 then Pct := Copy(Pct, 1, P - 1);
          if Name = 'compile' then
            Page.SetText(StepLabel(Name) + ' ' + Field(L, 'done') + ' / ' + Field(L, 'total'),
              'Step ' + Field(L, 'step') + ', elapsed ' + Clock(Elapsed))
          else
            Page.SetText(StepLabel(Name), 'Step ' + Field(L, 'step') + ', elapsed ' + Clock(Elapsed));
          Page.SetProgress(StrToIntDef(Pct, 0) * 10, 1000);
        end;
      end;
      { A hard crash of the build program (it writes <status file>.pid at start) must not leave this page waiting: when that
        process has exited, or never started within 30 s, the status file is read one more time (a RESULT written just before
        it exited), then the wait stops with a plain message. }
      if (not Finished) and (HelperGone(Status + '.pid') or ((Ticks > 120) and not FileExists(Status + '.pid'))) then begin
        GoneTicks := GoneTicks + 1;
        if GoneTicks >= 3 then begin
          Finished := True;
          BuildOK := False;
          BuildFailStep := 'internal';
          BuildReason := 'The build program stopped unexpectedly before it reported a result (it may have crashed or been closed). ' +
            'Start {#AppName} to try again from where it stopped; the install log has details.';
          Log('build: the build program ended without a RESULT line');
        end;
      end;
    end;
    StopBtn.Visible := False;
    Log('page: result');      { the same page now shows the first run's result (finished, stopped or failed) }
    if BuildStopped then
      Page.SetText('Build stopped', 'Start {#AppName} to resume it.')
    else if not BuildOK then begin
      Page.SetText('The build did not finish', 'The install log says why.');
      if BuildReason <> '' then Log('build stopped at ' + BuildFailStep + ': ' + BuildReason);
      { Silent: no dialog (it would wait for a click nobody makes); the exit code stays 0, the log says it }
      if WizardSilent then Log('silent install: the build did not finish; the first start of {#AppDirName} resumes it')
      else ShowBuildError;
    end else
      Log('build: finished');
  finally
    Page.Hide;
  end;
end;

{ User-name and path redaction for the merged setup log, the same rules as firstrun.py redactor() (the bundled Python does the
  merge when it is there; this is the fallback and must cover the same forms, one by one): the user's profile folder
  as set, with backslashes, with forward slashes, doubled backslashes (JSON, repr), CMake's mangled form
  (C_/Users/name), and the URL-encoded forms (%5C %2F %3A %20) become %USERPROFILE%; the name in any other
  <drive>:\Users\<name> (same separator forms) becomes <user>. Letter case does not matter. }
function ReplaceNoCase(const S, Find, Rep: String): String;
var
  Rest, LF: String;
  P: Integer;
begin
  Result := '';
  Rest := S;
  LF := Lowercase(Find);
  if Find = '' then begin
    Result := S;
    Exit;
  end;
  while True do begin
    P := Pos(LF, Lowercase(Rest));
    if P = 0 then Break;
    Result := Result + Copy(Rest, 1, P - 1) + Rep;
    Rest := Copy(Rest, P + Length(Find), Length(Rest));
  end;
  Result := Result + Rest;
end;

{ Length of the path separator at S[I]: \, \\, /, %5C or %2F (0 = none) }
function SepLenAt(const S: String; I: Integer): Integer;
var
  T: String;
begin
  Result := 0;
  if I > Length(S) then Exit;
  T := Uppercase(Copy(S, I, 3));
  if (T = '%5C') or (T = '%2F') then Result := 3
  else if (S[I] = '\') and (Copy(S, I, 2) = '\\') then Result := 2
  else if (S[I] = '\') or (S[I] = '/') then Result := 1;
end;

{ True when B ends with <letter><: or _ or %3A><separator>, the letter not part of a longer word }
function DriveBefore(const B: String): Boolean;
var
  K, N: Integer;
  T: String;
  C: Char;
begin
  Result := False;
  N := Length(B);
  if (N >= 3) and ((Uppercase(Copy(B, N - 2, 3)) = '%5C') or (Uppercase(Copy(B, N - 2, 3)) = '%2F')) then K := 3
  else if (N >= 2) and (Copy(B, N - 1, 2) = '\\') then K := 2
  else if (N >= 1) and ((B[N] = '\') or (B[N] = '/')) then K := 1
  else Exit;
  T := Copy(B, 1, N - K);
  N := Length(T);
  if (N >= 3) and (Uppercase(Copy(T, N - 2, 3)) = '%3A') then K := 3
  else if (N >= 1) and ((T[N] = ':') or (T[N] = '_')) then K := 1
  else Exit;
  T := Copy(T, 1, N - K);
  N := Length(T);
  if N < 1 then Exit;
  C := T[N];
  if not (((C >= 'A') and (C <= 'Z')) or ((C >= 'a') and (C <= 'z'))) then Exit;
  if N > 1 then begin
    C := T[N - 1];
    if ((C >= 'A') and (C <= 'Z')) or ((C >= 'a') and (C <= 'z')) or ((C >= '0') and (C <= '9')) or (C = '_') then Exit;
  end;
  Result := True;
end;

{ <drive>:\Users\<name> in any separator form: the name becomes <user> }
function RedactOtherUsers(const S: String): String;
var
  Rest, Before, Mid, After: String;
  P, SepA, I: Integer;
  Done: Boolean;
begin
  Result := '';
  Rest := S;
  while True do begin
    P := Pos('users', Lowercase(Rest));
    if P = 0 then Break;
    Before := Copy(Rest, 1, P - 1);
    Mid := Copy(Rest, P, 5);
    After := Copy(Rest, P + 5, Length(Rest));
    SepA := SepLenAt(After, 1);
    Done := False;
    if (SepA > 0) and DriveBefore(Before) then begin
      I := SepA + 1;
      while (I <= Length(After)) and (After[I] <> '"') and (After[I] <> '''') and (After[I] <> #13) and (After[I] <> #10)
            and (SepLenAt(After, I) = 0) do
        I := I + 1;
      if (I > SepA + 1) and (Copy(After, SepA + 1, 13) <> '%USERPROFILE%') then begin
        Result := Result + Before + Mid + Copy(After, 1, SepA) + '<user>';
        Rest := Copy(After, I, Length(After));
        Done := True;
      end;
    end;
    if not Done then begin
      Result := Result + Before + Mid;
      Rest := After;
    end;
  end;
  Result := Result + Rest;
end;

{ The path rule of every log (tools/release/pathrules.py is the reference; the same cases are in
  test_inno_log_redact.py): the install folder becomes %INSTALL%, %LOCALAPPDATA% and %APPDATA% keep their names (the
  rest of the path stays), and every other absolute path (a drive X:\ or X:/, a UNC path, a Unix path with two or more
  components) becomes <path>\ plus its last component. The game's own virtual paths (/dev_bdvd, /dev_hdd0, /app_home)
  and relative paths stay. }
function IsLetterCh(C: Char): Boolean;
begin
  Result := ((C >= 'A') and (C <= 'Z')) or ((C >= 'a') and (C <= 'z'));
end;

function IsWordCh(C: Char): Boolean;
begin
  Result := IsLetterCh(C) or ((C >= '0') and (C <= '9')) or (C = '_');
end;

{ the folders in the middle of a path stop at a quote, | * ? : a tab or a line end (not at a space) }
function IsPathStop(C: Char): Boolean;
begin
  Result := (C = '"') or (C = #39) or (C = '|') or (C = '*') or (C = '?') or (C = ':') or (C = #9) or (C = #13) or (C = #10);
end;

function IsFinalStop(C: Char): Boolean;
begin
  Result := IsPathStop(C) or (C = ' ') or (C = ',') or (C = ';') or (C = ')');
end;

{ Replace the folder Find (any case) by Rep when the name ends there (C:\KZ3 is not C:\KZ3-old) }
function ReplaceFolder(const S, Find, Rep: String): String;
var
  Rest, LF: String;
  P, E: Integer;
begin
  Result := '';
  Rest := S;
  LF := Lowercase(Find);
  if Length(Find) < 4 then begin
    Result := S;
    Exit;
  end;
  while True do begin
    P := Pos(LF, Lowercase(Rest));
    if P = 0 then Break;
    E := P + Length(Find);
    if (E <= Length(Rest)) and (IsWordCh(Rest[E]) or (Rest[E] = '.') or (Rest[E] = '-')) then
      Result := Result + Copy(Rest, 1, E - 1)
    else
      Result := Result + Copy(Rest, 1, P - 1) + Rep;
    Rest := Copy(Rest, E, Length(Rest));
  end;
  Result := Result + Rest;
end;

function RedactFolder(const S, Folder, Rep: String): String;
var
  H, Back, Fwd, Dbl: String;
begin
  Result := S;
  H := Folder;
  while (Length(H) > 0) and ((H[Length(H)] = '\') or (H[Length(H)] = '/')) do
    H := Copy(H, 1, Length(H) - 1);
  if Length(H) <= 3 then Exit;
  Back := H;
  StringChangeEx(Back, '/', '\', True);
  Fwd := Back;
  StringChangeEx(Fwd, '\', '/', True);
  Dbl := Back;
  StringChangeEx(Dbl, '\', '\\', True);
  Result := ReplaceFolder(Result, Dbl, Rep);
  Result := ReplaceFolder(Result, Back, Rep);
  Result := ReplaceFolder(Result, Fwd, Rep);
end;

{ Length of the path prefix at S[I] (through the first separator of a drive, through the separator after a UNC server,
  the slash of a Unix path) and its Kind: 1 drive, 2 UNC, 3 Unix; 0 = no path starts here }
function PathPrefixAt(const S: String; I: Integer; var Kind: Integer): Integer;
var
  N, J: Integer;
  C: Char;
  Nm: String;
begin
  Result := 0;
  Kind := 0;
  N := Length(S);
  if IsLetterCh(S[I]) then begin
    if (I > 1) and IsWordCh(S[I - 1]) then Exit;
    if (I < N) and (S[I + 1] = ':') and (SepLenAt(S, I + 2) > 0) then begin
      Kind := 1; Result := 2 + SepLenAt(S, I + 2);
    end else if (Uppercase(Copy(S, I + 1, 3)) = '%3A') and (SepLenAt(S, I + 4) > 0) then begin
      Kind := 1; Result := 4 + SepLenAt(S, I + 4);
    end else if (I + 2 <= N) and (S[I + 1] = '_') and (S[I + 2] = '/') then begin
      Kind := 1; Result := 3;
    end;
    Exit;
  end;
  if (S[I] = '\') and (I < N) and (S[I + 1] = '\') then begin
    if I > 1 then begin
      C := S[I - 1];
      if IsWordCh(C) or (C = '\') or (C = '/') or (C = '.') or (C = ':') or (C = '%') or (C = '-') then Exit;
    end;
    J := I + 2;
    while (J <= N) and (SepLenAt(S, J) = 0) and (not IsFinalStop(S[J])) do J := J + 1;
    if (J > I + 2) and (SepLenAt(S, J) > 0) then begin
      Kind := 2; Result := J - I + SepLenAt(S, J);
    end;
    Exit;
  end;
  if S[I] = '/' then begin
    if I > 1 then begin
      C := S[I - 1];
      if not ((C = ' ') or (C = #9) or (C = '"') or (C = #39) or (C = '=') or (C = '(') or (C = '[') or (C = ',') or (C = ';')
              or (C = Chr(123)) or ((C = '/') and (I >= 8) and (Lowercase(Copy(S, I - 7, 7)) = 'file://'))) then Exit;
    end;
    Nm := Lowercase(Copy(S, I + 1, 9));
    if (Copy(Nm, 1, 4) = 'dev_') or (Copy(Nm, 1, 4) = 'app_') or (Copy(Nm, 1, 9) = 'host_root') then Exit;
    Kind := 3; Result := 1;
  end;
end;

function RedactPaths(const S: String): String;
var
  I, N, PL, Kind, K, LastEnd, E: Integer;
begin
  Result := '';
  N := Length(S);
  I := 1;
  while I <= N do begin
    PL := PathPrefixAt(S, I, Kind);
    LastEnd := 0;
    if PL > 0 then begin
      { a drive or UNC path may end right after its prefix; a Unix path needs one more separator }
      if Kind <> 3 then LastEnd := I + PL;
      K := I + PL;
      { the folders in the middle: up to the last separator before a stop (a space before a Unix path also stops) }
      while (K <= N) and (not IsPathStop(S[K])) and (not ((S[K] = ' ') and (K < N) and (S[K + 1] = '/'))) do begin
        if SepLenAt(S, K) > 0 then begin
          K := K + SepLenAt(S, K);
          LastEnd := K;
        end else
          K := K + 1;
      end;
    end;
    if LastEnd > 0 then begin
      E := LastEnd;
      while (E <= N) and (not IsFinalStop(S[E])) and (SepLenAt(S, E) = 0) do E := E + 1;
      Result := Result + '<path>\' + Copy(S, LastEnd, E - LastEnd);
      I := E;
    end else begin
      Result := Result + S[I];
      I := I + 1;
    end;
  end;
end;

function RedactUser(const S, Home: String): String;
var
  H, Back, Fwd, Mangled, Dbl, UrlB, UrlB3, UrlF, UrlF2, UrlF3, UrlF4: String;
begin
  Result := S;
  H := Home;
  while (Length(H) > 0) and ((H[Length(H)] = '\') or (H[Length(H)] = '/')) do
    H := Copy(H, 1, Length(H) - 1);
  if Length(H) > 3 then begin
    Back := H;
    StringChangeEx(Back, '/', '\', True);
    Fwd := Back;
    StringChangeEx(Fwd, '\', '/', True);
    Mangled := Fwd;
    StringChangeEx(Mangled, ':', '_', True);
    StringChangeEx(Mangled, ' ', '_', True);
    Dbl := Back;
    StringChangeEx(Dbl, '\', '\\', True);
    UrlB := Back;
    StringChangeEx(UrlB, '\', '%5C', True);
    StringChangeEx(UrlB, ' ', '%20', True);
    UrlB3 := UrlB;
    StringChangeEx(UrlB3, ':', '%3A', True);
    UrlF := Fwd;
    StringChangeEx(UrlF, ' ', '%20', True);
    UrlF2 := UrlF;
    StringChangeEx(UrlF2, '/', '%2F', True);
    UrlF3 := UrlF;
    StringChangeEx(UrlF3, ':', '%3A', True);
    UrlF4 := UrlF2;
    StringChangeEx(UrlF4, ':', '%3A', True);
    { the longest spelling first, so a shorter one never cuts it }
    Result := ReplaceNoCase(Result, UrlB3, '%USERPROFILE%');
    Result := ReplaceNoCase(Result, UrlB, '%USERPROFILE%');
    Result := ReplaceNoCase(Result, UrlF4, '%USERPROFILE%');
    Result := ReplaceNoCase(Result, UrlF3, '%USERPROFILE%');
    Result := ReplaceNoCase(Result, UrlF2, '%USERPROFILE%');
    Result := ReplaceNoCase(Result, UrlF, '%USERPROFILE%');
    Result := ReplaceNoCase(Result, Dbl, '%USERPROFILE%');
    Result := ReplaceNoCase(Result, Back, '%USERPROFILE%');
    Result := ReplaceNoCase(Result, Fwd, '%USERPROFILE%');
    Result := ReplaceNoCase(Result, Mangled, '%USERPROFILE%');
  end;
  Result := RedactOtherUsers(Result);
end;

{ All the steps, in the order of pathrules.py: install folder, AppData folders, the user's home and other users, then
  every other absolute path }
function RedactLine(const S, Install, Home: String): String;
begin
  Result := RedactFolder(S, Install, '%INSTALL%');
  Result := RedactFolder(Result, GetEnv('LOCALAPPDATA'), '%LOCALAPPDATA%');
  Result := RedactFolder(Result, GetEnv('APPDATA'), '%APPDATA%');
  Result := RedactUser(Result, Home);
  Result := RedactPaths(Result);
end;

procedure MergeInnoLog;
var
  Lines: TArrayOfString;
  I, RC: Integer;
  Home, Py, Lib: String;
begin
  { One file per run: Inno's own log appended to firstrun.py's, user names redacted. The bundled Python does it
    (firstrun.merge_inno_log, the one redactor of every log); it also opens Inno's log while Inno still holds it open
    for writing, which LoadStringsFromFile does not. Without Python the same rules run here. }
  Py := ExpandConstant('{app}\toolchain\python\python.exe');
  Lib := ExpandConstant('{app}\kz3-setup\release');
  if FileExists(Py) and FileExists(Lib + '\firstrun.py') then begin
    if Exec(Py, '-I -c "import sys; sys.path.insert(0, sys.argv[3]); import firstrun; ' +
      'sys.exit(0 if firstrun.merge_inno_log(sys.argv[1], sys.argv[2], None, sys.argv[4]) else 1)" ' +
      QArg(ExpandConstant('{log}')) + ' ' + QArg(InstallLogPath('')) + ' ' + QArg(Lib) + ' ' + QArg(ExpandConstant('{app}')), '', SW_HIDE, ewWaitUntilTerminated, RC)
      and (RC = 0) then Exit;
  end;
  { Inno still has its own log open for writing at ssDone: LoadStringsFromFile fails on it. The Locked variant
    (Inno Setup 6.7.3 Pascal Script: LoadStringsFromLockedFile) reads it with shared access. }
  if not LoadStringsFromLockedFile(ExpandConstant('{log}'), Lines) then begin
    SaveStringToFile(InstallLogPath(''), #13#10 + '# --- Inno Setup log ---' + #13#10 +
      'The Inno Setup log could not be read, so it is not merged here: ' + ExpandConstant('{log}') + #13#10, True);
    Exit;
  end;
  Home := GetEnv('USERPROFILE');
  for I := 0 to GetArrayLength(Lines) - 1 do
    Lines[I] := RedactLine(Lines[I], ExpandConstant('{app}'), Home);
  SaveStringToFile(InstallLogPath(''), #13#10 + '# --- Inno Setup log ---' + #13#10, True);
  SaveStringsToFile(InstallLogPath(''), Lines, True);
end;

{ The folders the wizard resolved, written whether or not Build now is ticked: the launcher first start
  (a build left for later, or one that stopped at a FAIL) checks these first instead of asking again in a console.
  From [Code], not [INI], so the setup log does not carry them. Not written in a silent install without folders. }
procedure WritePaths;
var
  Ini: String;
begin
  if SilentNoBuild then Exit;
  Ini := ExpandConstant('{app}\kz3-install.ini');
  SetIniString('paths', 'dump', BuildDump, Ini);
  SetIniString('paths', 'update', BuildUpdate, Ini);
  SetIniString('paths', 'eboot', BuildEboot, Ini);
  SetIniString('paths', 'font_dir', BuildFontArg, Ini);
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then WritePaths;
  if (CurStep = ssPostInstall) and WizardIsTaskSelected('buildnow') then begin
    if SilentNoBuild then Log('silent install: build skipped (no game folders); the first start of {#AppDirName} builds')
    else RunBuild;
  end;
  if CurStep = ssDone then MergeInnoLog;
end;

procedure AskDeleteSaves(Dir: String);
begin
  if DirExists(Dir) and not UninstallSilent then
    if MsgBox('Delete your {#AppName} saves and settings too?' + #13#10 + Dir + #13#10 + #13#10 +
              'No keeps them for a later install.', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
      DelTree(Dir, True, True, True);
end;

{ Step 9s: the game files copied on the Advanced page (uninsneveruninstall): may be the player's only copy }
procedure AskDeleteGameCopy(Dir: String);
begin
  if DirExists(Dir) and not UninstallSilent then
    if MsgBox('Delete the copy of your game files in the install folder too (about 33 GB)?' + #13#10 +
              Dir + #13#10#13#10 + 'If you deleted the originals, this is your only copy. No keeps it.', mbConfirmation,
              MB_YESNO or MB_DEFBUTTON2) = IDYES then
      DelTree(Dir, True, True, True);
end;

procedure AskDeletePortableSaves(App: String);
begin
  if not DirExists(App + '\gamedata') or UninstallSilent then Exit;
  if MsgBox('Delete your {#AppName} saves and settings too?' + #13#10 + App + '\gamedata' + #13#10 + #13#10 +
            'No keeps them for a later install.', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then begin
    DelTree(App + '\gamedata', True, True, True);
    DeleteFile(App + '\keybinds.ini');
    RemoveDir(App);
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  { Ask before removing saves, default keep (silent uninstall keeps them). A normal install keeps
    saves in APPDATA, a portable one in the install folder (launch.py data_dir: gamedata + keybinds.ini). }
  if CurUninstallStep = usUninstall then begin
    { The junction to the dump: RemoveDirectory on a junction removes the link only, never the target. }
    RemoveDir(ExpandConstant('{app}\vfs\PS3_GAME'));
    Exit;
  end;
  if CurUninstallStep <> usPostUninstall then Exit;
  AskDeleteSaves(ExpandConstant('{userappdata}\{#AppDirName}'));
#if OldDataDirName != ""
  { The data folder's earlier name (launch.py migrate_data moves it on the first start, so it is left only when the
    game was not started since the upgrade, or when both folders held the same file). }
  AskDeleteSaves(ExpandConstant('{userappdata}\{#OldDataDirName}'));
#endif
  { Portable: launch.py's data folder is the install folder itself (gamedata = cellSaveData, keybinds.ini). }
  AskDeletePortableSaves(ExpandConstant('{app}'));
  AskDeleteGameCopy(ExpandConstant('{app}\game'));
end;
