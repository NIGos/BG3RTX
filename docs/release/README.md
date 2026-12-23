# BG3RTX (beta)

BG3RTX is licensed under GPL-3.0-or-later with the NVIDIA SDK exception (user decision 2026-11-04).
See [LICENSE](LICENSE) and [LICENSE-EXCEPTION.md](LICENSE-EXCEPTION.md); third-party terms are in [THIRD_PARTY.md](THIRD_PARTY.md).
Source code: https://github.com/NIGos/BG3RTX. Downloads: the Files tab of the BG3RTX page on Nexus Mods.

BG3RTX adds ray-traced lighting to Baldur's Gate 3: ray-traced sun and local-light shadows, global
illumination, reflections, NVIDIA DLSS Ray Reconstruction and DLSS Frame Generation. It runs as a
Vulkan layer that `BG3RTX.exe` enables for the game process only. Nothing in the game folder, the
registry or your saves is changed.

This is a beta. Expect bugs. Please report them (see "Reporting a bug").

## Requirements

- Windows 10 or 11, 64-bit.
- **NVIDIA GeForce RTX GPU.** BG3RTX is tested only on an RTX 5090. Other RTX cards should work
  but are untested. Ray Reconstruction supports RTX cards.
  Frame generation 2x needs RTX 40 or newer; 3x and 4x need RTX 50. It also needs Windows
  **hardware-accelerated GPU scheduling** on: Settings > System > Display > Graphics, then restart the PC.
  Without it no frames are generated.
  AMD and Intel GPUs are not qualified for this beta.
- An NVIDIA Game Ready driver. The recorded test driver is 621.01. Other versions are untested.
  This is a test reference, not a verified minimum driver version.
- **Baldur's Gate 3 on Steam, Vulkan renderer** (`bin\bg3.exe`, not the DirectX 11 one). Tested with
  game version 4.1.1.7631656 (Patch 8, Hotfix 10). A new game patch can break BG3RTX until it is updated.
  GOG copies should work through **Choose folder…** in the launcher but are untested.
- An install folder whose name the game can read. If Windows shows letters there that are not part of your
  Windows language (for example Cyrillic on an English PC), use a plain folder such as `C:\Games\BG3RTX`.
  Setup and the launcher tell you.
- Disk space for the extracted archive plus a growing shader cache in `%LOCALAPPDATA%\BG3RTX`.
  Long-session cache growth is not yet qualified.

## Install

BG3RTX 0.9.7-beta comes as a Windows installer (`BG3RTX-0.9.7-beta-Setup.exe`) and as this ZIP; both hold the same
files. **Installer:** close the game and run the Setup. It installs for your Windows user only, without
administrator rights, to `%LOCALAPPDATA%\Programs\BG3RTX` and adds a Start menu entry. It is not signed, so
Windows SmartScreen may warn. Update by running the new Setup; uninstall in Windows Settings > Apps > BG3RTX.
Then continue at step 3. **ZIP:**

1. Unzip the archive anywhere (not inside the game folder).
2. Close the game and the BG3RTX settings window. Double-click **Install.cmd**.
   Administrator rights are not needed. It copies BG3RTX to `%LOCALAPPDATA%\Programs\BG3RTX` and adds
   **BG3RTX** to the Start menu. For another folder:
   `powershell -ExecutionPolicy Bypass -File install.ps1 -Destination "D:\Mods\BG3RTX"`.
   You can also skip the installer and run `bin\BG3RTX.exe` straight from the unzipped folder.
3. Start **BG3RTX** (`bin\BG3RTX.exe`). It finds Steam installs by itself; otherwise use
   **Choose folder…** and pick the folder that contains `bin\bg3.exe`.
4. Pick a preset (hover a preset to see what it does and which one is suggested for your GPU),
   then press **Play**. A setting applies the moment you click it; there is no Save button.
5. In the game's Graphics options set the upscaler to **DLSS** (Quality recommended). Ray
   Reconstruction replaces the game's DLSS; it does not run with FSR, XeSS or TAA.

To start through Steam instead: game **Properties > General > Launch options**:
`"<BG3RTX folder>\bin\BG3RTX.exe" %command%`. Steam then starts the game with BG3RTX and your saved
settings, without a window.

