# Pro Tools AAX (Bring-Your-Own-SDK) Guide

Blood DSP supports compiling pure-Blood (`caps: []`) plugins into native **Pro Tools AAX** (`.aaxplugin`) bundles on **macOS** (`arm64` / `x86_64`) and **Windows** (`x64`) using a **Bring-Your-Own-SDK (BYO-SDK)** workflow.

> **MIT-clean boundary:** Blood DSP contains **zero** Avid SDK headers, libraries, binaries, or auto-download hooks. The `aax` target is strictly opt-in (`--formats aax`) and compiles against your local copy of the official Avid AAX SDK (`BLOOD_AAX_SDK_DIR` or `--aax-sdk`).

---

## 1. Supported Platforms & SDK Versions

| Platform | Status | Notes |
| :--- | :--- | :--- |
| **macOS** (`arm64`, `x86_64`) | Supported | Metal GPU / CoreGraphics `NSView` GUI (`BLOOD_AAX_HAS_GUI=1`), ad-hoc codesigned for DigiShell & Pro Tools Developer Build |
| **Windows** (`x64`) | Supported | Direct2D / DirectWrite `HWND` GUI, MSVC (`cl.exe`) or Clang (`clang++`) + `PlugIn.ico` / `desktop.ini` |
| **Linux** | Not supported | Pro Tools does not ship on Linux (`blood-dsp bundle --formats aax` rejects early) |
| **Windows ARM64** | Not supported | Pro Tools AAX on Windows targets `x64` (`Contents/x64/<Name>.aaxplugin`) |

- **Avid AAX SDK:** Verified against **AAX SDK 2.10.0** (compatible with AAX SDK **2.6.1 – 2.10.0**; `UpdateScalingFactor` is guarded by `#if defined(AAX_SDK_2p10p0_REVISION)`).

---

## 2. Obtain & Configure the Avid AAX SDK

