# Advanced Window Capture

> English | [简体中文](README.zh_CN.md)

**Let OBS capture the windows it can see but can't grab.**

An independent plugin for OBS Studio. It does not modify OBS itself, nor the game or
the target application. Once installed, OBS gains an extra source type called
"Advanced Window Capture", used almost exactly like the built-in "Window Capture".

> ⚠️ **Most of this project's code was written by AI, and the repository commits and review were also done by AI. No guarantee is made regarding code quality or compatibility.**
> Please read [About AI development](#about-ai-development-please-read) at the end before use.

---

## What problem does this solve?

Many games render parts of their UI as **separate windows** — for example an embedded
web view showing announcements, events, or a login page. Those windows share one trait:
they are flagged as **tool windows** (`WS_EX_TOOLWINDOW`).

OBS's built-in "Window Capture" **skips them entirely** when enumerating windows, so they
never appear in the dropdown and typing their name manually does not match either. No
setting can work around it — the filter is hard-coded in OBS.

This plugin turns that single rule into **a toggle** (on by default), keeping everything
else identical to the built-in behaviour. Such windows can then be captured, cropped,
scaled and composited like any normal window, and used in a live stream.

The built-in "Window Capture" is **completely unaffected**: it is still there, its
behaviour is unchanged, and you can switch between the two sources at any time.

## Origin and scope

It started as a fix for one concrete problem while streaming **Arknights: Endfield**:
the in-game web UI window (`UIPlatform`) could not be captured by OBS, so announcements,
web events and the login page never made it into the stream.
It should theoretically work with Arknights as well (?)

That said, this is not a patch for one specific game. **Any** window satisfying the
following can be captured with it:

- It is a separate top-level window (has its own HWND)
- It is flagged as a tool window, or has an owner (e.g. attached to a game's main window)
- It can be displayed normally by Windows

In other words: if the built-in capture "can't see" it while similar normal windows
"can be seen", this plugin will most likely work.

## Features

| Feature | Description |
|---|---|
| Tool window capture | The core feature — something the built-in capture cannot do |
| Three capture methods | Auto / WGC (Windows Graphics Capture) / BitBlt; Auto prefers WGC |
| Three matching fields | Process name, window class, window title; supports `*` and `?` wildcards |
| Automatic re-location | Finds the new window after it is closed and reopened, or after a game restart — no manual edits |
| Audio capture | Optional; captures the audio of the process owning the window (not blocked by the tool-window filter) |
| Diagnostics | The properties panel shows which method is in use and where it failed |
| Bilingual UI | Follows the OBS language setting |

It also provides the usual options of the built-in capture: show cursor, capture client
area only, force SDR, and compatibility mode.

## Requirements

- Windows 10 version 2004 or later (Windows 11 recommended) — process loopback audio requires this
- OBS Studio **33.0.1** (all development and verification was done on this version; earlier versions untested)
- 64-bit OBS

## Installation

Download `awc-window-capture-<version>-win64.zip` from
[Releases](https://github.com/Arcane8369/advanced-window-capture/releases), extract it, and place the whole
`awc-window-capture` folder into `C:\ProgramData\obs-studio\plugins\`, then restart OBS:

```
C:\ProgramData\obs-studio\plugins\awc-window-capture\
├── bin\64bit\awc-window-capture.dll
└── data\locale\{en-US,zh-CN}.ini
```

`bin\64bit\` is the classic layout used by official OBS plugin packages: the loader looks there first, so older
OBS versions work too. Putting the DLL straight into the bundle root is the newer, less compatible variant.
**The OBS installation folder is left untouched.**

> Portable OBS: `<OBS root>\plugins\awc-window-capture\`, same layout.
>
> Note: do **not** put it in the legacy `obs-plugins\64bit\` directory — that is the global layout used up to
> OBS 26, it is not interchangeable with this bundle, and having both will load the plugin twice.

## Usage

1. OBS → Sources → `+` → choose **"Advanced Window Capture"**
2. Pick the target window from the "Window" dropdown
3. If it is not listed, you can type the process name / class / title manually
4. Leaving any of the three fields **empty means "no restriction"**; filling just one is fine

### Recommended settings for Endfield's UIPlatform

| Field | Value |
|---|---|
| Window title | `UIPlatform` |
| Window class | `Qt5158QWindowToolSaveBits` |
| Process name | **leave empty** |

The process name is intentionally left empty: the game has **two** windows titled
`UIPlatform`, created by `PlatformProcess.exe` (the in-game web view) and `Endfield.exe`
(account login) respectively. Only an empty process name matches both; hard-coding it
will match just one of them.

## FAQ

**Q: I added the source but it's black / shows nothing.**
Check the "Capture status" line at the bottom of the properties panel. It reports whether
WGC or BitBlt is in use, whether a window was located, and why it failed. The OBS log also
contains lines prefixed with `[awc]`.

**Q: My window does not appear in the dropdown.**
1. Make sure the window is actually **visible** (not hidden)
2. Make sure "Allow tool windows" is checked (it is by default)
3. Windows that are child windows of another window are not supported yet

**Q: I enabled "Capture audio" but hear nothing.**
First confirm the target program is actually producing sound. The plugin captures per
**process**; if that process outputs no audio, you get silence — that is expected, not a bug.
The log prints the accumulated frame count and peak level every 5 seconds so you can tell.

**Q: Will this break my existing Window Capture?**
No. They are two independent sources, and the built-in one is untouched.

**Q: Is it safe? Does it need a driver or inject into the game?**
No. The plugin only uses public Windows window-enumeration and graphics-capture APIs
(WGC / GDI). It does not inject into processes, read or write game memory, hook rendering,
or modify any window properties.

## Known limitations

- Not supported yet: hidden windows, minimised windows, child windows (`WS_CHILD`), DWM-cloaked windows
- BitBlt is a fallback: it copies the window's GDI surface, so anything covering the window
  will be captured instead
- Audio is captured per **process**; Windows provides no way to take only one window's sound

## Uninstallation

Delete the whole `C:\ProgramData\obs-studio\plugins\awc-window-capture` folder.

**No registry entries, no services, no drivers, no leftovers.**

---

# For developers

## How it works

The built-in capture hard-codes three filters in `check_window_valid()` in
`libobs/util/windows/window-helpers.c`:

```c
if (ex_styles & WS_EX_TOOLWINDOW)  return false;   /* line 304 */
if (styles & WS_CHILD)             return false;
if (!IsWindowVisible(window) || ...) return false;
```

This plugin makes the first one configurable and keeps the rest identical.

Measured properties of the target window (Endfield `UIPlatform`):

| Property | Value |
|---|---|
| Process name | `PlatformProcess.exe` (✅ stable) |
| Window class | `Qt5158QWindowToolSaveBits` (✅ stable) |
| Window title | `UIPlatform` (✅ stable) |
| ExStyle | `0x00080080` (includes `WS_EX_TOOLWINDOW`) |
| Owner | `Endfield.exe`'s `UnityWndClass` (**cross-process owner**) |
| PID / HWND | ⚠️ changes on every run, **never used for matching** |

## Design notes

**1. WGC is reused through dynamic loading, not reimplemented**

The plugin resolves 10 functions from OBS's own `libobs-winrt.dll` via `os_dlopen` +
`os_dlsym` (exactly what OBS's `window-capture.c` does). No C++/WinRT dependency, no copied
WGC code. The ABI was verified with `tools/check-abi.ps1`: all parameters are scalars or
opaque pointers, no structs passed by value, single x64 calling convention.

WinRT initialisation and the capture thread are owned by libobs core
(`libobs/obs-video.c:1023-1027`); the plugin **must not** call them again.

**2. Three capture modes**

| Mode | Behaviour |
|---|---|
| AUTO | Try WGC first, fall back to BitBlt if initialisation fails |
| WGC | WGC only; report an explicit error, no switching |
| BitBlt | BitBlt only; report an explicit error |

**It never falls back to monitor capture.** The fallback happens only on initialisation
failure, never on "a black frame arrived" — a black frame may simply be a black window.

**3. WGC is change-driven**

A static window may not deliver new frames for a long time (measured: 1 frame in 5 seconds
on an announcement page). Therefore "no new frame" must **not** be treated as a capture
failure; use `winrt_capture_active()` to judge session validity and keep the last frame.

## Building

| Dependency | Version |
|---|---|
| Visual Studio | 2022/2026 (MSVC v143+), with the "Desktop development with C++" workload |
| Windows SDK | 10.0.26100.0 or later |
| CMake | ≥ 3.28 |
| OBS Studio | 33.0.1 x64 (provides `obs.dll` / `libobs-winrt.dll`) |
| OBS source | tag `33.0.1`, placed at `_deps/obs-studio-33.0.1` |

```bash
# Fetch the OBS source (headers only; no full build required)
git clone --depth 1 --branch 33.0.1 https://github.com/obsproject/obs-studio.git _deps/obs-studio-33.0.1
```

```powershell
# One-shot build
powershell -NoProfile -ExecutionPolicy Bypass -File tools/build.ps1

# Or manually
cmake --preset release
cmake --build --preset release

# Install into the system plugin directory
cmake --install build/release --config Release --prefix "C:/ProgramData"
```

Output: `build/release/Release/awc-window-capture.dll`.
OBS paths can be set in `CMakePresets.json`, or overridden with
`-DOBS_INSTALL_DIR=` / `-DOBS_SOURCE_DIR=`.

To produce a distributable archive:

```powershell
powershell -ExecutionPolicy Bypass -File tools/package-release.ps1 -Version 0.1.0-unstable.1
```

The zip lands in `release/` and unpacks to the `bin\64bit` + `data\locale` layout shown above.

## Repository layout

```
src/                 Plugin sources (enumeration / matching / WGC / BitBlt / audio / source)
include/obsconfig.h  Hand-written OBS config header (bypasses OBS's configure step)
cmake/FindOBS.cmake  Locates OBS and generates obs.lib from the obs.dll export table
tests/               Standalone test programs (run without OBS)
tools/               Build, ABI check and window-probing scripts
docs/                Research notes and per-feature verification records
data/locale/         Chinese and English locale files
```

## Pitfalls encountered

| Symptom | Cause | Fix |
|---|---|---|
| CMake cannot identify the C compiler although `cl.exe` exists | Both `HTTP_PROXY` and `http_proxy` are set; MSBuild collides on the key when building the child environment (MSB6001) | Remove the lowercase copy; `tools/build.ps1` does this automatically |
| A flood of bogus "undeclared identifier" errors | Sources contain Chinese comments; MSVC decodes UTF-8 as GBK, and some bytes swallow the line ending | Compile with `/utf-8` (already set in CMakeLists) |
| PowerShell scripts fail with an unexpected `}` | PowerShell 5.1 reads `.ps1` as ANSI; UTF-8 Chinese turns into mojibake and breaks quoting | Store every `.ps1` as **UTF-8 with BOM** |
| `wprintf` writes mojibake to a file | The CRT converts using the current code page | `_setmode(_fileno(stdout), _O_U8TEXT)` |
| LNK1107: cannot read obs.dll | The DLL was passed to the linker as a library | Use an `INTERFACE IMPORTED` target pointing at a generated `obs.lib` |
| `gs_texture_create` returns NULL | Passed a pointer-to-NULL; the D3D11 backend then runs `InitSRD` and calls `CreateTexture2D` with `pSysMem = NULL` | Pass a bare `NULL`, as the original `dc-capture.c` does |
| The built-in capture's BitBlt produces no image on this machine | The default path uses `gs_texture_create_gdi` + `IDXGISurface1::GetDC`, which does not work here | This plugin uses "plain texture + `gs_texture_set_image`" (the equivalent of the compatibility path), which does work |

## Project status

| Stage | Content | Status |
|---|---|---|
| 0 | Source research, design | ✅ |
| 1 | Standalone WGC feasibility test | ✅ |
| 2 | Project scaffolding | ✅ |
| 3 | Window enumeration + matching + WGC capture | ✅ renders inside OBS |
| 4 | BitBlt backend + AUTO fallback | ✅ verified on real hardware |
| 5 | Audio capture (process loopback) | ✅ |
| 6 | Tie-breaking (two `UIPlatform` windows) | ✅ |
| 7 | Packaging and distribution | ✅ |

The current build works as a normal capture source; long-run stability has not been
stress-tested yet.

## Documentation

All verification records live in `docs/`, each backed by measured data rather than guesses:

| File | Content |
|---|---|
| `docs/phase1-research.md` | OBS 33.0.1 source research: filters, reusable interfaces |
| `docs/architecture.md` | Architecture, module breakdown, risk list |
| `docs/wgc-test-report.md` | WGC feasibility test (HRESULT, frame size, non-black pixel ratio) |
| `docs/obs-integration-test.md` | In-OBS integration test: load, locate, frames flowing |
| `docs/audio-test.md` | Audio capture implementation and measurements |
| `docs/bitblt-test.md` | BitBlt backend verification and defects found |
| `docs/enum-match-test.md` | Enumeration differences, matching, tie-break measurements |

## About AI development (please read)

**Most of this project's code was generated by AI; repository commits and review were
also handled by AI, without line-by-line human code review.**
Human involvement consisted mainly of stating requirements, choosing direction, and
verifying results on real hardware.

***

### No guarantees

This project makes **no guarantee** about any of the following:

- **Code quality** — no professional audit; design flaws, resource leaks or race
  conditions may exist
- **Compatibility** — verified only on the single environment combination listed above;
  other OBS versions, Windows versions, GPU/driver combinations, multi-monitor and
  multi-DPI setups are **untested** and may simply not work
- **Stability** — no long-run stress test; behaviour during a multi-hour stream is unknown
- **Security** — the design does not inject, read game memory or modify window properties,
  but that claim comes from reading the code and has not been independently assessed
- **Suitability** — no guarantee that it can capture a specific window you want, or that
  the result matches your expectations

**You use this project at your own risk.** For commercial streams or anything that must
not be interrupted, test thoroughly in advance and keep a fallback plan (for example
monitor capture with cropping).

### What you can trust

By contrast, the records in `docs/` **were actually executed**: each conclusion is backed
by raw data such as logs, HRESULTs, frame sizes, non-black pixel ratios and screenshots,
which you can check yourself or reproduce using the commands in the documents. That part
is not "AI speculation" — it is "proposed by AI, then measured on real hardware".

Note, however, that only **the paths actually exercised** are covered; anything not covered
carries no guarantee.

## License and copyright

**GPL-2.0** (see `LICENSE`).

**2026 © Arcane.** This project is open source under the GPL-2.0 license.

GPL-2.0 was chosen because the BitBlt backend's approach derives from obs-studio's
`plugins/win-capture/dc-capture.c`. Although independently rewritten, it is a derivative
of that project, which itself is distributed under GPL-2.0.

Reuse summary:

| Source | Purpose | How |
|---|---|---|
| `libobs-winrt/winrt-capture.h` | WGC interface declarations | Loaded at runtime, no code copied |
| `plugins/win-capture/dc-capture.c` | BitBlt capture approach | Independently rewritten, no code copied |
| `plugins/win-capture/window-capture.c` | Source lifecycle structure | Rewritten by reference, independent logic |
| `libobs/util/windows/window-helpers.h` | Window information retrieval | Calls exported `obs.dll` functions |