**Update:** close the game and settings window. Run the new version's Install.cmd into the same folder.
For a custom folder, repeat the command with the same `-Destination`. Your settings (`bg3rtx_user.ini`)
are kept. Reinstalling is safe. Existing files replaced on the first install are kept in
`.bg3rtx_backup` until uninstall. Do not delete that folder.

**Uninstall:** run **Uninstall.cmd** in the install folder. It removes every BG3RTX file, the Start menu
entry, the shader cache and the settings window's browser data. It restores files backed up before installation
and keeps unrelated files and the hair styles you converted (`hair_grooms`).
Close the game and settings window first. If you set the Steam launch option, clear it by hand.
`powershell -ExecutionPolicy Bypass -File uninstall.ps1 -KeepSettings` keeps your settings (`bg3rtx_user.ini` and `bg3rtx_launcher.ini`).
Neither script changes the game, saves or registry. For a portable copy, remove its extracted folder
and clear any Steam launch option; there is no installed Vulkan layer to unregister.

## Presets

| Preset | Relative cost | What it does |
|---|---|---|
| Low | Lowest | Screen-space GI and contact shadows. No RT scene or Ray Reconstruction. |
| Medium | Higher | Opaque RT scene, RT GI, fast local-light shadows and glossy reflections. |
| High | High | Adds foliage, grates and chains to the RT scene, Full local-light shadows and Standard reflections; opacity micromaps and cutout masks speed up foliage shadows. |
| Ultra | Highest | Two-ray GI, hidden roofs, Full local and interior light shadows with faster light sampling, Rough reflections, water with refraction, Far (6 m) off-screen bounce light, stock hair/scalp shadows and depth of field/bloom smoothing. Rendered frame limit 58 fps. |

High and Ultra also turn on **Low-latency scene** (the lighting no longer waits for the ray-traced scene; saves 0 to
0.5 ms, same image) and **RTX Hair motion stability** (only acts when RTX Hair is on).
Reference measurements come from an RTX 5090, not a GPU support matrix or an FPS guarantee.
Long-session acceptance is still open.
Every control, its choices and restart requirements are in `docs\USER_SETTINGS.md`.
Lighting, Surfaces and Performance contain player controls; Home shows what needs attention and the Preparation
status (shaders, RTX Hair styles); Help & support contains the game folder, compatibility, memory and reporting help. Visible hair is the game's stock hair unless **Lighting > RTX Hair** is on (beta, off in every preset; it turns on and off while you play. Ctrl+Shift+F7 switches it off and back on while you play, after it was turned On in the launcher; it cannot turn it on by itself.)

### VRAM guidance

No VRAM capacity or preset has completed memory qualification. GPU model suggestions do not
measure free driver budget. A recorded port long view used 31.7 GB against a 30.6 GB budget
on a 32 GB card, so even that capacity is not guaranteed safe. There are no qualified 12/16/24 GB
preset recommendations, and RTX 30/40 acceptance remains open. Start with Low and raise settings
cautiously. Lower resolution/preset if stalls, missing geometry or crashes appear, then restart:
allocations from the higher preset may remain. The game, other applications and FG need headroom.

### Included features and measured costs

These scene-specific GPU pass measurements are not additive and do not predict your frame rate.
Stock hair stays visible unless you turn on RTX Hair (beta, off in every preset). Its cost is not measured across scenes yet.
Video memory for ray tracing is sized by what the scene needs; this is always on and has no control.

| Feature | Recorded evidence / cost on the test system |
|---|---|
| RT sun/local shadows, GI, reflections and RR | Core features; no single per-feature cost |
| Include hidden roofs (sun shadows) | About 0.3-1.3 ms more, depending on the scene |
| High/Ultra opacity micromaps and cutout masks | Camp: ray tracing 8.65-8.75 ms instead of 9.37-10.08 ms, same image; falls back to the standard path without hardware or local masks |
| Interior light shadows, respecting the game's shadow flags | About 0.13 ms; brightness unchanged |
| Off-screen bounce light, Far (6 m) | About 3.2-3.7 ms more indirect lighting; slightly darker, more correct shading |
| Stock hair/scalp shadows | About 2.3-6.3 ms more ray tracing and 3.2-8.8 ms more indirect lighting, depending on the scene |
| Water reflections, shadows, refraction and camera correction | Estimated 0.5-0.7 ms in total (final water pass about 0.15 ms); reflections stay on while the camera turns |
| Depth of field and bloom smoothing | About 0.15 ms and about 250 MiB of video memory; subtle, most visible in dialogue |