1. Download the AAX SDK (`2.6.1`–`2.10.0`) from the Avid Developer Portal ([developer.avid.com/aax](https://developer.avid.com/aax)) under either the Avid AAX SDK License or GPLv3.
2. Unpack it anywhere **outside** your git tree (or under a gitignored directory) so SDK files are never committed.
3. Point Blood DSP at the unpacked root directory (the directory containing `Interfaces/AAX.h` and `Libs/AAXLibrary/source/`):

```sh
# macOS (zsh/bash)
export BLOOD_AAX_SDK_DIR="$HOME/sdks/aax-sdk-2-10-0"

# Windows (PowerShell)
$env:BLOOD_AAX_SDK_DIR = "C:\sdks\aax-sdk-2-10-0"
```

Verify detection with `blood-dsp doctor`:

```sh
blood-dsp doctor
# [PASS] aax_sdk          AAX SDK 2.10.0 (rev 20210000) (/path/to/aax-sdk-2-10-0)
```

When `BLOOD_AAX_SDK_DIR` is unset, `blood-dsp doctor` prints `[SKIP] aax_sdk` and still exits `0`.

---

## 3. Build an `.aaxplugin` Bundle

`aax` is never included in the default `--formats` list so open-source builds stay zero-dependency. Add `aax` explicitly to `--formats`:

```sh
# Build AAX only (uses $BLOOD_AAX_SDK_DIR)
blood-dsp bundle . --formats aax --out-dir dist

# Or pass the SDK path per invocation alongside other formats
blood-dsp bundle . --formats clap,vst3,auv2,lv2,aax --aax-sdk /path/to/aax-sdk-2-10-0 --out-dir dist
```

For multi-plugin suites or custom entry crates, pass `--entry-pkg` (or invoke `direct-aax` directly with a prebuilt staticlib):

```sh
blood-dsp bundle examples/pathogen_suite_entry \
  --entry-pkg pathogen_suite_entry \
  --name "Blood DSP Pathogen Suite" \
  --formats aax --out-dir dist

# Low-level direct packaging from a prebuilt staticlib
blood-dsp direct-aax \
  --manifest path/to/plugin.json \
  --core path/to/libmyplugin_core.a \
  --name "My Plugin" \
  --rt-prefix bloodmyplugin \
  --out-dir dist \
  [--has-gui] [--aax-sdk /path/to/aax-sdk-2-10-0]
```

**Fast incremental builds:** On the first AAX build for a given SDK/compiler/OS tuple, `blood-dsp` compiles and caches Avid's `AAXLibrary` (`Libs/AAXLibrary/source/*.{cpp,mm}` + `Interfaces/ACF/CACFClassFactory.cpp`) into `<sdk_root>/build/cache/aaxlib_<hash>.{a,lib}`. Subsequent plugin builds reuse the cached archive and compile only `shims/aax/blood_aax_shim.cpp` and `Interfaces/AAX_Exports.cpp`.

---

## 4. What the Direct AAX Adapter Provides

Every Blood DSP plugin automatically gets:

- **Strict 7-symbol ACF export surface:** Exports only `ACFRegisterPlugin`, `ACFRegisterComponent`, `ACFGetClassFactory`, `ACFCanUnloadNow`, `ACFStartup`, `ACFShutdown`, and `ACFGetSDKVersion` (`-fvisibility=hidden` + `-Wl,-exported_symbol` on macOS).
- **Zero RT heap allocations:** Preallocated audio/event/SysEx buffers, outer `BloodFtzGuard`, lock-free UI↔RT rings, and trap-safe unstranding.
- **Full stem & multi-plugin support:**
  - Single plugins and multi-plugin suites (`1..16` effects per `.aaxplugin` bundle).
  - Arbitrary input/output stem matrices from `bus_configs[]` (e.g. `1→2` mono-to-stereo and `2→2` stereo).
  - **AudioSuite** offline rendering (`BLOOD_RENDER_OFFLINE` / `BLOOD_PROCESS_OFFLINE`) enabled automatically for single-bus audio effects and disabled automatically for instruments, MIDI FX, and multi-out plugins.
  - **External mono sidechain** (`AddSideChainIn`) fanned out dual-mono into Blood's stereo sidechain bus (`process_stereo_sc`) without modifying plugin DSP.
  - **Aux Output Stems** (`AddAuxOutputStem`) for multi-out instruments (e.g. `NineOhNine` 2-ch main + 10 mono drum stems).
  - **Pro Tools 2024.3+ MIDI FX** (`AAX_ePlugInCategory_MIDIEffect`) with `1→1` and `2→2` transparent audio passthrough plus `LocalInput`/`LocalOutput` MIDI nodes.
- **Pro Tools mixer & automation integration:**
  - Native `cDefaultMasterBypassID` (`MasterBypassID`) wired either to the plugin's own bypass parameter or to a shim-level soft bypass.
  - `CLGain` mixer gain-reduction meter automatically registered on dynamics plugins.
  - Dynamic latency reporting via `SetSignalLatency`.
  - `'BDSP'` chunk serialization + `CompareActiveChunk` dirty-state tracking.
- **Native Canvas2D GUI & Pro Tools shortcuts:**
  - macOS Metal GPU / CoreGraphics `NSView` and Windows Direct2D `HWND` editors via `blood_clap_gui_{macos,win32}`.
  - Automation highlight tracking (`SetControlHighlightInfo`), Pro Tools `Ctrl+Opt+Cmd+Click` / right-click parameter menu forwarding (`HandleParameterMouseDown`), and AAX SDK 2.10 DPI scaling (`UpdateScalingFactor`).

---

## 5. Optional `"aax"` Overrides in `plugin.json`

By default, Blood DSP derives every AAX identifier deterministically from your existing `plugin.json` fields (`auv2_manufacturer`, `auv2_subt`, `id`, `clap_features`, `vst3_features`, `bus_configs[]`). You only need an `"aax"` block if you want to pin custom IDs or override inferred defaults:

```json
{
  "aax": {
    "manufacturer": "BlDs",
    "product": "Trnq",
    "category": "Dynamics",
    "audiosuite": true,
    "gr_meter": true,
    "stem_ids": {
      "2x2": "TQ22",
      "2x2_as": "TQ2A",
      "1x2": "TQ12",
      "1x2_as": "TQ1A"
    }
  }
}
```

| Field | Default | Rules |
| :--- | :--- | :--- |
| `manufacturer` | `auv2_manufacturer` | 4 XML-safe printable ASCII chars; must not start with `'AX'` |
| `product` | `auv2_subt` | 4 XML-safe printable ASCII chars; must not start with `'AX'` |
| `category` | Inferred from `auv2_type` / `clap_features` / `vst3_features` | Pipe-separated `AAX_EPlugInCategory` names: `EQ`, `Dynamics`, `PitchShift`, `Reverb`, `Delay`, `Modulation`, `Harmonic`, `NoiseReduction`, `Dither`, `SoundField`, `HWGenerators`, `SWGenerators`, `Effect`, `MIDIEffect` |
| `audiosuite` | `true` for 1-output audio FX; `false` for instruments, MIDI FX, multi-out | Rejected if `true` with `> 1` output bus |
| `gr_meter` | `true` when `category` includes `Dynamics` | Registers `AAX_eMeterType_CLGain` mixer strip GR meter |
| `stem_ids` | Deterministic collision-free 4-char FNV-1a IDs per `(id, native|audiosuite, stem)` | Keys are `<in>x<out>` and `<in>x<out>_as`; duplicates or `'AX__'` IDs are rejected during validation |

> **Parameter ID limit:** Avid caps AAX parameter identifier strings at 31 bytes (`kAAX_ParameterIdentifierMaxSize = 32` including NUL). `blood-dsp` validates all `params[].symbol` lengths automatically.

---

## 6. PeTE-Conformant `PageTables` XML

Every `.aaxplugin` bundle automatically includes a PeTE-conformant, strictly US-ASCII `Contents/Resources/<Name>.xml` file registered via `AAX_eResourceType_PageTable`:

- Emits control-surface tables for **Avid S1/S3/Control (`Av18`)**, **S4/S6 (`Av46`, `Av48`, `Av81`)**, **ProControl/VENUE (`PcTL`)**, **HUI (`MkTL`)**, **Command|8 (`HgTL`)**, and the mandatory 1-param-per-page automation list **`PgTL`** (`MasterBypassID` followed by all exposed automatable parameters).
- Uses `remote_pages[]` when declared in `plugin.json` (e.g. `examples/awakth/plugin.json`), or automatically groups parameters by `param.module` (8 controls per page).
- Generates abbreviated scribble-strip labels (`4`-char and `8`-char) in `<ControlNamesVariations>`.

To generate or `--check` a plugin's PageTable XML standalone (without needing the Avid SDK):

```sh
blood-dsp gen-meta \
  --manifest path/to/plugin.json \
  --emit-aax-pagetable MyPlugin.xml

# Verify up-to-date in CI
blood-dsp gen-meta \
  --manifest path/to/plugin.json \
  --emit-aax-pagetable MyPlugin.xml --check
```

---

## 7. Testing Unsigned Builds & Signing for Retail Pro Tools

### Local Verification (Unsigned)

1. **Avid DigiShell (`dsh`) + AAX Validator (`aaxval` / `aaxh`):** Download the AAX Validator / DigiShell package from the Avid Developer Portal and run:

```sh
# Remove macOS quarantine attribute after unpacking DigiShell
xattr -dr com.apple.quarantine /path/to/aax-validator-dsh

# Validate Describe metadata, PageTable XML loading, and PgTL automation list
printf 'load_dish aaxval
runtest [test.describe_validation, "/abs/path/MyPlugin.aaxplugin"]
runtest [test.page_table.load, "/abs/path/MyPlugin.aaxplugin"]
runtest [test.page_table.automation_list, "/abs/path/MyPlugin.aaxplugin"]
quit
' | /path/to/CommandLineTools/dsh

# Host-level load, instantiate, parameter dump, PageTable check, and 'BDSP' chunk inspect
printf 'load_dish aaxh
loadpi "/abs/path/MyPlugin.aaxplugin"
listeffects 0
listtypes 0
getpagetabletypes [0, 0]
instantiate [0, 0]
listparameters [0, 0]
getchunkinfo [0, 0]
uninstantiate [0, 0]
quit
' | /path/to/CommandLineTools/dsh
```

2. **Pro Tools Developer Build:** Retail Pro Tools rejects unsigned AAX binaries, whereas **Pro Tools Developer Build** (available through the Avid Developer Portal) loads unsigned `.aaxplugin` bundles from `/Library/Application Support/Avid/Audio/Plug-Ins/` (macOS) or `C:\Program Files\Common Files\Avid\Audio\Plug-Ins\` (Windows) for interactive GUI and session testing.

3. **In-process ABI & RT Zero-Allocation Harness:** Framework developers can also compile and run [`scripts/verify/aax_mock_host.cpp`](../scripts/verify/aax_mock_host.cpp) against any built `.aaxplugin` to exercise `ACFStartup` → `GetEffectDescriptions` → `EffectParameters` → `'BDSP'` chunk round-trip → 64-block `ProcessProc` under a macOS `malloc_logger` zero-allocation spy, sidechain, `CLGain` GR meter, Aux Output Stems, MIDI FX output, AudioSuite offline mode, and `ACFCanUnloadNow`:

```sh
AAXLIB=$(ls build/cache/aaxlib_*.a | head -n 1)
clang++ -std=c++17 -O2 -I"$BLOOD_AAX_SDK_DIR/Interfaces" -I"$BLOOD_AAX_SDK_DIR/Interfaces/ACF" \
  scripts/verify/aax_mock_host.cpp "$AAXLIB" -framework Foundation -o build/aax_mock_host
./build/aax_mock_host "dist/MyPlugin.aaxplugin" --expect-effects 1 --expect-audiosuite
```

### Signing for Retail Pro Tools (PACE Eden)

Retail Pro Tools requires every `.aaxplugin` bundle to be digitally signed with **PACE Anti-Piracy's `wraptool`** (Eden signing tools, provisioned via your Avid/PACE developer account):

- **macOS signing order (critical):**
  1. Sign with PACE `wraptool sign` (embeds the PACE digital signature and Apple Developer ID signature in a single step — **do not** run `codesign --force` after `wraptool sign` or the PACE signature will be invalidated).
  2. Notarize the signed bundle or `.pkg`/`.dmg` with `xcrun notarytool submit` and staple with `xcrun stapler staple`.
- **Windows signing:**
  1. Sign the `.aaxplugin` bundle via `wraptool sign` with your Authenticode certificate and RFC 3161 timestamp server so both PACE and Windows Authenticode signatures stay intact.
