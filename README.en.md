<div align="center">

# SpineAE

**Native C++ Spine Animation Renderer & Dockable Console Plugin for Adobe After Effects**

[![Platform](https://img.shields.io/badge/Platform-Windows%20x64-0078D6?logo=windows&logoColor=white)](#requirements)
[![macOS build](https://github.com/TelosmaYLX/SpineAE/actions/workflows/macos.yml/badge.svg?branch=main&event=push)](https://github.com/TelosmaYLX/SpineAE/actions/workflows/macos.yml?query=branch%3Amain)
[![Spine](https://img.shields.io/badge/Spine-3.5%20--%205.0-FF6F00)](#supported-spine-versions)
[![Renderer](https://img.shields.io/badge/Renderer-CPU%20%2B%20CUDA%20%2B%20OpenCL%20%2B%20Metal-3572A5)](#key-features)
[![License](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

[简体中文](README.md) | **English**

[Key Features](#key-features) · [Installation & Quick Start](#installation--quick-start) · [User Guide](docs/USER_GUIDE.en.md) · [Building from Source](#building-from-source) · [Project Structure](#project-structure)

</div>

---

**SpineAE** is a native Adobe After Effects plugin that bundles an **AEIO footage importer**, a **GPU/CPU rendering effect**, and a **native dockable console panel**. It statically links the official Spine runtimes across nine version lines (**3.5 through 5.0**), detects the skeleton version automatically from file headers, and supports mixing different Spine versions (`.json`, `.skel`, `.bytes`) within the same composition.

---

> The Windows x64 release ships as `SpineAE.aex`. The [macOS port](#macos) supports Metal and multi-threaded CPU rendering. Validation in After Effects 2027 on a Mac is pending.

## Key Features

- **Nine Spine Runtimes**: Native support for Spine **3.5, 3.6, 3.7, 3.8, 4.0, 4.1, 4.2, 4.3, and 5.0**. Automatically detects JSON and binary skeletons by content and routes them to isolated static adapters. The Windows version ships as a single `SpineAE.aex` with no runtime DLL extraction.
- **6-Track Animation Sequencer**: Main track + 5 overlay tracks, overwrite/additive blending, automatic overlap & manual transitions, auto-snapping & main-track gap snapping, cycle-stepped trimming, per-clip speed / trim-in / fade-out / flip, floating wide timeline window, and full integration with After Effects Undo/Redo.
- **Viewport Gizmos & Rig Controllers**: Renders bones, labels, clipping polygons, paths, and point attachments directly in the AE Composition Viewer (zero extra layers, excluded from final render). Supports viewport picking, world/local bone transform handles with live preview, AE Null controllers for bones & IK, sliders, path & transform constraints, and AE Mask-driven Spine path constraints.
- **Baking & Keyframe Reduction**: Bake bones and point attachments to standard AE Nulls (with 3D and arbitrary parent-chain coordinate conversion), or bake path/clipping attachments to AE Shape Layers or Masks. Supports AE Work Area scoping and automatic redundant keyframe reduction.
- **Draw-Order Layer Splitting & Slot Texture Replacement**: Dynamically split characters by draw depth or extract non-adjacent slots into fixed layers. Replace textures on up to 8 slots per master layer using **Inherit Mesh**, **Free**, or **Adaptive Mesh** modes with independent keyframeable transforms.
- **Physics Simulation & Layer Motion Inertia**: Full Spine 4.2+ physics support, continuous physics across hard cuts, AE layer/parent/expression motion inertia, keyframeable additive wind & gravity, and warm-up by cycle count.
- **High-Fidelity Rendering & Color Management**: Unified rasterization across multi-threaded CPU, CUDA, OpenCL and Metal backends, 8/16/32-bit float support, Multi-Frame Rendering (MFR), per-region trilinear mipmaps, ICC & OpenColorIO (OCIO) working spaces, Spine 5.0 blend modes & nested combine groups, and loop frame caching.
- **Production & Render Farm Ready**: Native AE **Collect Files** integration, project-wide asset audit & batch relink, lossless reload/replace with interactive conflict mapping, event markers & audio layer arrangement, and headless `aerender` support.
- **Bilingual UI & DPI Scaling**: Switch between English and Simplified Chinese with 80%–150% UI scaling.

---

## Supported Spine Versions

**Experimental project import** reads saved `.spine` files directly. No installed editor or prior export is required. AE links to the original project and prefers loose images. If an absolute image folder path no longer exists, the plugin looks for a folder of the same name beside the project. If it finds no loose images, it uses an atlas only when exactly one matches all required regions and its texture pages are available.

For a multi-skeleton project, choose one skeleton or select **Import all** to create a layer for each. Layers follow skeleton names across changes in project order. After a save, SpineAE checks the file when AE next requests the asset. Click **Reload** to update a cached frame immediately.

Tests compare single and multi-skeleton projects on each release line from 3.3 through 4.3 with official exports. The 3.5 samples cover events only. Coverage is incomplete across patch releases, and 5.0 testing covers only exported data. The table below covers exported data only.

| Version Line | Official Runtime | Format Support |
| --- | --- | --- |
| `3.5`, `3.6` | `spine-c` | JSON / `.skel` / `.bytes` (including additive bone & mesh blending) |
| `3.7`, `3.8`, `4.0`, `4.1` | `spine-cpp` | JSON / `.skel` / `.bytes` |
| `4.2` | `spine-cpp` | JSON / `.skel` / `.bytes` (including physics constraints, wind & gravity) |
| `4.3`, `5.0` (Beta) | `spine-cpp` | JSON / `.skel` / `.bytes` (including sliders, 5.0 blend modes & groups) |

---

## Requirements

See [macOS](#macos) for Mac setup. The following requirements apply to the Windows release.

- **OS**: Windows 10 / 11 (x64)
- **Host**: Adobe After Effects (Windows x64; developed and verified against AE 2027 with frozen-suite backwards compatibility)
- **GPU acceleration is optional.** SpineAE follows the [Mercury setting](https://helpx.adobe.com/after-effects/desktop/get-started/technical-requirements/basics-gpu-after-effects.html) under Project Settings → Video Rendering and Effects. Select CUDA on NVIDIA or OpenCL on compatible AMD and Intel GPUs. Software Only and failed device setup use the multi-threaded CPU renderer.

---

## Installation & Quick Start

### Installing the Plugin

Download the Windows plug-in from [Releases](https://github.com/TelosmaYLX/SpineAE/releases). See [macOS](#macos) for Mac development builds.

**Using the installer**

1. Double-click `SpineAE-Setup.exe` and grant administrator access if Windows asks.
2. Check the AE versions you want or click **Select all**. To add a missing version, click **Locate AE** and select its `AfterFX.exe`.
3. Verify the paths and click **Install**. The installer overwrites the plug-in in every selected folder, even if the file is identical. On the success screen, click **Open install folder** to view the files or **Close** to exit.

**Manual installation**

Download `SpineAE.aex` or [build it from source](#building-from-source), then copy it to `Support Files\Plug-ins\` inside the target AE installation folder.

After either installation method, save your work and restart AE if it was open.

### Getting Started in 3 Steps

1. **Import a Skeleton**: Open a composition and choose **File → Import → Import Spine Animation**, or drag `.json`, `.skel`, `.bytes`, or `.spine` files directly from Explorer onto the SpineAE console.
2. **Adjust Effect Controls**: Select the Spine master layer and press `F3` to replace files, switch animations, adjust transforms & physics, or enable viewport guides under **View**.
3. **Open the Console Panel**: Click **Open Console** in Effect Controls or choose **Window → SpineAE** to arrange the 6-track timeline, bind controllers, bake nulls, combine skins, manage event markers/audio, split layers, or replace slot textures.

> [!TIP]
> Use the gear menu in the top-right corner of the console to switch between **English / 简体中文** (takes effect after restarting AE), adjust UI scaling (80%–150%), or inspect/collect Spine assets across the entire project.

### Documentation Index

Detailed workflows, shortcuts, and behavior specs live in the **[Full User Guide (docs/USER_GUIDE.en.md)](docs/USER_GUIDE.en.md)**:

| Section | Topics Covered |
| --- | --- |
| [Viewport Guides & Picking](docs/USER_GUIDE.en.md#viewport-guides) | Bone, label, clipping, path & point gizmos, box select, overlap cycling |
| [Console & Bone Controls](docs/USER_GUIDE.en.md#console) | Layer lock, world/local bone gizmos, null controllers, baking & keyframe reduction |
| [Constraints & Mask Paths](docs/USER_GUIDE.en.md#constraints) | IK, slider, path & transform constraints, AE Mask-driven Spine paths |
| [6-Track Timeline](docs/USER_GUIDE.en.md#6-track-timeline) | Floating timeline, snapping, cycle counts, clip speed/trim/fade/flip, blend modes |
| [Draw-Order Splits & Textures](docs/USER_GUIDE.en.md#draw-order-layer-splitting) | Depth splits, fixed-slot extraction, Inherit/Free/Adaptive texture replacement |
| [Physics, Color & Caching](docs/USER_GUIDE.en.md#physics-simulation--warmup) | Continuous physics, layer motion inertia, mipmaps, ICC/OCIO, frame cache reuse |
| [Asset Updates & Collect Files](docs/USER_GUIDE.en.md#updating-assets-from-spine) | Conflict resolution, event markers & audio cues, AE native Collect Files |

---

## Render Nodes

Render nodes need `SpineAE.aex` in `Support Files\Plug-ins\`. SpineAE reads `.spine` projects on render nodes without the editor. Run `aerender.exe` directly or pass paths via [tools/SpineRender.ps1](tools/SpineRender.ps1):

```powershell
.\tools\SpineRender.ps1 -Project 'C:\Projects\main.aep' -Renderer 'C:\Program Files\Adobe\Adobe After Effects\Support Files\aerender.exe' -comp Main
```

---

## Building from Source

This repository does not vendor proprietary SDKs or upstream Spine runtime sources. After forking or cloning, follow these steps to build and run the full test suite locally.

### macOS

The default deployment target is macOS 14. Sign in to GitHub, open a successful [macOS build on main](https://github.com/TelosmaYLX/SpineAE/actions/workflows/macos.yml?query=branch%3Amain) and download the ZIP under **Artifacts**. Match the AE process architecture. Choose `arm64` for native Apple Silicon or `x86_64` for Intel. Artifacts are available for 14 days.

Quit AE, extract the ZIP, copy the entire `SpineAE` folder into the After Effects `Plug-ins/` folder and restart AE. Replace the old folder when updating. Development builds are signed ad hoc and have not been notarized by Apple.

Windows exports all three entry points from one `SpineAE.aex`. On macOS, `SpineAEConsole.plugin` registers the panel and importer at startup as an AEGP. `SpineAE.plugin` provides the main and split-layer effects. Keep both bundles together so they can load the same core library.

Choose Mercury GPU Acceleration (Metal) under Project Settings → Video Rendering and Effects to enable Metal for both the main and split-layer effects. Software Only and failed device setup use the multi-threaded CPU renderer.

To build from source, follow these steps in a graphical Mac login session.

1. Install Xcode with `Rez`, Git, Python 3.10 or later, CMake 3.23 or later, and Ninja. If Xcode 26 lacks the [Metal compiler](https://developer.apple.com/documentation/xcode/downloading-and-installing-additional-xcode-components), run `xcodebuild -downloadComponent MetalToolchain`.
2. Download the Mac SDK from [Adobe Developer](https://developer.adobe.com/after-effects/). Place the extracted `AfterEffectsSDK` directory at `docs/AfterEffectsSDK_27.0_mac/` with `Examples/Headers/AE_Effect.h` directly below it. Alternatively, set `AE_SDK` to the SDK root or its `Examples` directory. Keep the SDK out of Git.
3. Run `./build.sh` from the repository root. It fetches missing runtime snapshots and samples, builds the dependencies and plug-ins, signs locally and runs CTest. Tests cover loading both bundles, PiPL and signature verification, the AppKit panel in both languages, the nine runtime lines and image decoding. For incremental builds, run `cmake --build build-mac --target SpineAE`.
4. Copy the entire `dist/SpineAE/` folder into the target After Effects `Plug-ins/` folder and restart AE. Run `./tools/package_mac.sh` to create a native ZIP under `dist/v<version>/` with installation instructions and a combined `LICENSE.txt`.
5. In a new empty project, run the [macOS host check](tests/host/macos.jsx) to test binary footage imports and effect registration. Open Window → SpineAE and import a rig with a non-ASCII path. Check docking, bone picking, clip dragging, undo and redo, split layers, playback and project reopening. Use trackpad zoom and the context or More menus for timeline edits.

Metal is enabled by default. Use `./build.sh -DSAE_METAL=OFF` for a CPU-only build or `./build.sh -DSAE_METAL=ON` to re-enable Metal. CMake remembers the setting.

#### Testing macOS distribution packages

On a Mac with a Metal device, run `ctest --test-dir build-mac -R '^metal$' -V` to compare GPU and CPU output and test caching, cross-queue synchronization and memory pressure. Local builds skip this test without a device. In AE 2027, switch the same project between Metal and Software Only. Compare previews and exports with split layers, replacement layers and blend groups at 8, 16 and 32 bpc.

Distribution builds verify a CPU-only plug-in first and then enable Metal in the same build tree. Both passes test loading, signatures and the full PiPL effect flags. Release builds strip private symbols from the shared core before signing. CI requires the sample comparisons to run on a Metal device before packaging. The extracted ZIP goes through the same bundle checks, including a byte-for-byte comparison with the compiled shader library.

The [GitHub Actions workflow](.github/workflows/macos.yml) runs natively on both Apple Silicon and Intel.

- Pull requests targeting `main` run `./build.sh -DSAE_BUILD_AE=OFF -DSAE_METAL=ON` to test the core libraries and Metal without the private SDK. Manual runs on other branches or tags use the same checks.
- Each push or merge to `main` runs `./build.sh` and `./tools/package_mac.sh`. Each runner extracts the ZIP and loads the effect before the console to verify that either bundle can locate the core library. Only verified ZIPs are uploaded. To rebuild, select `main` under **Actions → macOS plug-ins → Run workflow**.
- If a runner times out in the queue, rerun just the failed job. CI uses mock AE suites. Verify previews and exports in After Effects as described above.

Maintainers with permission to use the Mac SDK can provision a repository once with Python 3.10 or later and an authenticated GitHub CLI. Replace `OWNER/REPO` with the intended repository.

```sh
python3 tools/mac_sdk.py upload docs/AfterEffectsSDK_27.0_mac/Examples --repo OWNER/REPO
```

The script verifies the 27.0.0 headers and Rez resources and stores them in five encrypted Actions secrets (`AE_MAC_SDK_1` to `AE_MAC_SDK_5`). Only builds on `main` restore the SDK in a temporary directory and verify its SHA-256. The SDK stays out of Git, dependency caches and disk images.

### Windows x64

#### 1. Prerequisites

- **Visual Studio 2022 or newer** (with *Desktop development with C++*, `x64` build tools, and the `vcpkg` component)
- **CMake** (>= 3.23), **Ninja**, **Python 3**, **Git**
- **Adobe After Effects SDK**: Download the Windows After Effects SDK from the [Adobe Developer Portal](https://developer.adobe.com/after-effects/) (the latest AE SDK is recommended for full feature support; older SDKs automatically compile with graceful fallbacks) and extract it under `docs/AfterEffectsSDK_<version>_win/`. CMake auto-detects `docs/AfterEffectsSDK_*/Examples` and the `AE_SDK` environment variable, or you can pass `-DAE_SDK="C:\path\to\AfterEffectsSDK"`.

#### 2. Fetch Official Spine Runtimes & Samples

Run the fetch script to download the pinned Spine 3.5–5.0 official runtimes and Spineboy samples from [EsotericSoftware/spine-runtimes](https://github.com/EsotericSoftware/spine-runtimes) according to [tools/spine-snapshots.txt](tools/spine-snapshots.txt) (existing directories are never overwritten):

```powershell
python tools/fetch_spine.py
```

This populates the git-ignored read-only folders `SpineOfficialRuntime/<version>/` and `SpineSampleProject/<version>/spineboy__export/`.

#### 3. Prepare CUDA Build Headers (Optional)

- Skip this step if **CUDA 12.8 Toolkit** is already installed.
- Without a full local CUDA Toolkit, fetch the pinned build-time NVRTC compiler and headers:
  ```powershell
  python -m pip install --no-deps --require-hashes -r tools/cuda-requirements.txt --target build/cuda
  ```
- Both CUDA and OpenCL are enabled by default. CMake fetches the Khronos headers. The plugin loads the system OpenCL driver only when AE supplies an OpenCL device. No separate OpenCL SDK is required.
- Pass `-DSAE_CUDA=OFF` for OpenCL and CPU. For CPU only, also pass `-DSAE_OPENCL=OFF`.

#### 4. Build & Test

Run from a **VS x64 Native Tools** terminal or PowerShell (the first build downloads and statically builds `libwebp`, `Little CMS`, and `OpenColorIO`):

```powershell
# Default build (auto-detects docs/AfterEffectsSDK_*/Examples or AE_SDK env var)
.\build.cmd

# Run all unit and integration tests
ctest --test-dir build --output-on-failure
```

To use a custom AE SDK path or disable CUDA, configure once in a VS x64 Developer Command Prompt before building:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DAE_SDK="C:\path\to\AfterEffectsSDK\Examples"
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The standalone EXE installer is maintained separately. Building this repository produces the following files.

- `dist/SpineAE.aex` — Single-file AE plugin (all Spine runtimes and image/color libraries statically linked)
- `dist/licenses/` — Automatically collected third-party license notices
- `build/bin/spinecheck.exe` — Offline skeleton inspection & CPU rendering CLI tool

---

## Project Structure

```text
SpineAE/
├── include/sae/          # Public cross-module headers & C runtime ABI contract
├── src/
│   ├── assets/           # Content-based skeleton/atlas probing, image decoding & hashing
│   ├── time/             # Speed curve integration, multi-track timeline & event evaluation
│   ├── runtime/          # Symbol-isolated static adapters for Spine 3.5–5.0
│   ├── engine/           # Version routing, read-only asset cache, concurrent evaluation & geometry
│   ├── render/           # Unified triangle rasterizer (multi-threaded CPU, CUDA, OpenCL, Metal)
│   └── ae/
│       ├── model/        # Parameter table, name-based bindings & panel state (no AE SDK)
│       ├── shared/       # AE suite wrappers, text encoding & memory handle helpers
│       ├── effect/       # SmartFX rendering, viewport Gizmos & picking, frame cache
│       ├── project/      # Project writes, keyframes/undo groups, splitting, textures & audio
│       ├── panel/        # Native Win32 and AppKit panels, timelines and dialogs
│       └── console/      # AEGP entry point, AEIO importer & command dispatch
├── tests/                # Unit tests, module boundary check (architecture.py) & host QA driver
├── tools/                # Dependency fetchers, build helpers, spinecheck CLI & render script
├── third_party/          # nlohmann/json single-header library
├── docs/                 # User guides (zh-CN / en)
├── CMakeLists.txt        # Root build configuration
├── build.sh              # macOS build and test
└── build.cmd             # Windows convenience build script
```

---

## Contributing

Issues and Pull Requests are welcome!

1. Fork this repository and create a branch for your change.
2. Respect the module boundaries enforced by `tests/architecture.py` (executed automatically via `ctest`).
3. Add regression tests for bug fixes or new features and verify `ctest --test-dir build --output-on-failure` passes.
4. Do not commit proprietary/commercial game assets, local project paths, or machine-specific configurations.

---

## License

- SpineAE source code is released under the [MIT License](LICENSE).
- Official Spine Runtimes fetched and statically linked at build time are governed by Esoteric Software's [Spine Runtimes License](https://esotericsoftware.com/spine-runtimes-license) and [Spine Editor License (Section 2)](https://esotericsoftware.com/spine-editor-license). When using or redistributing compiled binaries containing the Spine Runtimes, include the generated `dist/licenses/` folder or the `LICENSE.txt` in the macOS ZIP and ensure compliance with Spine Editor licensing requirements.