**Experimental:** Water surface reflections (Fresnel), Strand hair edge resolve and two Frame Generation
pacing tests are off in every preset. Turn on **Show experimental options** on the launcher's Experimental
page to try them; the settings guide says which need a game restart. Options rejected in testing are not
part of this release.

**Compare with the original image:** by default, press **Ctrl+Shift+F9** in game to switch every ray-traced effect off
and on again. DLSS and frame generation stay as they are. **Ctrl+Shift+F10** switches the last
Experimental option you changed off and on, but only options that apply without a restart. **Ctrl+Shift+F8** toggles experimental DLSS 5 Neural Rendering
when it was enabled at game start. DLSS 5 has its own launcher page, runtime picker and status.
It needs your own x64 `nvngx_dlssnr.dll` version 310.8 or 310.9; no DLSS 5 runtime is bundled.
Before Play with Ray Reconstruction On, the launcher restores the game's DLSS upscaler,
backs up `graphicSettings.lsx` as `.lsx.bg3rtx-bak`, and keeps an existing DLSS quality mode.
Set `game_dlss_guard=0` in `bg3rtx_user.ini` to disable this repair.
Change the hotkeys on the launcher's **Hotkeys** page (defaults: Ctrl+Shift+F9 all ray tracing, Ctrl+Shift+F7
RTX Hair off and back on once it is On in the launcher, Ctrl+Shift+F8 DLSS 5). **Clear** disables a key and **Reset to** restores
its default; a key change applies at once.

## Known limits (beta)

- Tested mostly in Act 1 (camp, Grymforge, Adamantine Forge) and a few Act 3 places (Water Queen's
  House, the Blushing Mermaid). Act 2 and most of Act 3 are not systematically tested.
- Long sessions (several hours) are not tested yet. The log is capped (two files of at most 64 MB).
- Frame generation Off/on, geometry and first capture activation need a restart (see settings guide).
- First enabling stock hair/scalp capture compiles shaders. Expect a pause or stutter while compilation finishes.
- The first game start after installing can spend 15 to 50 seconds longer creating hair shader variants, also with
  RTX Hair off. Later starts reuse them from the driver's cache.
- RTX Hair (beta): a hair style that is not converted yet stays as the game's hair; hair on distant characters
  can look softer; a head that comes into view shows the game's hair for a few frames (about 3) first, or about
  0.6 seconds when its style is loaded for the first time. Its cost is not measured across scenes yet.
  "Convert all styles" is optional and needs a `granny2.dll` that you provide: BG3RTX never ships or downloads it.
- VRAM pressure is a particular risk on 12-16 GB cards. Long sessions and level changes can retain memory,
  even on larger cards. See VRAM guidance above.
- The water flicker seen at the port is also present in the game's own water. BG3RTX does not fix it.
- Other overlays (Steam, Discord, EOS, GOG Galaxy) can conflict. If the game crashes at start or frame
  generation does nothing, turn them off for one launch. NVIDIA Smooth Motion is turned off
  automatically while frame generation is on.
- ReShade 6 (its Vulkan layer) works with BG3RTX, frame generation included (tested 2026-11-05: DLSS offered,
  Ray Reconstruction and frame generation 2x running with ReShade loaded). ReShade effects that redo
  ambient occlusion or global illumination duplicate BG3RTX's work; colour and sharpening effects are fine.
- Other graphics mods and HDR are untested together with BG3RTX.
- The DirectX 11 renderer is not supported.

## Reporting a bug

Turn on **Detailed logging** in **Help & support**, restart the game and reproduce the problem before creating a report.

BG3RTX writes `bg3rtx.log` in its install folder (`%LOCALAPPDATA%\Programs\BG3RTX` by default). At the
next game start it becomes `bg3rtx.prev.log`, so only two log files are kept. Long sessions also rotate logs.
Collect a report immediately after the problem, before launching again.

