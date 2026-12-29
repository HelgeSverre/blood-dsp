# Legacy DPF Migration Policy (Portfolio Ports M2–M5)

This document defines the explicit migration policy for porting Helge Sverre's existing C++/DPF plugins (`Reverberb`, `ThreeOhThree`, `PathogenFx`, `PathogenArp`, `NineOhNine`, `Spectral Afterimage`, and `Awakth`) to **Blood DSP**.

Every ported plugin MUST explicitly declare one of two strategies before cutting a production release:

1. **Side-by-Side Identity** (default for framework benchmarks, breaking bus changes, or major v2 redesigns)
2. **Compatible In-Place Replacement** (for drop-in v1 upgrades that reopen existing DAW sessions without losing automation or presets)

---

## 1. Decision Matrix

| Mode | Host IDs (CLAP ID, VST3 CID, AU FourCC, LV2 URI) | Parameter IDs / Symbols / Curves | State Decoding Order | When to Choose |
|---|---|---|---|---|
| **Side-by-Side Identity** | Fresh Blood DSP namespace (`com.helgesverre.blood-dsp.*`, AU manufacturer `BlDs`, LV2 `https://helge.audio/plugins/blood-dsp-*`) | Free to refine layout, units, scaling, or bus topology | Native `BDSP` CRC-32 framed binary only | Reference benchmarks (`examples/reverberb`, `examples/threeohthree`), bus-count upgrades (e.g., AUv2 `0→2` to `0→12`), or major v2 releases where users keep old sessions untouched |
| **Compatible In-Place Replacement** | **Frozen identically** to original DPF `DistrhoPluginInfo.h` (exact CLAP ID, VST3 16-byte FUID, AU `type/subt/manu`, LV2 URI) | **Frozen identically**: numeric `param_id`, LV2 `lv2:symbol`, `[min, max]`, default, and normalized curve (`linear` vs `log`) MUST NOT drift | **Pre-`BDSP` legacy DPF decoder first**, falling back only when magic != `"BDSP"` | Drop-in replacement releases where DAW projects saved against the DPF build must reopen bit-accurately |

---

## 2. Portfolio Decisions (M2–M5)

| Plugin | Original DPF Identity | M2–M5 Blood DSP Reference Status | Recommended Production Migration Path |
|---|---|---|---|
| **Reverberb** | CLAP `no.helgesverre.reverberb.dpf`, AU `aufx`/`Rvrb`/`Hlgs`, LV2 `https://helgesver.re/plugins/reverberb`, 36 params + `snapshot-count` state key | **Side-by-Side** (`com.helgesverre.blood-dsp.reverberb`, AU `aufx`/`Rvrb`/`BlDs`, LV2 `https://helge.audio/plugins/blood-dsp-reverberb`) | Ready for **In-Place Replacement** once `snapshot-count` string state key + original DPF IDs are opted in via `--legacy-dpf-id`; DSP null parity already verified (`-154.8 dBFS` default, `-136.9 dBFS` 3-bank morph, `-107.0 dBFS` freeze) |
| **ThreeOhThree** | CLAP `no.helgesverre.threeohthree`, AU `aumu`/`T303`/`Hlgs`, LV2 `https://helgesver.re/plugins/threeohthree`, 12 params + 85-byte `v1` `pattern` state key | **Side-by-Side** (`com.helgesverre.blood-dsp.threeohthree`, AU `aumu`/`303B`/`BlDs`, LV2 `https://helge.audio/plugins/blood-dsp-threeohthree`) | Ready for **In-Place Replacement**: all 12 parameter ranges/curves (`Cutoff`/`Decay`/`Slide Time` log) and 85-byte `v1` ASCII pattern codec match `Pattern.hpp` byte-for-byte; DSP null parity verified (`-160.9 dBFS` saw + transpose, `-97.9 dBFS` square squelch) |
| **PathogenFx / PathogenArp** (M3) | Separate DPF binaries (`PathogenFx`, `PathogenArp`) | **Side-by-Side** unified multi-plugin `--suite` bundle | Side-by-side recommended (introduces AUv2 `4→2` sidechain and `0→0` `aumi` MIDI effect) |
| **NineOhNine** (M4) | DPF `NineOhNine` (`0→12` VST3/CLAP/LV2, `0→2` AUv2 hack `NineOhNineStereo`) | **In-Place Replacement** for VST3/CLAP/LV2; **Side-by-Side** for `0→12` AUv2 | Must run pre-`BDSP` legacy DPF decoder verified against saved DAW session fixtures with non-default patterns, mutes, and automation |
| **Spectral Afterimage** (M4) | DPF `SpectralAfterimage` (broken out-of-process due to `DIRECT_ACCESS`) | **In-Place Replacement** | Replaces direct-access UI with out-of-process `TripleBuffer` + `CommandChannel` while keeping parameter IDs frozen |
| **Awakth** (M5) | DPF `Awakth` (189 params, 47 presets) | **In-Place Replacement** | Freeze all 189 parameter IDs, symbols, and log/skew curves; add CLAP poly-mod, MPE, and MIDI 2.0 UMP non-destructively |

---

## 3. Contract for Compatible In-Place Replacements

Any plugin opting into **Compatible In-Place Replacement** MUST satisfy all five invariants:

1. **Frozen Host Identity:** Keep exact original CLAP `id`, VST3 16-byte component `FUID` (verified against DPF's `d_cconst` hash), AUv2 `type/subt/manu`, and LV2 plugin URI + port indices/symbols.
2. **Frozen Normalized Automation Curves:** DAW automation lanes store normalized `[0, 1]` values (VST3/AU) or plain values (CLAP/LV2). Changing a parameter from `.Linear` to `.Logarithmic` or changing `[min, max]` silently corrupts existing project automation and is strictly forbidden.
3. **Pre-`BDSP` State Decoder Ordering:**
   - `blood_dsp_v1_state_load` inspects the first 4 bytes of the incoming host stream:
     - If magic == `"BDSP"`, validate the CRC-32 frame and decode the versioned Blood DSP payload.
     - Otherwise, dispatch to the plugin's pure-Blood `decode_legacy_dpf_state(bytes)` parser (handling DPF's key-value string maps such as `snapshot-count` or `v1` 85-byte `pattern` strings, plus DPF VST3/CLAP parameter chunks).
   - **Atomic Failure Safety:** Validate the entire legacy payload into a temporary buffer *before* mutating `ParamStore` or pattern state. If conversion fails, return `BLOOD_ERR_CORRUPT` and leave live plugin state untouched.
   - **Resave Upgrade:** Subsequent `blood_dsp_v1_state_save` always writes clean CRC-32 `"BDSP"` frames so reopened projects upgrade automatically on save.
4. **Golden Session Fixture Verification:** Maintain at least one real saved project/state blob captured from the original C++/DPF build (containing non-default parameter values, custom patterns/banks, and automation) and assert round-trip parameter equality + null WAV residual `< -90 dBFS` in CI.
5. **No Silent Feature Regression:** Never strip an existing format capability (e.g., AUv2 channel count, MIDI input, or state persistence) when switching an in-place plugin to Blood DSP.
