# Pro Tools AAX Format Architecture, BYO-SDK Integration & Feasibility for Blood DSP

> **Scope & Evidence Standard:** Primary-source technical evaluation and architectural specification for GitHub issue [#26](https://github.com/HelgeSverre/blood-dsp/issues/26) (*Formats: Add optional bring-your-own-SDK Pro Tools AAX target*). Every claim is tagged as **Primary Source** (verified directly from Avid AAX SDK `2.10.0` headers, upstream `free-audio/clap-wrapper` `v0.14.0`–`v0.18.0`/`next`, `juce-framework/JUCE` `9.0.7`, `iPlug2/iPlug2`, `SonorieAI/sonore-sdk`, and `Tremus/CPLUG`), **Repository Audit** (verified against Blood DSP's current `shims/`, `cli/blood_dsp/`, `examples/*/plugin.json`, and `blood 0.0.28`), or **Ecosystem Audit** (cross-checked against Avid Pro Tools `2024.3`–`2026.11` and PACE Anti-Piracy `wraptool` / DigiShell documentation).
>
> **Research Date:** January 2, 2027 | **Baselines Verified:** Blood `0.0.28` (`#43475fb3`), Avid AAX SDK `2.10.0` (`0x020A` / rev `20210000`), `free-audio/clap-wrapper` `v0.14.0` (pinned) vs. `v0.18.0` / `next` (Jan 1, 2027), JUCE `9.0.7` (Dec 7, 2026)
>
> **Companion Reports:** [02-blood-language-capabilities.md](./02-blood-language-capabilities.md), [04-plugin-formats-and-abi.md](./04-plugin-formats-and-abi.md), [05-gui-embedding-and-rt-dsp.md](./05-gui-embedding-and-rt-dsp.md), [07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md), [08-sysex-and-hardware-editors.md](./08-sysex-and-hardware-editors.md), [11-android-aap-and-mobile-audio.md](./11-android-aap-and-mobile-audio.md)

---

## Executive Summary & Architectural Decision

**Recommendation: Implement Pro Tools AAX as a strict, MIT-clean bring-your-own-SDK (BYO-SDK) target using a direct, thin C++17 adapter (`shims/aax/blood_aax_shim.cpp`, ~1,300–1,600 LOC) directly over `blood_dsp_v1` + `blood_clap_gui_{macos.m,win32.cpp}`, paired with an open-source CI-tested `PageTable` XML generator and 4-char stem ID validator in `cli/blood_dsp/`. Do NOT upgrade/route AAX through `clap-wrapper`.**

### Headline Findings

1. **Exact Licensing & Legal Boundary — Dual-Licensed SDK Still Forbids Vendoring (Primary Source):**
   - Modern Avid AAX SDKs (verified directly in AAX SDK **`2.10.0`**, `AAX_Version.h` & `LICENSE.txt`) are **dual-licensed**: **GPLv3** OR the **commercial Avid AAX SDK License Agreement** (`https://developer.avid.com/aax`).
   - Because GPLv3 is copyleft (incompatible with vendoring into Blood DSP's **MIT** repository) and Avid's commercial license prohibits redistribution, **neither license branch allows vendoring Avid headers or sources in Blood DSP**. Reverse-engineered ABI replicas are equally unacceptable (PACE signature validation and Avid ACF/COM versioning couple tightly to Avid's official headers).
   - **Strict BYO-SDK rule:** Blood DSP's repository holds **zero** Avid files. Developers obtain the SDK themselves, pass `BLOOD_AAX_SDK_DIR` (or `--aax-sdk <path>`), and Blood DSP compiles `AAXLibrary/source/*.cpp` directly from that external directory at bundle time.
2. **Retail Pro Tools Signing & Platform Reality (Primary Source & Ecosystem Audit):**
   - **Unsigned builds load ONLY in Pro Tools Developer Build** (obtained via Avid Developer registration + `devauth@avid.com`) and **DigiShell (`dsh` / `dsh.exe`)**. Retail Pro Tools strictly rejects unsigned `.aaxplugin` bundles; commercial distribution requires PACE Anti-Piracy **`wraptool sign`** with a publisher wrap configuration (`--wcguid`) and either a physical **iLok 2/3 USB dongle** or an authenticated **`iloktool cloud`** session.
   - **Supported Platforms:** **macOS Universal2 (`arm64` + `x86_64`)** and **Windows `x64` only**. As of January 2027, Avid has **not** shipped a native Windows ARM64 Pro Tools build (`clap-wrapper` PR `#694`, merged Dec 16, 2026, explicitly blocks Windows `ARM64`, `ARM64EC`, and `Win32` AAX targets).
   - **Windows HiDPI Breakthrough (AAX SDK `2.10.0` + Pro Tools `2026.11`):** Pro Tools `2026.11` introduced native Windows HiDPI scaling backed by **`AAX_CEffectGUI::UpdateScalingFactor(IACFUnknown*, float)`** in AAX SDK `2.10.0` (`#ifdef AAX_SDK_2p10p0_REVISION`).
3. **Why Blood DSP Should Build a Direct `shims/aax/blood_aax_shim.cpp` Instead of Using `clap-wrapper` (Primary Source & Repository Audit):**
   - Blood DSP's currently pinned `clap-wrapper v0.14.0` (Mar 17, 2026, carrying 11 local patches in `shims/clap_wrapper/patches/`) has **zero AAX support** (`src/detail/aax/` does not exist).
   - Upstream `free-audio/clap-wrapper` added `src/detail/aax/` in `v0.15.1` (Jul 13, 2026) and continues heavy stabilization through `v0.18.0` / `next` (PRs `#672–#679`, `#694`, and unmerged MIDI PR `#726` updated Jan 1, 2027). **However, direct audit of `next:src/detail/aax/wrapper.cpp` and `plugview.cpp` confirms 7 critical gaps** that break Blood DSP's flagship plugins: **no Sidechain** (`Tourniquet`, `Blood EQ`, `PathogenFx`), **no Aux Output Stems** (`NineOhNine` `0->12`), **no AudioSuite**, **no PageTable XML registration** (commented out), **no Mixer/GR Meters** (commented out), **no Ctrl+Opt+Cmd automation highlight** (`SetControlHighlightInfo` / `HandleParameterMouseDown`), and **no AAX SDK 2.10 `UpdateScalingFactor`**.
   - Meanwhile, Blood DSP has **already moved its default bundle pipeline off `clap-wrapper`** onto direct adapters (`shims/direct_vst3/`, `shims/direct_auv2/`, `shims/auv3/`, `shims/lv2/`, reusing `shims/clap_entry/blood_clap_gui_{macos.m,win32.cpp}` — `cli/blood_dsp/bundles.blood:1768`). `SonorieAI/sonore-sdk`'s single-header `aax_wrapper.h` (1,580 LOC Apache-2.0) proves a direct C++17 AAX adapter over `blood_dsp_v1` achieves complete Pro Tools feature coverage in ~1,300–1,600 LOC with zero `clap-wrapper` patch debt.
4. **Two Nuanced Pro Tools Realities Corrected by Primary Sources:**
   - **Real-time MIDI FX inserts exist since Pro Tools `2024.3`:** Pro Tools added sequential **MIDI Chains** on **Instrument Tracks** (still not on raw MIDI tracks) via **`AAX_ePlugInCategory_MIDIEffect` (`0x00010000`)**. However, MIDI-only plugins (`PathogenArp`, `Bloodwork`) must still declare placeholder audio stems (`1->1`, `2->2`, etc.) and pass audio through transparently, and `AAX_IMIDINode::PostMIDIPacket` remains MIDI 1.0-only with a restricted supported outgoing message set.
   - **External sidechains remain strictly mono in Pro Tools:** `AAX_Properties.h:398–404` states verbatim that Pro Tools supports only `AAX_eStemFormat_Mono` sidechains and `AAX_eProperty_SideChainStemFormat` is *"not currently implemented in DAE or AAE"*. Blood DSP's stereo-sidechain plugins (`Tourniquet`, `Blood EQ`, `PathogenFx`) adapt trivially in the shim by duplicating the mono key pointer across both channels of Blood's sidechain bus without touching plugin DSP code.
5. **High-Value Open-Source CI Surface Buildable Today Without Avid SDK:**
   - Blood DSP can implement and unit-test in open-source CI right now: (1) PeTE-conformant **Avid `PageTables` XML generation** (`PgTL` + `Av18` + `PcTL` + `MkTL` + `ControlNamesVariations`) directly from `plugin.json` `remote_pages[]`, (2) **deterministic 4-char `AAX_CTypeID` derivation + collision checking** across stems and AudioSuite, (3) `--formats aax` + `--aax-sdk` / `BLOOD_AAX_SDK_DIR` CLI plumbing with clear diagnostics, and (4) an optional `aax_sdk` check in `blood-dsp doctor` (informational when absent; never failing).

---

## 1. Avid AAX Developer Program, SDK, Licensing & PACE Signing Reality

### 1.1 AAX SDK Versions, Licensing & Strict MIT-Clean Legal Boundary (Primary Source)

Inspected directly from Avid's `Interfaces/AAX_Version.h` and `LICENSE.txt` (as bundled under GPLv3 in `juce-framework/JUCE` `9.0.7`, Dec 7, 2026):

```cpp
// Avid AAX SDK Interfaces/AAX_Version.h (Copyright 2013-2025 Avid Technology, Inc.)
#define AAX_SDK_VERSION          ( 0x020A )    // 2.10 (major 0x02, minor 0x0A)
#define AAX_SDK_CURRENT_REVISION ( 20210000 )  // 2MMmmrrr -> 2.10.0
```

| SDK Release | `AAX_SDK_CURRENT_REVISION` | Key Milestones & Compatibility Notes |
|---|---|---|
| `2.4.0` / `2.4.1` | `20204000` / `20204010` | First Apple Silicon (`arm64`) Universal2 AAX support; decimal revision stamp introduced. |
| `2.6.0` / `2.6.1` | `20206000` / `20206001` | Minimum SDK version enforced by JUCE 9 (`static_assert(AAX_SDK_CURRENT_REVISION >= AAX_SDK_2p6p1_REVISION)`). |
| `2.7.0` / `2.8.0` / `2.8.1` | `20207000`–`20208001` | Dual-licensed commercial/GPLv3 (`LICENSE.txt` Copyright 2024 Avid); `audiosdk/aax` mirrors `2.8.1-slim`. |
| `2.9.0` | `20209000` | Pro Tools 2025 SDK baseline; modern CMake support (`CMakeLists.txt` in official archive). |
| **`2.10.0`** *(Current)* | **`20210000`** | Adds `AAX_IEffectGUI::UpdateScalingFactor(IACFUnknown*, float)` for **Pro Tools `2026.11` native Windows HiDPI scaling**. |

- **Exact Dual-License Text (`LICENSE.txt`):**
  > *"By using the AAX SDK, you agree to the terms of both the Avid AAX SDK License Agreement and Avid Privacy Policy (https://developer.avid.com/aax). Or: You may also use this code under the terms of the GPL v3 (see www.gnu.org/licenses)."*
- **Why Blood DSP Must Stay Strictly BYO-SDK (MIT-Clean):**
  1. **Zero Vendoring:** Blood DSP is licensed under **MIT**. Vendoring Avid's headers under GPLv3 would taint the repository with copyleft obligations; vendoring under Avid's commercial agreement is explicitly forbidden by Avid's redistribution terms.
  2. **Zero Unlicensed Auto-Downloads:** Upstream `clap-wrapper/cmake/base_sdks.cmake:285` downloads `github.com/audiosdk/aax` (`2.8.1-slim`, an unofficial GitHub mirror with `license: NOASSERTION`) if `CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES=ON`. Blood DSP keeps `CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES=OFF` and must **never** auto-fetch unofficial AAX SDK mirrors; developers must point `BLOOD_AAX_SDK_DIR` (or `--aax-sdk <path>`) at their own licensed SDK checkout.
  3. **Zero Reverse-Engineered ABI Replicas:** Re-typing Avid's `IACF*` / `AAX_*` COM vtables is legally hazardous, brittle across SDK revisions (`2.6.1` → `2.10.0`), and still cannot produce retail-loadable Pro Tools binaries without Avid/PACE signing credentials.
  4. **Clean-Room Shim Ownership:** Writing `shims/aax/blood_aax_shim.cpp` against public AAX API contracts (without committing any Avid files) keeps Blood DSP's own source files 100% MIT, exactly matching `SonorieAI/sonore-sdk` (Apache-2.0) and `free-audio/clap-wrapper` (MIT). Any final compiled `.aaxplugin` binary linked against the user's `BLOOD_AAX_SDK_DIR` is then distributed by the plugin author under either GPLv3 or their signed Avid commercial AAX agreement.

### 1.2 Platform Architecture & `AAXLibrary` Build Requirements (Primary Source & Repository Audit)

| Target Platform | Pro Tools Support (Jan 2027) | Blood `0.0.28` Core Linkage | `AAXLibrary` & Compiler Gotchas |
|---|---|---|---|
| **macOS `arm64`** | Native Apple Silicon Pro Tools (`2022.12+`) | `--emit staticlib` (`lib<slug>_core.a`) **or** sibling `@loader_path/lib<slug>_core.dylib` | Compile `AAX_CAutoreleasePool.OSX.mm` (Obj-C++); link `-framework CoreFoundation -framework Cocoa`; pass `-Wno-register -Wno-multichar -Wno-pragma-pack`. |
| **macOS Universal2 (`arm64` + `x86_64`)** | Native Apple Silicon + Intel Pro Tools | **Sibling Universal2 `cdylib`** (`lipo` of `macos-arm64` + `macos-x64` into `Contents/MacOS/lib<slug>_core.dylib`, loaded via `@loader_path/`) because Blood `0.0.28` still refuses `--emit staticlib` on `macos-x64` (Repository Audit). | Link `Interfaces/AAX_Exports.cpp` directly into the `.aaxplugin` Mach-O bundle (NOT inside a static library where dead-strip can drop the 7 ACF exports!). |
| **Windows `x64`** | Native Pro Tools on Windows 10/11 (`x86_64`) | **Sibling `<slug>_core.dll`** beside `<Name>.aaxplugin` in `Contents/x64/`, loaded via module-relative `GetModuleHandleExW` + `LoadLibraryW` (Blood `0.0.28` refuses `--emit staticlib` on `windows-x64`). | Compile `AAX_CAutoreleasePool.Win.cpp`; pass `/wd5033` (deprecated `register` in C++17+); watch **MSVC `/MT` vs `/MD` trap**: Avid's `CMakeLists.txt` uses `cmake_minimum_required(3.13)` (`CMP0091 OLD`), ignoring `CMAKE_MSVC_RUNTIME_LIBRARY` (verified in `iPlug2/Scripts/cmake/AAX.cmake:57–67`). Compiling `AAXLibrary/source/*.cpp` directly in Blood DSP's own `CMakeLists.txt` with `CMP0091 NEW` avoids this completely! |
| **Windows `ARM64` / `ARM64EC` / `Win32`** | **NOT supported** by Avid Pro Tools (Jan 2027) | Out of scope | Explicitly reject/skip with clear diagnostic message (matching `clap-wrapper` PR `#694`). |
| **Linux / iOS / Android / Web** | Pro Tools does not exist | Out of scope | `blood-dsp bundle --formats aax` must fail fast with a clear message on non-macOS/non-Windows hosts. |

**Direct Compilation of `AAXLibrary/source/*.cpp` (Recommended Build Pattern):**
Rather than requiring developers to pre-build `AAXLibrary.lib` / `libAAXLibrary.a` inside Xcode or Visual Studio (which causes SDKROOT, `MACOSX_DEPLOYMENT_TARGET`, and `/MT` vs `/MD` mismatches — see `iPlug2/Dependencies/IPlug/AAX_SDK/README.md`), compile the ~42 source files in `${BLOOD_AAX_SDK_DIR}/Libs/AAXLibrary/source/` directly into a static helper library target inside Blood DSP's build (verified working in both `free-audio/clap-wrapper/cmake/base_sdks.cmake:345–415` and `SonorieAI/sonore-sdk/sdk/cmake/SonoreSDKHelpers.cmake`), plus `${BLOOD_AAX_SDK_DIR}/Interfaces/AAX_Exports.cpp` directly in the final `.aaxplugin` module target. On Blood DSP's `macos-arm64`/`windows-x64` toolchain, **C++17** (`-std=c++17` / `/std:c++17`) compiles AAX SDK `2.6.1`–`2.10.0` cleanly once `-Wno-register` / `/wd5033` is enabled.

### 1.3 Pro Tools Developer Build vs. Retail Signing & DigiShell Validation (Ecosystem Audit)

```mermaid
flowchart LR
    Dev["Avid Developer Portal\n(developer.avid.com/aax)"] --> SDK["AAX SDK 2.10.0\n(BLOOD_AAX_SDK_DIR)"]
    Dev --> PTDev["Pro Tools Developer Build\n+ devauth@avid.com iLok license"]
    Dev --> DSH["DigiShell (dsh / dsh.exe)\nAAX Validator (aaxh + aaxval)"]
    SDK --> Build["blood-dsp bundle --formats aax\n(Unsigned .aaxplugin)"]
    Build --> DSH
    Build --> PTDev
    Build --> Sign["PACE Eden / Fusion wraptool sign\n(--account, --wcguid, iLok 2/3 or iloktool cloud)\n+ Apple Developer ID / Win EV cert"]
    Sign --> Retail["Retail Pro Tools\n(macOS & Windows x64)"]
```

| Workflow Stage | Binary Requirement | Tooling & Credentials Required | Can Run in Open-Source CI? |
|---|---|---|---|
| **1. Metadata, PageTable XML & CLI validation** | No Avid SDK required | `blood-dsp gen-meta --emit-aax-pagetable`, `blood-dsp bundle --formats aax` error checks, `blood-dsp doctor` | **Yes (100% MIT-clean)** |
| **2. Local Compilation** | Unsigned `.aaxplugin` | Local `BLOOD_AAX_SDK_DIR` (`Interfaces/AAX.h`, `Libs/AAXLibrary/source/`) | Private/self-hosted CI only |
| **3. Automated Host Validation (`DSH`)** | Unsigned `.aaxplugin` | Avid **DigiShell (`dsh`)**: `load_dish aaxh` → `loadpi "<path>.aaxplugin"` → `load_dish aaxval` → `runtest [test_name, "<path>.aaxplugin"]` (validates description, 4-char ID uniqueness, PageTables, parameter round-trips, chunk save/restore, audio processing). | Private/local Avid Dev only |
| **4. Interactive DAW Debug** | Unsigned `.aaxplugin` | **Pro Tools Developer Build** (specifically compiled to bypass PACE signature enforcement). | Local Avid Dev only |
| **5. Retail Release Signing** | PACE-signed `.aaxplugin` | **PACE `wraptool sign`** + PACE Central `--wcguid` + physical **iLok 2/3 USB** (or CI `iloktool cloud --open`) + Apple Developer ID notarization (macOS) / EV code-signing cert `--signid` + `--extrasigningoptions "digest_sha256"` (Windows). | Release/publisher pipeline only |

> [!IMPORTANT]
> **Signing Order on macOS & Windows:** `wraptool sign` signs the `.aaxplugin` binary *and* applies PACE's cryptographic wrapper (wrapping native OS signing on Windows via `--signid` / `signtool.exe`, and `--signid "Developer ID Application: ..."` on macOS before Apple notarization). Never run `codesign --force` *after* `wraptool sign` — doing so invalidates PACE's digital signature and causes Retail Pro Tools to reject the plugin as *"not a valid 64-bit AAX plug-in"*.

---

## 2. Open-Source Wrapper & Framework Audit (Primary Sources)

### 2.1 `free-audio/clap-wrapper` AAX Audit (`v0.14.0` vs. `v0.18.0` / `next`)

Blood DSP's local dependency checkout (`/Users/helge/code/blood-dsp/build/deps/clap-wrapper`) is pinned to **`v0.14.0`** (released March 17, 2026) with **11 local patches** (`shims/clap_wrapper/patches/0001..0011`). Direct GitHub API inspection of `free-audio/clap-wrapper` reveals:

- **Version Timeline:**
  - `v0.14.0` (2026-03-17, Blood DSP's pinned tag): **0 files** in `src/detail/aax/` (no AAX support).
  - `v0.15.1` (2026-07-13): First release shipping `src/detail/aax/` (17 source files) + `include/clapwrapper/aax.h` + `cmake/wrap_aax.cmake`.
  - `v0.16.0` (2026-08-08), `v0.17.0` (2026-10-20), **`v0.18.0`** (2026-11-19): Incremental AAX fixes (`#571` `start_processing()`, `#641` stepped parameter rounding).
  - **`next` branch (Dec 2026 – Jan 1, 2027):** Major AAX rewrite series landed (`#672–#679`: lifecycle, parameters, mono-in/stereo-out, GUI teardown; `#694`: Windows x64-only enforcement), while **PR `#726` (*"AAX: fix MIDI input and output"*, updated Jan 1, 2027)** remains **open/unmerged** and explicitly notes *"Not yet tried in Pro Tools."*

- **Exact Feature & Gap Audit of `clap-wrapper` `next:src/detail/aax/` (Verified Directly in Source):**

| AAX Capability | `clap-wrapper` `next` Status (Jan 2027) | Exact Primary Source Evidence | Impact on Blood DSP Portfolio |
|---|---|---|---|
| Core audio (`1->1`, `2->2`, `1->2`, surround) | **Supported** | `src/detail/aax/audioconfig.cpp`, `wrapper.cpp` | Covers `Gain`, `Reverberb`, `Blood Sustain`, `Awakth`, `Vitriol`. |
| Deterministic 4-char IDs & `clapwrapper/aax.h` | **Supported** | `util.cpp` (`AAXIDfromString` via `fnv1a_keogh`), `include/clapwrapper/aax.h` | Works, though hash-derived IDs risk collision without manifest checks. |
| Parameters, `cDefaultMasterBypassID`, Latency, State | **Supported** | `wrapper.cpp:864–961` (`CLAP_STATE_CHUNK_ID`), `1098–1116`, `1295` | Good baseline; takes state snapshot in `GetChunkSize()`. |
| MIDI 1.0 In/Out & Pure MIDI plugins | **In Flight (PR `#726` open)** | `process.cpp:409–837`, PR `#726` (untested in Pro Tools) | Risky for `PathogenArp`, `Bloodwork`, `Awakth`, `NineOhNine`. |
| **External Sidechain (`AddSideChainIn`)** | **MISSING** | `wrapper.cpp` handles `SideChainBeingConnected` notification (line 994) only; **never calls `AddSideChainIn()`**! | **Breaks `Tourniquet`, `Blood EQ`, `PathogenFx`!** |
| **Aux Output Stems (`AddAuxOutputStem`)** | **MISSING** | Zero calls to `AddAuxOutputStem` in `src/detail/aax/` | **Breaks `NineOhNine` (`0->12` multi-out)!** |
| **AudioSuite (`PlugInID_AudioSuite`)** | **MISSING** | Zero references to `AAX_eProperty_PlugInID_AudioSuite` | No Pro Tools offline clip rendering. |
| **PageTable XML (`AddResourceInfo`)** | **MISSING** | `wrapper.cpp:380` literally comments out `// err = outDescriptor->AddResourceInfo(AAX_eResourceType_PageTable, "DemoGainPages.xml");`; `wrap_aax.cmake:53` warns `RESOURCE_DIRECTORY` unsupported! | **Blocks Issue #26's PageTable acceptance goal** without maintaining yet another local patch. |
| **Mixer / GR Meters (`AddMeters`)** | **MISSING** | `wrapper.cpp:165, 388–402` commented out; fills `mMeters` with dummy private data! | `Tourniquet` cannot drive Pro Tools' track/EuCon GR meter. |
| **Automation Highlight (`SetControlHighlightInfo` / Ctrl+Opt+Cmd)** | **MISSING** | Absent from `plugview.cpp` (only creates/parents/resizes CLAP GUI) | Breaks Pro Tools' signature Ctrl+Opt+Cmd automation workflow. |
| **Windows HiDPI (`UpdateScalingFactor`)** | **MISSING** | `plugview.cpp:69` still states *"Protools on Windows does not support hidpi today"* | Blurry/mis-sized UI on Pro Tools `2026.11+` Windows. |

### 2.2 Comparative Audit: JUCE 9, iPlug2, Sonore SDK & CPLUG (Primary Sources)

| Framework | License | BYO-SDK / CMake Pattern | Complete AAX Feature Set? | Key Architectural Lessons for Blood DSP |
|---|---|---|---|---|
| **JUCE `9.0.7`** (`juce_audio_plugin_client_AAX.cpp`, 2,692 LOC) | AGPLv3 / Commercial | Bundles AAX SDK **`2.10.0`** in-tree (`AAX/SDK`), plus `juce_set_aax_sdk_path(<path>)` validating `Interfaces/` & `Interfaces/ACF/` and locating `Utilities/PlugIn.ico`. | **Full:** Mono/Stereo/Surround, mono sidechain, up to 15 Aux Output Stems, AudioSuite, PageTables, GR meters, `SetControlHighlightInfo`, `HandleParameterMouse*`, `UpdateScalingFactor` (SDK 2.10), Win32 modifier hook. | Gold-standard reference for Pro Tools edge cases: `sideChainBufferIdx <= 0` guard, AudioSuite single-output-bus restriction, `AAX_Point(height, width)` axis inversion, `GetChunkSize` snapshot caching, and Windows `GetModifiers()` injection. |
| **iPlug2** (`IPlug/AAX/` + `Scripts/cmake/AAX.cmake`) | Zlib | BYO-SDK via `IPLUG2_AAX_SDK_PATH` (explicitly warns **never** to name the CMake variable `AAX_SDK_DIR` because Avid's own `CMakeLists.txt` overwrites `AAX_SDK_DIR` with its *build* directory!). Calls `add_subdirectory` with `/MD`→`/MT` workaround for `CMP0091 OLD`. | **Broad:** Mono/Stereo/Surround, sidechain, Aux Output Stems, AudioSuite, MIDI, `SetControlHighlightInfo`, PageTable XML copy (`<Name>-Pages.xml`), `PlugIn.ico` / `desktop.ini`. | **Critical CMake trap uncovered:** Never name Blood DSP's CMake cache variable `AAX_SDK_DIR` (use `BLOOD_AAX_SDK_DIR`!). Also shows exact Instrument quirk (`mInputStemFormat = mOutputStemFormat` when input bus count is 0). |
| **Sonore SDK** (`SonorieAI/sonore-sdk`, `sdk/include/sonore/aax_wrapper.h`, 1,580 LOC) | Apache-2.0 | Strict BYO-SDK via `SONORE_AAX_SDK_ROOT` (`Interfaces/AAX.h` check). Compiles `AAXLibrary/source/*.cpp` directly; links `AAX_Exports.cpp` directly into the `.aaxplugin` module; writes `TDMwPTul` `PkgInfo` + explicit 7 ACF symbol exports on macOS. | **Clean direct subset:** Mono/Stereo, instruments/effects, MIDI in/out, mono sidechain, Aux Output Stems, latency, master bypass, `TouchParameter`/`ReleaseParameter`, `HandleParameterMouseDown`, `UpdateScalingFactor`. (Omits AudioSuite, meters, PageTables.) | **Closest architectural precedent to Blood DSP:** Proves a single clean C++17 translation unit (~1,500 LOC) directly wrapping a plugin core without `clap-wrapper` is compact, maintainable, and stays 100% permissively licensed. |
| **CPLUG** (`Tremus/CPLUG`) | MIT | None (`README.md:72`: `"(I'd rather not) Support AAX"`). | None | Confirms minimal C-only wrappers skip AAX because the AAX SDK is inherently C++ (virtual ACF/AAX classes). |

---

## 3. AAX Format Architecture & Exact Mapping to `blood_dsp_v1` + `blood_dsp_ui_v1`

### 3.1 macOS & Windows `.aaxplugin` Bundle Anatomy (Primary Source)

Verified directly from Avid's `Utilities/CreatePackage.bat`, `Interfaces/AAX_Exports.cpp`, `clap-wrapper/cmake/aax_Info.plist.in`, and `SonoreSDKHelpers.cmake`:

```text
macOS (/Library/Application Support/Avid/Audio/Plug-Ins/<Name>.aaxplugin/)
├── Contents/
│   ├── Info.plist                      # CFBundlePackageType=TDMw, CFBundleSignature=PTul,
│   │                                   # LSMinimumSystemVersion=14.4, CFBundleIdentifier=<id>.aax
│   ├── PkgInfo                         # Exact 8 bytes (no trailing newline): TDMwPTul
│   ├── MacOS/
│   │   ├── <Name>                      # Mach-O bundle (arm64 or Universal2), exports 7 ACF C symbols
│   │   └── lib<slug>_core.dylib        # Optional Universal2 sibling Blood core (@loader_path/)
│   └── Resources/
│       └── <Name>.xml                  # Avid PageTable XML (registered via AAX_eResourceType_PageTable)

Windows (%COMMONPROGRAMFILES%\Avid\Audio\Plug-Ins\<Name>.aaxplugin\)
├── desktop.ini                         # Hidden+System+ReadOnly ([.ShellClassInfo] IconResource=PlugIn.ico,0)
├── PlugIn.ico                          # Hidden+System+ReadOnly (copied from BLOOD_AAX_SDK_DIR/Utilities/PlugIn.ico)
└── Contents/
    ├── x64/
    │   ├── <Name>.aaxplugin            # PE32+ x64 DLL with .aaxplugin suffix, exports 7 ACF C symbols
    │   └── <slug>_core.dll             # Sibling Blood x64 DLL loaded via GetModuleHandleExW module-dir path
    └── Resources/
        └── <Name>.xml                  # Avid PageTable XML
```

- **Required 7 Exported C Entry Points (`Interfaces/AAX_Exports.cpp`):**
  `ACFRegisterPlugin`, `ACFRegisterComponent`, `ACFGetClassFactory`, `ACFCanUnloadNow`, `ACFStartup`, `ACFShutdown`, and `ACFGetSDKVersion`. On macOS, export only these 7 symbols (`-exported_symbols_list` or visibility hidden + `AAX_EXPORT` default visibility) so no Blood runtime or C++ symbols leak into Pro Tools' host namespace. Note also `AAX_Exports.cpp:36–46` contains Avid's macOS `module_term_routine` destructor workaround required for PACE Eden wrapping — another reason to always link Avid's own `AAX_Exports.cpp` verbatim.

### 3.2 AAX C++ Object Model Mapped to `blood_dsp_v1` & `BloodFtzGuard`

AAX separates a plugin into **four layers** originally designed so the DSP algorithm could execute remotely on an Avid HDX TI DSP card while parameters and GUI lived on the host CPU. For **AAX Native**, setting **`AAX_eProperty_Constraint_Location = AAX_eConstraintLocationMask_DataModel`** guarantees that the stateless algorithm callback executes in the same host process as `AAX_CEffectParameters`, allowing a private-data pointer to bridge directly to Blood DSP's two-handle `BloodInstanceHandlesV1 { shared_handle, audio_handle }` (`shims/include/blood_dsp_v1.h`):

```mermaid
flowchart TD
    Host["Pro Tools Host (AAE / ACF)"]
    Desc["GetEffectDescriptions(AAX_ICollection*)\n1 AAX_IEffectDescriptor per BloodPluginProfile\nN AAX_IComponentDescriptor per stem config"]
    Params["BloodAaxParameters : AAX_CEffectParameters\n(Main Thread — owns BloodInstanceHandlesV1,\nmutex, param delegates, state snapshot)"]
    Algo["BloodAaxProcessProc (AAX_CALLBACK)\n(RT Audio Thread — stateless C fn over\nBloodAaxContext* instancesBegin..End)"]
    Gui["BloodAaxGui : AAX_CEffectGUI\n(UI Thread — wraps blood_clap_gui_macos.m\nor blood_clap_gui_win32.cpp)"]
    Core["Blood Core (lib<slug>_core.a/.dylib/.dll)\nblood_dsp_v1_* + blood_dsp_v1_gui_*"]

    Host -- "Scan / Describe" --> Desc
    Host -- "Params / Chunk / Notifications" --> Params
    Host -- "Audio + MIDI + Meters (RT)" --> Algo
    Host -- "NSView* / HWND / Highlight / Scale" --> Gui

    Params -- "AddPrivateData pointer\n(Constraint_Location = DataModel)" --> Algo
    Params <--> Core
    Algo -- "BLOOD_RT_THREAD_ENTER()\nblood_ftz_enter() -> blood_dsp_v1_process()\n-> trap check + unstrand -> blood_ftz_leave()" --> Core
    Gui -- "TouchParameter / ReleaseParameter\nSetParameterNormalizedValue\nHandleParameterMouseDown" --> Params
    Gui <--> Core
```

**Algorithm Context Structure (`BloodAaxContext`) — Zero-Gap Field Rule:**
AAX requires every sequential pointer field in the algorithm context struct (registered via `AAX_FIELD_INDEX(BloodAaxContext, field)`) to have a corresponding descriptor registration; **leaving a gap corrupts the context** (verified in both JUCE `juce_audio_plugin_client_AAX.cpp:2536` and `clap-wrapper/src/detail/aax/wrapper.cpp:173`). Unused optional fields (e.g., sidechain, MIDI out, or meters on plugins that lack them) MUST be filled with a dummy `AddPrivateData(fieldIdx, sizeof(void*))`:

```cpp
struct BloodAaxContext {
    float* const*  mAudioInputs;     // AddAudioIn
    float* const*  mAudioOutputs;    // AddAudioOut (main outputs + contiguous Aux Output Stems!)
    int32_t*       mBufferLength;    // AddAudioBufferLength
    int32_t*       mSideChainIdx;    // AddSideChainIn (or dummy AddPrivateData)
    AAX_IMIDINode* mMidiIn;          // AddMIDINode(LocalInput) (or dummy AddPrivateData)
    AAX_IMIDINode* mMidiOut;         // AddMIDINode(LocalOutput) (or dummy AddPrivateData)
    AAX_IMIDINode* mTransport;       // AddMIDINode(Transport)
    float* const*  mMeters;          // AddMeters (or dummy AddPrivateData)
    int32_t*       mBypass;          // AddDataInPort (buffered packet from GenerateCoefficients)
    BloodAaxPriv*  mPrivateData;     // AddPrivateData -> { BloodAaxParameters* owner; }
};
```

**Real-Time Process Callback Safety Contract (`BloodAaxProcessProc`):**
1. Iterate `for (auto walk = inInstancesBegin; walk < inInstancesEnd; ++walk)` (Pro Tools may batch multiple mono/multi-mono instances in one callback).
2. Ensure thread registration (`thread_local bool entered`) calling `BLOOD_RT_THREAD_ENTER()` once per audio thread.
3. Wrap `blood_dsp_v1_process(audio_handle, &proc)` externally with `BloodFtzGuard ftz = blood_ftz_enter(); ... blood_ftz_leave(ftz);` (`shims/include/blood_rt_guard.h` — prevents LLVM `fmul` sinking past inner FTZ/DAZ guards on both ARM64 `FPCR.FZ` and x86_64 `MXCSR 0x8040`).
4. Immediately check `BLOOD_RT_LAST_TRAP_CODE() != 0 || rc == BLOOD_TRAP_OR_FAULT`: latch fault flag, call `blood_dsp_v1_unstrand_after_trap(audio_handle)` on the same trapping audio thread, zero outputs, and fail safe without crashing Pro Tools.
5. Pass **disjoint or alias-checked** `BloodInF32ChanV1` / `BloodOutF32ChanV1` arrays; never allocate on the audio thread (all event arrays, scratch buffers, and MIDI staging arrays are pre-allocated in `EffectInit()` / `ResetFieldData()`).

### 3.3 Stem Topologies, Multi-Out, Sidechain, AudioSuite, MIDI FX & HDX Quirks

Mapping every Blood DSP example archetype (`examples/examples.json` & `examples/*/plugin.json`) directly onto AAX rules:

| Topology / Archetype | Blood DSP Examples | AAX Registration & Pro Tools Quirks | Exact Adaptation in `shims/aax/` |
|---|---|---|---|
| **Mono (`1->1`) & Stereo (`2->2`) FX** | `Gain`, `Reverberb`, `Blood Brigade`, `Relapse`, `Spectral Afterimage`, `Blood Sausage`, `Biopsy` | Register one `AAX_IComponentDescriptor` per supported `(InputStemFormat, OutputStemFormat)` pair from `bus_configs[]` (or main bus default). | Pass `1` or `2` channels in `BloodChannelPairConfigV1` during `activate()`. |
| **Mono-to-Stereo (`1->2`) FX** | **`Blood Sustain`** (`bus_configs: [{2,2}, {1,2}]`) | Supported natively via `AAX_eProperty_InputStemFormat = Mono`, `AAX_eProperty_OutputStemFormat = Stereo` (distinct `PlugInID_Native`). | Set `layout = { 1, 2 }` on `blood_dsp_v1_activate()`; copy `mAudioInputs[0]` and `mAudioOutputs[0..1]`. |
| **Stereo Instruments (`0->2`)** | `Awakth`, `Vitriol`, `Bloody`, `Post`, `Rack`, `JT4000Editor` | **Pro Tools Quirk (`iPlug2` `IPlugAAX_Describe.cpp:133`):** Virtual instruments (`AAX_ePlugInCategory_SWGenerators`) placed on Instrument tracks require a **non-`None` input stem** matching output (`Stereo -> Stereo`, optionally `Mono -> Stereo`). | Register `Stereo -> Stereo` (and `Mono -> Stereo` if mono-capable) with `AAX_ePlugInCategory_SWGenerators`; pass `audio_input_count = 0` to `blood_dsp_v1_process()` so instrument DSP stays identical across formats. |
| **Multi-Out Instruments (`0->12`)** | **`NineOhNine`** (Main Stereo + 10 mono aux outs `BD`..`RD`) | Use **`AAX_IComponentDescriptor::AddAuxOutputStem(0, AAX_eStemFormat_Mono, bus.name)`** for each aux output bus `1..N` (up to 15 aux stems in JUCE; Pro Tools exposes them as selectable Aux track inputs). **Quirk (JUCE `juce_audio_plugin_client_AAX.cpp:2545`):** Aux output stems must be fixed per `(mainIn, mainOut)` pair — cannot register two different aux layouts for the same main stem pair. Aux channel pointers appear contiguously in `mAudioOutputs[mainOutCh .. totalOutCh-1]`. | Iterate `profile->out_buses[1..N]`, calling `AddAuxOutputStem(0, stemFor(bus.channel_count), bus.name)`. Slice `mAudioOutputs` into `BloodAudioBusPtrsV1[0..out_bus_count-1]` in `process()`. |
| **External Sidechain (`4->2`)** | **`Tourniquet`**, **`Blood EQ`**, **`PathogenFx`** (all declare 2-ch `"sc"` bus in `plugin.json`) | **Hard Pro Tools Limitation (`AAX_Properties.h:398–404`):** Pro Tools key inputs are **strictly Mono** (`AAX_eProperty_SideChainStemFormat` is unimplemented in DAE/AAE). Call `AddSideChainIn(fieldIdx)` (and `AAX_eProperty_SupportsSideChainInput = true` if AudioSuite enabled). At runtime, `*context->mSideChainIdx` is a **1-based channel index** into `mAudioInputs[]` (`<= 0` means disconnected; also track `AAX_eNotificationEvent_SideChainBeingConnected` / `Disconnected`). | Zero Blood DSP plugin changes needed: when `*mSideChainIdx > 0` and connected, bind `sc_in_f32[0].ptr = sc_in_f32[1].ptr = mAudioInputs[*mSideChainIdx]` (dual-mono key feed into Blood's 2-ch sidechain bus); when disconnected, bind pre-zeroed scratch buffers with `constant_mask = 0x3`. |
| **AudioSuite (Offline Clip Processing)** | Effects (`Tourniquet`, `Blood EQ`, `Reverberb`, `Blood Sustain`, `Spectral Afterimage`, etc.) | Add `AAX_eProperty_PlugInID_AudioSuite` (unique 4-char ID) on the same `AAX_IComponentDescriptor` for real-time-compatible effects, and detect via `Controller()->GetIsAudioSuite(&isAS)`. **Quirks:** AudioSuite does **not** support multiple output buses (must omit on `NineOhNine`), instruments (`aumu`), MIDI-only FX, or hard-RT hardware editors (`JT4000Editor`). | When `isAS == true`, call `blood_dsp_v1_set_render_mode(handles, BLOOD_RENDER_OFFLINE)` and set `BLOOD_PROCESS_OFFLINE` on `BloodProcessV1.process_flags` (enabling offline high-quality oversampling!). |
| **MIDI-Only Plugins (`0->0`)** | **`PathogenArp`**, **`Bloodwork`** | **Updated 2024–2027 Reality:** Prior to 2024, Pro Tools had no real-time MIDI FX inserts. Since **Pro Tools `2024.3`**, Instrument Tracks support sequential **MIDI Chains** for plugins tagged **`AAX_ePlugInCategory_MIDIEffect` (`0x00010000`)** (pure MIDI tracks still lack insert slots!). Even as a `MIDIEffect`, Pro Tools requires placeholder audio stems (`Mono->Mono`, `Stereo->Stereo`, etc.) matching the Instrument track width, with audio passed straight through untouched. | Register `AAX_ePlugInCategory_MIDIEffect` with Mono & Stereo (and common surround) passthrough components, LocalInput + LocalOutput MIDI nodes, and `memcpy`/`memmove` audio passthrough (`out[c] = in[c]`) while calling `blood_dsp_v1_process()` with `audio_input_count = 0, audio_output_count = 0`. |
| **HDX / AAX DSP (TI C6x)** | All plugins | `AAX_eProperty_PlugInID_TI` targets Texas Instruments TMS320C6x DSP chips via TI Code Composer Studio with strict static memory/cycle budgets. | **Explicitly out of scope.** Blood targets ARM64/x86_64/WASM only; never emit `PlugInID_TI`. |

### 3.4 4-Character `AAX_CTypeID` Rules & Deterministic Derivation

Pro Tools persists three 32-bit big-endian FourCC codes (`AAX_CTypeID`) in every `.ptx` session file:
1. **`AAX_eProperty_ManufacturerID`**: Developer's Avid-registered 4-char code — maps directly from `plugin.json`'s existing `auv2_manufacturer` (e.g., `'BlDs'`).
2. **`AAX_eProperty_ProductID`**: Product 4-char code — maps directly from `plugin.json`'s existing `auv2_subt` (e.g., `'Awkt'`, `'Trnq'`, `'N9o9'`, `'BlSu'`).
3. **`AAX_eProperty_PlugInID_Native` & `AAX_eProperty_PlugInID_AudioSuite`**: **MUST be globally unique across EVERY `ProcessProc` registered within an `AAX_IEffectDescriptor`** (every stem combination `1->1`, `1->2`, `2->2`, plus each AudioSuite variant requires its own distinct 4-char ID!).

**Strict Avid `AAX_CTypeID` Invariants (`AAX.h:379–382`, `AAX_Properties.h:122–156`):**
- Never `0` (`kAAX_TypeID_Undefined`).
- **Never start with `'AX'` (`0x4158____`)** — reserved exclusively for Avid internal IDs.
- Printable ASCII (`0x20..0x7E`) recommended so IDs serialize cleanly into `<Plugin manID='...' prodID='...' plugID='...'>` XML attributes without XML escaping hazards (avoid `'`, `"`, `<`, `>`, `&`).
- **Immutable once shipped:** Changing a `PlugInID` breaks recall of every existing Pro Tools session using that plugin.

**Recommended Blood DSP ID Scheme (Deterministic + Manifest-Overridable):**
- **Optional manifest block in `plugin.json`:**
  ```json
  "aax": {
    "manufacturer": "BlDs",
    "product": "BlSu",
    "audiosuite": true,
    "category": "Harmonic",
    "stem_ids": {
      "2x2": "BS22",
      "1x2": "BS12",
      "2x2_as": "BS2A",
      "1x2_as": "BS1A"
    }
  }
  ```
- **Deterministic fallback when `"aax"` is omitted:**
  - `manufacturer = plugin.auv2_manufacturer`, `product = plugin.auv2_subt`.
  - For each stem key `K` (e.g., `"native:1x1"`, `"native:1x2"`, `"native:2x2"`, `"as:2x2"`), hash `"${plugin.id}:${K}"` with FNV-1a 32-bit, map 4×6-bit slices onto a safe 64-char alphanumeric alphabet (`0-9A-Za-z_-`, zero XML-unsafe chars), and if the first two chars equal `"AX"`, deterministically re-salt with `":noAX"` until `prefix != "AX"`.
  - `blood-dsp gen-meta --check` enforces **100% uniqueness** across all `(manID, prodID, plugID)` tuples in single-plugin and `--suite` manifests (`PathogenSuite`), failing at build time on any collision or reserved `'AX'` prefix.

### 3.5 Parameters, State, Latency, Mixer Meters & MIDI Mapping

| Subsystem | AAX SDK `2.10.0` API | Exact Mapping to `blood_dsp_v1` / `BloodPluginProfile` | Pro Tools Gotchas & Mitigations |
|---|---|---|---|
| **Parameters** | `AAX_CParameter<double>` (continuous) / `<int32_t>` (stepped) / `<bool>` (bypass) in `mParameterManager`; string `AAX_CParamID` (`<= 31` chars + NUL, `kAAX_ParameterIdentifierMaxSize = 32`). | Register each `BloodParamMeta` using its immutable ASCII `symbol` (validated `len <= 31` in `gen-meta --check`; fallback `p<id>` if needed). Custom `BloodAaxTaperDelegate` implements `BloodParamMeta` `min_val`/`max_val`/`exponent`/`is_stepped`; `BloodAaxDisplayDelegate` delegates `ValueToString` / `StringToValue` directly to `blood_dsp_v1_param_format()` / `blood_dsp_v1_param_parse()`. | **Master Bypass:** Always register using **`cDefaultMasterBypassID`** (`"MasterBypassID"`, `AAX_CEffectParameters.cpp:40`) directly rather than querying `GetMasterBypassParameter()` first (which returns `""` before registration!). Map to the plugin's `bypass` param when present (e.g., `Blood Sustain` id `0`), or synthesize a soft-bypass flag handled in `BloodAaxProcessProc` when absent. |
| **Automation Gestures & Highlight** | `TouchParameter(id)` / `ReleaseParameter(id)` on `AAX_CEffectParameters`; **`AAX_IViewContainer::HandleParameterMouseDown` / `Drag` / `Up`**; **`AAX_IEffectGUI::SetControlHighlightInfo(id, isHighlighted, color)`** (`AAX_eHighlightColor_{Red,Blue,Green,Yellow}`). | Wire `BloodClapGuiParamFn` (`GESTURE_BEGIN`→`TouchParameter`, `VALUE`→`SetParameterNormalizedValue`, `GESTURE_END`→`ReleaseParameter`). Forward **Ctrl+Opt+Cmd+click** (macOS) / **Win+Alt+Ctrl+click** (Windows) via `HandleParameterMouseDown` so Pro Tools opens automation lanes / toggles automation enable. Store highlight state from `SetControlHighlightInfo` in the GUI shim to draw Pro Tools' colored automation border around controls. | **API-Name Precision Note:** AAX SDK `2.10.0` has **no** `GetParameterHighlightColor` method; highlight color is pushed asynchronously from Pro Tools into **`AAX_IEffectGUI::SetControlHighlightInfo()`** (verified in `AAX_CEffectGUI.h:134` & `AAX_IACFEffectGUI.h`). |
| **State Serialization** | `GetNumberOfChunks()`, `GetChunkIDFromIndex()`, `GetChunkSize()`, `GetChunk()`, `SetChunk()`, `CompareActiveChunk()`. | Single chunk with 4-char ID **`'BDSP'`** (replacing `AAX_CEffectParameters`'s default `'elck'`). **`GetChunkSize()`** runs `blood_dsp_v1_state_save()` into a mutex-protected `std::vector<uint8_t>` snapshot and returns its exact byte count; **`GetChunk()`** copies that exact cached snapshot into `oChunk->fData` (guaranteeing size equality). **`SetChunk()`** calls `blood_dsp_v1_state_load()` and syncs all AAX parameter values. **`CompareActiveChunk()`** compares against current state (or `blood_dsp_v1_state_serial()` + serialized bytes) to drive Pro Tools' Compare button accurately. | `AAX_SPlugInChunk::fData[1]` is a flexible buffer sized by the host from `GetChunkSize()`; **never re-serialize in `GetChunk()`** (concurrent state edits would change length and corrupt memory or return `AAX_ERROR_INCORRECT_CHUNK_SIZE`). |
| **Latency (PDC)** | Static `AAX_eProperty_LatencyContribution` + dynamic `Controller()->SetSignalLatency(samples)`. | Read `blood_dsp_v1_latency_samples(shared_handle)` in `EffectInit()` and on parameter/mode changes; call `Controller()->SetSignalLatency()`. | Per `AAX_IController.h:183–187`, Pro Tools updates PDC asynchronously and fires `AAX_eNotificationEvent_SignalLatencyChanged`; delay-line transitions (e.g., `Tourniquet` look-ahead `0/2/5 ms`) should remain glitch-free across that notification. |
| **Mixer & GR Meters** | `AAX_IEffectDescriptor::AddMeterDescription(id, name, props)` + `AAX_IComponentDescriptor::AddMeters(fieldIdx, ids, count)`. | For dynamics plugins (e.g., `Tourniquet`), register a gain-reduction meter (`'GRMt'`) with **`AAX_eProperty_Meter_Type = AAX_eMeterType_CLGain`** + **`AAX_eProperty_Meter_Orientation = AAX_eMeterOrientation_TopRight`** (top-down GR bar on Pro Tools mixer + EuCon OLEDs!), plus optional Input/Output peak meters (`_Input`, `_Output`). Read GR from `blood_dsp_v1_gui_get_rt_blob` / dedicated RT meter tap and write linear `0.0..1.0` attenuation into `*context->mMeters[idx]`. | Note: AAX expects **linear** `0.0` (0 dB GR) to `1.0` (full GR) meter tap amplitudes (peak-cleared by Pro Tools each buffer); `AAX_eMeterBallisticType_Host` lets Pro Tools apply native meter ballistics. |
| **MIDI & Transport** | `AAX_IMIDINode` (`LocalInput`, `LocalOutput`, `Transport`), `AAX_CMidiStream`, `AAX_CMidiPacket { mTimestamp, mLength, mData[4] }`. | Incoming `mBuffer[0..mBufferSize-1]` converts to `BLOOD_EVT_MIDI1` (with 4-byte-packet SysEx reassembly into `BLOOD_EVT_MIDI_SYSEX`). `mTransport->GetTransport()` populates `BloodTransportV1` (tempo, meter, playing, sample/tick position, loop). Outgoing `BLOOD_EVT_MIDI1`/`NOTE_ON`/`NOTE_OFF` posts via `mMidiOut->PostMIDIPacket()`. | **Two Hard Pro Tools MIDI Limits:** (1) **MIDI 1.0 wire only** — AAX has **zero native MPE zone negotiation or MIDI 2.0 UMP** (channel-voice MPE passes raw 16-channel MIDI 1.0 if routed; UMP must down-convert). (2) **`AAX_IMIDINode.h:62–70` outgoing whitelist:** Pro Tools only guarantees routing for `NoteOn`, `NoteOff`, `Pitch bend`, `Poly pressure`, `Bank select (CC #0)`, `Program change`, and `Channel pressure` from plugins (arbitrary CCs & SysEx may be dropped by the host — confirming `JT4000Editor` MUST keep routing SysEx via `shims/midi_hw/`!). |

### 3.6 GUI Embedding (`AAX_CEffectGUI` -> `blood_clap_gui_{macos.m,win32.cpp}`)

Blood DSP's existing native Canvas2D GUI adapters (`shims/clap_entry/blood_clap_gui_macos.m` & `shims/clap_entry/blood_clap_gui_win32.cpp`) are **already completely decoupled from CLAP** (taking `shared_handle`, mutex, `param_ids[]`, `BloodClapGuiMidiFn`, `BloodClapGuiParamFn`, `BloodClapGuiContextMenuFn`, and a raw `parent_nsview` / `parent_hwnd`):

- **View Creation & Destruction:**
  - `CreateViewContainer()` checks `GetViewContainerType()`:
    - macOS (`AAX_eViewContainer_Type_NSView`): `blood_clap_gui_mac_create_ex(...)` -> `blood_clap_gui_mac_set_parent(gui, GetViewContainerPtr())` -> `blood_clap_gui_mac_show(gui)`.
    - Windows (`AAX_eViewContainer_Type_HWND`): `blood_clap_gui_win_create_ex(...)` -> `blood_clap_gui_win_set_parent(gui, GetViewContainerPtr())` -> `blood_clap_gui_win_show(gui)`.
  - `DeleteViewContainer()` wraps destruction in `AAX_CAutoreleasePool` (macOS) and calls `blood_clap_gui_{mac,win}_destroy(gui)`. (Note `clap-wrapper`'s destructor fix: clear `SetViewContainer(nullptr)` in `~BloodAaxGui()` so `AAX_CEffectGUI`'s base destructor never invokes virtual `DeleteViewContainer()` during teardown!)
  - Headless plugins (e.g., `Gain` with `has_gui: false`): omit `kAAX_ProcPtrID_Create_EffectGUI` and set **`AAX_eProperty_UsesClientGUI = true`** so Pro Tools automatically renders its native generic slider UI.
- **Coordinate Inversion Trap (`AAX_GUITypes.h:52–69`):**
  `AAX_Point` defines **`float vert` FIRST and `float horz` SECOND** (`AAX_Point(height, width)`!). Both `GetViewSize(AAX_Point *oSize)` and host-initiated/plugin-initiated `GetViewContainer()->SetViewSize(AAX_Point(h, w))` MUST assign `oSize->horz = (float)w; oSize->vert = (float)h;` explicitly to avoid inverted aspect ratios.
- **Windows HiDPI (`AAX SDK 2.10.0`):**
  Override `UpdateScalingFactor(IACFUnknown* vc, float scale)` (guarded by `#if defined(AAX_SDK_2p10p0_REVISION)`) and query `GetViewContainer()->GetScalingFactor(&scale)` on open, propagating `scale` into `blood_clap_gui_win32.cpp`'s Direct2D DPI transform so Pro Tools `2026.11+` renders sharp vector text at 125%–200% scaling without legacy blurry bitmap stretching.
- **Keyboard Focus & Modifier Quirks (macOS & Windows):**
  - **Pro Tools "Keyboard Focus" (`A–Z`) Trap:** Pro Tools relies heavily on single-letter edit shortcuts (`R`/`T` zoom, `B` separate, `Space` transport). `blood_clap_gui_macos.m`'s `imp_gui_keyDown` already invokes `blood_dsp_v1_gui_key()` and forwards unhandled keys (`rc == 0`) up the Cocoa responder chain — **critical rule for AAX:** only return `1` (consumed) when a text field / modal search box is actively focused (`Post`, `Rack`, `JT4000Editor` preset search); never swallow transport/edit keys globally!
  - **Windows Modifier Injection:** Pro Tools intercepts certain modifier transitions before child `HWND`s see them (why JUCE ships `juce_AAX_Modifier_Injector.h`). Query `GetViewContainer()->GetModifiers(&aaxMods)` (`AAX_eModifiers_Shift`, `_Option`/`_Alt`, `_Command`/`_Cntl`, `_Control`/`_WINKEY`) on mouse-down/drag to ensure fine-adjust (`Cmd`/`Ctrl`-drag), reset-to-default (`Opt`/`Alt`-click), and Pro Tools automation-enable (`Ctrl+Opt+Cmd`-click) work identically to native Avid plugins.

### 3.7 Avid `PageTables` XML Schema & Exact Mapping from `plugin.json` `remote_pages[]`

Inspected verbatim from real PeTE-authored shipping AAX PageTable XML files (`iPlug2/Examples/IPlugControls/resources/IPlugControls-Pages.xml`, `sdatkinson/NeuralAmpModelerPlugin/NeuralAmpModeler/resources/NeuralAmpModeler-Pages.xml`) and Avid's `AAX_IPageTable.h` / `AAX_PageTableUtilities.h`:

**Exact XML Structure (PeTE `vers='6.4.0.89'` Schema):**
- Root element: `<PageTables vers='6.4.0.89'>` (ASCII/UTF-8 XML declaration).
- `<PageTableLayouts>`:
  - One `<Plugin manID='...' prodID='...' plugID='...'>` binding **each** registered `(manID, prodID, plugID)` (every stem + AudioSuite ID) to `<Layout>StandardLayout</Layout>` plus `<Desc>...</Desc>`.
  - `<PTLayout name='StandardLayout'>` containing `<PageTable type='...' pgsz='...'>` tables for control surface families:

| Table `type` | `pgsz` | Target Control Surface / Protocol | Slot Element Format | Mapping from Blood DSP `remote_pages[]` |
|---|---|---|---|---|
| **`PgTL`** | **`1`** | **Mandatory baseline generic table** (Pro Tools falls back to raw order if missing/invalid!) | `<Page num='N'><ID>param_id</ID></Page>` | Emit `MasterBypassID` on Page 1, followed by every exposed parameter in registration order (`1` param per page). |
| **`Av18`** | **`24`** (8 cols × 1 row × 3 fields) | **Avid S1 / S3 / Artist Mix / Avid Control / EUCON 8-encoder horizontal strips** | `<Cell row='1' col='1..8' knobID='...' inOutButtonID='' selectButtonID=''/>` | **Exact 1:1 fit with `RemoteControlPage` (8 slots/page)!** Page `k+1` maps `remote_pages[k].param_ids[0..7]` directly to `col='1..8'` `knobID` (empty `""` for `INVALID_PARAM_ID`), plus `<FirstPg cat='...'>0</FirstPg>` category indices. |
| **`Av46`** | **`72`** (4 rows × 6 cols × 3 fields) | **Avid S4 / S6 24-knob console modules** | `<Cell row='1..4' col='1..6' knobID='...' .../>` | Pack consecutive `remote_pages[]` into 24-slot console pages (row-major or 8-slot groups across cols 1–6). |
| **`PcTL`** | **`16`** | **ProControl / VENUE / EUCON 16-slot pages** | `<Page num='N'><ID>...</ID> × 16</Page>` | Pack pairs of consecutive 8-slot `remote_pages[2k]` + `remote_pages[2k+1]` into 16-slot pages (blank `<ID> </ID>` for unused slots). |
| **`MkTL`** | **`8`** | **Mackie HUI (8 encoders/page)** | `<Page num='N'><ID>...</ID> × 8</Page>` | **Exact 1:1 fit with `remote_pages[k].param_ids[0..7]`!** |
| **`HgTL`** | **`8`** | **Command\|8 / Digi 002/003 (8 encoders/page)** | `<Page num='N'><ID>...</ID> × 8</Page>` | Same 1:1 mapping as `MkTL`. |

- `<ControlNamesVariations>`: Supplies short scribble-strip / OLED labels (`<Ctrl ID='...'><name typ='PgTL' sz='4'>...</name><name typ='PgTL' sz='8'>...</name></Ctrl>`) deterministically abbreviated from `BloodParamMeta.name` (preserving words/vowels/numbers for 4-char & 8-char hardware LCDs).
- **Registration in C++:** `effectDescriptor->AddResourceInfo(AAX_eResourceType_PageTable, "<Name>.xml")` (resolved inside `.aaxplugin/Contents/Resources/<Name>.xml`). Pro Tools can also query dynamic pages via `AAX_CEffectParameters::UpdatePageTable(tableType, pageSize, AAX_IPageTable&)` for plugins whose macro bindings change dynamically (e.g., `JT4000Editor` / multitimbral hardware editors).

**Worked Concrete Example — `Awakth` (`examples/awakth/plugin.json`, `remote_pages[0..3]`):**
```xml
<?xml version='1.0' encoding='US-ASCII' standalone='yes'?>
<PageTables vers='6.4.0.89'>
	<PageTableLayouts>
		<Plugin manID='BlDs' prodID='Awkt' plugID='Aw22'>
			<Desc>Blood DSP Awakth 2 -&gt; 2 by Helge Sverre</Desc>
			<Layout>StandardLayout</Layout>
		</Plugin>
		<PTLayout name='StandardLayout'>
			<PageTable type='Av18' pgsz='24'>
				<!-- remote_pages[0]: Perform / Macros & Filter (param_ids: 175,176,177,178,45,46,59,98) -->
				<Page num='1'>
					<Cell row='1' col='1' knobID="macro_1" inOutButtonID="" selectButtonID=""/>
					<Cell row='1' col='2' knobID="macro_2" inOutButtonID="" selectButtonID=""/>
					<Cell row='1' col='3' knobID="macro_3" inOutButtonID="" selectButtonID=""/>
					<Cell row='1' col='4' knobID="macro_4" inOutButtonID="" selectButtonID=""/>
					<Cell row='1' col='5' knobID="flt_cutoff" inOutButtonID="" selectButtonID=""/>
					<Cell row='1' col='6' knobID="flt_reso" inOutButtonID="" selectButtonID=""/>
					<Cell row='1' col='7' knobID="amp_gain" inOutButtonID="" selectButtonID=""/>
					<Cell row='1' col='8' knobID="fx_mix" inOutButtonID="" selectButtonID=""/>
				</Page>
				<!-- remote_pages[1..3] follow as Page num='2..4' -->
			</PageTable>
			<PageTable type='MkTL' pgsz='8'>
				<Page num='1'>
					<ID>macro_1</ID><ID>macro_2</ID><ID>macro_3</ID><ID>macro_4</ID>
					<ID>flt_cutoff</ID><ID>flt_reso</ID><ID>amp_gain</ID><ID>fx_mix</ID>
				</Page>
			</PageTable>
			<PageTable type='PgTL' pgsz='1'>
				<Page num='1'><ID>MasterBypassID</ID></Page>
				<!-- All exposed parameters in exact EffectInit() registration order -->
				<Page num='2'><ID>osc_a1_wave</ID></Page>
				<!-- ... -->
			</PageTable>
		</PTLayout>
	</PageTableLayouts>
	<ControlNamesVariations>
		<Ctrl ID='MasterBypassID'>
			<name typ='PgTL' sz='3'>Byp</name>
			<name typ='PgTL' sz='6'>Bypass</name>
		</Ctrl>
		<Ctrl ID='flt_cutoff'>
			<name typ='PgTL' sz='4'>Cutf</name>
			<name typ='PgTL' sz='8'>Cutoff</name>
		</Ctrl>
	</ControlNamesVariations>
</PageTables>
```

> [!TIP]
> **Automatic Fallback When `remote_pages[]` Is Empty:** Only 2 of Blood DSP's 19 shipping examples (`Awakth`, `JT4000Editor`) define `remote_pages[]` today. For plugins without explicit `remote_pages[]` (e.g., `Tourniquet`, `Blood Sustain`, `NineOhNine`), the generator should auto-group exposed parameters into 8-slot pages by their `BloodParamMeta.module` field (e.g., `Compressor`, `Sidechain`, `Output` for `Tourniquet`) so every Blood DSP plugin still gets ergonomic S1/S4/S6/HUI pages out of the box!

---

## 4. Architecture Decision, Phased Blueprint & Verification Strategy (#26)

### 4.1 Decision Matrix: `clap-wrapper` AAX vs. Direct `shims/aax/blood_aax_shim.cpp`

| Criterion | Option 1: Upgrade `clap-wrapper` (`v0.14.0` → `v0.18.0`/`next`) | Option 2: Direct Thin C++17 `shims/aax/blood_aax_shim.cpp` *(Recommended)* |
|---|---|---|
| **Alignment with Blood DSP Today** | Low — `blood-dsp bundle` already defaults to direct shims (`direct-vst3`, `direct-auv2`, `auv3`, `lv2`), bypassing `clap-wrapper`. | **High** — mirrors `shims/direct_vst3/`, `shims/direct_auv2/`, and `shims/auv3/` directly over `blood_dsp_v1` + `blood_plugin_profile.h` + `blood_clap_gui_*`. |
| **Patch / Maintenance Debt** | High — must rebase 11 existing patches in `shims/clap_wrapper/patches/` onto `next`, then carry 6+ new patches for Sidechain, AuxOut, AudioSuite, Meters, PageTable, Highlight, and HiDPI! | **Minimal** — ~1,300–1,600 LOC self-contained C++17 TU owned cleanly by Blood DSP (proven by `sonore/aax_wrapper.h`'s 1,580 LOC). |
| **`Tourniquet` / `Blood EQ` / `PathogenFx` Sidechain** | Broken in `clap-wrapper` `next` (no `AddSideChainIn`). | **First-class** (mono key → dual-mono Blood sidechain bus). |
| **`NineOhNine` (`0->12` Multi-Out)** | Broken in `clap-wrapper` `next` (no `AddAuxOutputStem`). | **First-class** (Main Stereo + 10 mono Aux Output Stems). |
| **PageTable XML, GR Meters, AudioSuite, Ctrl+Opt+Cmd, Win HiDPI** | All 5 missing in `clap-wrapper` `next`. | **All 5 supported natively** from Day 1. |
| **MIDI I/O Stability** | Still open/untested PR `#726` in `clap-wrapper`. | Direct `AAX_IMIDINode` ↔ `BloodEventV1` translation with explicit unit tests. |
| **MIT License Hygiene** | Must guard `CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES=OFF` so `audiosdk/aax` is never fetched. | **100% MIT-clean BYO-SDK**; zero third-party wrapper dependencies. |

### 4.2 Phased Implementation Blueprint

#### Phase A — MIT-Clean Open-Source CI Foundation (Buildable & Testable Today Without Avid SDK)
1. **Manifest & Metadata Support (`cli/blood_dsp/manifest.blood` + `meta.blood`):**
   - Add optional `"aax"` manifest object (`manufacturer`, `product`, `category`, `audiosuite`, `stem_ids`).
   - Implement deterministic 4-char `AAX_CTypeID` derivation (safe ASCII, zero `'AX'` prefix) + uniqueness/length (`param.symbol <= 31` chars) validation in `blood-dsp gen-meta --check`.
   - Add `blood-dsp gen-meta --emit-aax-pagetable <out.xml>` generating PeTE-conformant `<PageTables vers='6.4.0.89'>` XML (`PgTL`, `Av18`, `Av46`, `PcTL`, `MkTL`, `ControlNamesVariations`) from `remote_pages[]` (or auto-grouped by `module` when omitted).
2. **CLI & Doctor Plumbing (`cli/blood_dsp/bundles.blood` + `scaffold.blood`):**
   - Accept `aax` in `normalize_format_token()` (`--formats aax`) and `--aax-sdk <path>` flag (falling back to `BLOOD_AAX_SDK_DIR` env var; **never** default `default_bundle_formats_csv()` to include `aax` so standard builds stay SDK-free!).
   - Validate `${BLOOD_AAX_SDK_DIR}/Interfaces/AAX.h`, `Interfaces/ACF/acfunknown.h`, `Interfaces/AAX_Exports.cpp`, and `Libs/AAXLibrary/source/AAX_CEffectParameters.cpp`; emit an actionable error when `--formats aax` is requested without a valid SDK or on Linux/Windows-ARM64.
   - Add optional `aax_sdk` check in `blood-dsp doctor` (reports `PASS` with parsed `AAX_SDK_VERSION` when `BLOOD_AAX_SDK_DIR` is valid, `SKIP`/`OPTIONAL` when unset — **never** fails `doctor` when absent).
3. **Open-Source CI Unit Tests:**
   - Pure-Blood tests verifying XML escaping, `PgTL` ordering, `Av18` 8-column mapping on `Awakth` & `JT4000Editor`, module fallback on `Tourniquet`, 4-char ID determinism + `'AX'` rejection + collision rejection, `doctor` behavior with/without `BLOOD_AAX_SDK_DIR`, and `--formats aax` diagnostic error paths.

#### Phase B — Direct BYO-SDK AAX Shim (`shims/aax/`) & End-to-End Pro Tools Bring-Up
1. **`shims/aax/blood_aax_shim.cpp` & `shims/aax/CMakeLists.txt`:**
   - CMake compiles `${BLOOD_AAX_SDK_DIR}/Libs/AAXLibrary/source/*.cpp` (excluding `AAX_Init.cpp` if custom hooks are needed, or including it directly when using standard `GetEffectDescriptions`) with `CMP0091 NEW`, C++17, `-Wno-register`/`/wd5033`.
   - Links `AAX_Exports.cpp` directly into the `.aaxplugin` module target alongside `blood_clap_gui_macos.m` / `blood_clap_gui_win32.cpp` + Blood core library (`lib<slug>_core.a` on `macos-arm64` single-arch, sibling Universal2 `.dylib` on macOS Universal2, sibling `.dll` on Windows `x64`).
   - Wires all features from §3: `1->1`/`1->2`/`2->2`/instrument stems, mono-sidechain fan-out (`Tourniquet`/`Blood EQ`/`PathogenFx`), Aux Output Stems (`NineOhNine`), AudioSuite (`BLOOD_PROCESS_OFFLINE`), `AAX_ePlugInCategory_MIDIEffect` passthrough (`PathogenArp`/`Bloodwork`), `'BDSP'` chunk snapshot, `cDefaultMasterBypassID`, `SetSignalLatency`, `AAX_eMeterType_CLGain` GR meter, `SetControlHighlightInfo` + `HandleParameterMouseDown`, `UpdateScalingFactor` (`#if defined(AAX_SDK_2p10p0_REVISION)`), and `AddResourceInfo(AAX_eResourceType_PageTable, "<Name>.xml")`.
   - Packages macOS `Info.plist` + `PkgInfo` (`TDMwPTul`) + `Contents/Resources/<Name>.xml` and Windows `Contents/x64/<Name>.aaxplugin` + `PlugIn.ico` + `desktop.ini`.
2. **Developer & Signing Documentation (`docs/guides/aax-pro-tools.md`):**
   - Step-by-step guide covering Avid Developer Portal signup, `BLOOD_AAX_SDK_DIR` setup, `dsh` DigiShell validation, Pro Tools Developer Build testing, and PACE `wraptool sign` + Apple notarization / Windows EV code signing outside open-source CI.

### 4.3 Two-Tier Verification Strategy

| Tier | Environment | Concrete Verification Gates |
|---|---|---|
| **Tier 1: Open-Source CI (Every PR, Zero Avid SDK)** | GitHub Actions (`macos`, `linux`, `windows`) | (1) `blood test` unit tests for `PageTables` XML generation (schema well-formedness, `PgTL` completeness, `Av18`/`MkTL`/`PcTL` slot fidelity, XML escaping, `ControlNamesVariations` length bounds); (2) 4-char `AAX_CTypeID` determinism, `'AX'` prohibition, and `--suite` collision rejection; (3) `blood-dsp doctor` reports optional AAX cleanly when unset and parses a mock `AAX_Version.h` when set; (4) `blood-dsp bundle --formats aax` produces clear diagnostics when SDK is missing/incomplete; (5) MIT license audit confirming zero Avid files in repo. |
| **Tier 2: Local / Partner Avid Dev Verification (With `BLOOD_AAX_SDK_DIR`)** | Developer macOS Universal2 + Windows x64 | (1) Build `.aaxplugin` for 5 representative archetypes: **`Gain`** (headless `UsesClientGUI`), **`Tourniquet`** (mono sidechain + CLGain GR meter + look-ahead latency + AudioSuite), **`Blood Sustain`** (`1->2` Mono-to-Stereo + `2->2` + `bypass`), **`NineOhNine`** (`0->12` Aux Output Stems), **`Awakth`** (`0->2` synth + 4 `remote_pages[]` PageTable XML), and **`PathogenArp`** (`AAX_ePlugInCategory_MIDIEffect` on Instrument track); (2) Pass Avid **DigiShell (`dsh`)** `aaxh` + `aaxval` automated compliance suite; (3) Interactive verification in **Pro Tools Developer Build** (automation record/playback, Ctrl+Opt+Cmd highlight, session save/reopen `'BDSP'` chunk, EuCon/Avid Control app PageTable verification, Windows HiDPI scaling on Pro Tools `2026.11+`); (4) Release smoke test with PACE **`wraptool sign`** loading cleanly in **Retail Pro Tools**. |

---

## Primary Sources

- **Avid AAX SDK `2.10.0` (`0x020A`, rev `20210000`, Copyright 2013–2025 Avid Technology, Inc.):**
  - Inspected read-only via `juce-framework/JUCE` `9.0.7` (`modules/juce_audio_plugin_client/AAX/SDK/`): `LICENSE.txt`, `Interfaces/AAX_Version.h`, `Interfaces/AAX.h`, `Interfaces/AAX_Enums.h`, `Interfaces/AAX_Properties.h`, `Interfaces/AAX_GUITypes.h`, `Interfaces/AAX_Exports.cpp`, `Interfaces/AAX_IComponentDescriptor.h`, `Interfaces/AAX_IEffectDescriptor.h`, `Interfaces/AAX_IEffectParameters.h`, `Interfaces/AAX_CEffectParameters.h`, `Libs/AAXLibrary/source/AAX_CEffectParameters.cpp`, `Interfaces/AAX_IController.h`, `Interfaces/AAX_CEffectGUI.h`, `Interfaces/AAX_IViewContainer.h`, `Interfaces/AAX_IMIDINode.h`, `Interfaces/AAX_IPageTable.h`, `Interfaces/AAX_PageTableUtilities.h`, `Utilities/CreatePackage.bat`.
  - Avid Developer Portal & AAX License: https://developer.avid.com/aax
- **`free-audio/clap-wrapper` (`v0.14.0` pinned vs. `v0.15.1`–`v0.18.0` & `next`, MIT):**
  - Releases & branches: https://github.com/free-audio/clap-wrapper/releases
  - AAX wrapper source (`next`): `include/clapwrapper/aax.h`, `cmake/wrap_aax.cmake`, `cmake/aax_Info.plist.in`, `cmake/base_sdks.cmake`, `src/detail/aax/{entry,factory,wrapper,audioconfig,parameter,plugview,process,util}.cpp`
  - Key PRs: [#641](https://github.com/free-audio/clap-wrapper/pull/641), [#672](https://github.com/free-audio/clap-wrapper/pull/672)–[#679](https://github.com/free-audio/clap-wrapper/pull/679), [#694](https://github.com/free-audio/clap-wrapper/pull/694) (*AAX: build on Windows for x64 only*, merged Dec 16, 2026), [#726](https://github.com/free-audio/clap-wrapper/pull/726) (*AAX: fix MIDI input and output*, open Jan 1, 2027).
- **`juce-framework/JUCE` (`v9.0.7`, Dec 7, 2026, AGPLv3/Commercial):**
  - `modules/juce_audio_plugin_client/juce_audio_plugin_client_AAX.cpp`, `juce_audio_plugin_client_AAX.mm`, `AAX/juce_AAX_Modifier_Injector.h`, `extras/Build/CMake/JUCEUtils.cmake` (`juce_set_aax_sdk_path`).
- **`iPlug2/iPlug2` (Zlib):**
  - `IPlug/AAX/{IPlugAAX.cpp,IPlugAAX_Describe.cpp}`, `Scripts/cmake/AAX.cmake`, `Dependencies/IPlug/AAX_SDK/README.md`, `Examples/IPlugControls/resources/IPlugControls-Pages.xml`, `Examples/IPlugEffect/resources/IPlugEffect-Pages.xml`.
- **`sdatkinson/NeuralAmpModelerPlugin` (MIT):**
  - Real PeTE-authored PageTable XML reference: `NeuralAmpModeler/resources/NeuralAmpModeler-Pages.xml`.
- **`SonorieAI/sonore-sdk` (Apache-2.0):**
  - `sdk/include/sonore/aax_wrapper.h`, `sdk/cmake/SonoreSDKHelpers.cmake` (`sonore_add_aax`), `sdk/docs/guides/platforms-and-formats.md`.
- **`Tremus/CPLUG` (MIT):**
  - `README.md` (`"(I'd rather not) Support AAX"`).
- **Blood DSP Repository Baselines (this repository):**
  - [`shims/include/blood_dsp_v1.h`](../../shims/include/blood_dsp_v1.h), [`shims/include/blood_dsp_ui_v1.h`](../../shims/include/blood_dsp_ui_v1.h), [`shims/include/blood_plugin_profile.h`](../../shims/include/blood_plugin_profile.h), [`shims/include/blood_rt_guard.h`](../../shims/include/blood_rt_guard.h), [`shims/clap_entry/blood_clap_gui_macos.h`](../../shims/clap_entry/blood_clap_gui_macos.h), [`shims/clap_entry/blood_clap_gui_win32.h`](../../shims/clap_entry/blood_clap_gui_win32.h), [`shims/clap_wrapper/CMakeLists.txt`](../../shims/clap_wrapper/CMakeLists.txt), [`cli/blood_dsp/meta.blood`](../../cli/blood_dsp/meta.blood), [`cli/blood_dsp/bundles.blood`](../../cli/blood_dsp/bundles.blood), [`cli/blood_dsp/scaffold.blood`](../../cli/blood_dsp/scaffold.blood), [`packages/blood_dsp_params/remote_controls.blood`](../../packages/blood_dsp_params/remote_controls.blood), [`examples/examples.json`](../../examples/examples.json).