1. Use **Create a report** in the launcher (Home, or Help & support), or run **Diagnostics.cmd** from the
   installed BG3RTX folder. It creates a local report ZIP and prints
   its location and contents. Nothing is uploaded. Open `CONTENTS.txt` and review the ZIP before sharing.
2. Attach the ZIP on the Nexus mod page's Bugs tab. Add your GPU and VRAM size, driver version,
   preset, game version, and any other graphics mods.
3. Describe the steps to reproduce, act and place, expected result and actual result.
   A screenshot or short video helps. Ctrl+Shift+F9 can show whether an effect depends on BG3RTX.

Diagnostics includes logs, settings, version, GPU/OS details and existing crash dumps. It does not
enable crash dumps or include a save by default. Binary dumps can contain personal data.
Diagnostics.cmd asks once whether to include your latest save (default No: press Enter). Answer Y to
add the newest save; or run `Diagnostics.cmd -IncludeSave` to choose one `.lsv` file instead.
The original is opened read-only. Saves and dumps cannot be redacted automatically.

If Diagnostics.cmd is missing or fails, attach these files manually:

1. `bg3rtx.log` and `bg3rtx.prev.log`, `bg3rtx_user.ini` (your settings) and `VERSION.txt` from the install folder.
2. Your GPU, driver version, and the preset or settings you changed.
3. Where it happens (act, place, time of day) and what you see. A screenshot with Ctrl+Shift+F9 off and
   on helps a lot.
4. For a frame generation or DLSS problem, also the `sl_logs` folder.

Never send a save unless you are asked for one. The diagnostic tool below copies only a save you
explicitly select. It uploads nothing.

### Diagnostic package

Double-click **Diagnostics.cmd** in the BG3RTX install folder (Windows PowerShell 5.1 is included
with Windows). It creates one timestamped `BG3RTX-diagnostics-*.zip` in that folder and prints its
contents and size. No save is included by default. It first asks "Include my latest save (helps
reproduce the problem; contains your character and progress)?"; answer Y to add the newest save of
`%LOCALAPPDATA%\Larian Studios\Baldur's Gate 3\PlayerProfiles\<profile>\Savegames\Story` (by last write)
and its `.webp` thumbnail under `saves/<save folder>/`, up to 200 MB (a bigger save is left out and named
in `CONTENTS.txt`). `-IncludeLatestSave` does the same without the question. To choose one optional save in a file dialog,
run `Diagnostics.cmd -IncludeSave`; cancel or answer No to keep it out. The dialog shows the save's
size and defaults to No at confirmation. Close the game first: save collection refuses while
`bg3.exe` or `bg3_dx11.exe` runs. The selected original is opened read-only and never changed.

The zip contains install-root `bg3rtx.log` and rotated/tagged logs, `bg3rtx.ini`, `bg3rtx_user.ini`,
`VERSION.txt`, the logs' `[cfg] knobs`/`keys` and device lines, OS version and a light GPU/driver
query (`Win32_VideoController`). Existing `.dmp` files in `captures\crash` and `.nv-gpudmp` files in
`captures\aftermath` are included if present. Crash dumps remain off for players; this tool never
enables them. Missing files are listed in `CONTENTS.txt`. It lists save folders only when you ask for the latest save, and does not include
other capture files, shader caches, or `sl_logs`.

Text is redacted for Windows user names in profile paths and obvious credentials (tokens, API keys,
passwords and bearer headers). Binary dumps and a selected save are copied unchanged and **can contain
personal data that cannot be redacted**. Review the package before sharing it on the Bugs tab; no files
are uploaded automatically. Other personal text may remain. For scripted use, the same tool accepts
`powershell -NoProfile -ExecutionPolicy Bypass -File diagnostics.ps1 -InstallDir "D:\Mods\BG3RTX"`
and an explicitly selected `-SavePath "D:\Chosen\save.lsv"` instead of the dialog.

## Licences and credits

BG3RTX ships NVIDIA DLSS, DLSS Frame Generation, Reflex and Streamline, and Microsoft's DirectX Shader
Compiler. Their licences are in `THIRD_PARTY.md` and `licences\`; bundled fonts carry their OFL in `bin\ui\fonts\`. NVIDIA, GeForce RTX and DLSS are
trademarks of NVIDIA Corporation. BG3RTX is not made, endorsed or supported by NVIDIA or Larian Studios.
