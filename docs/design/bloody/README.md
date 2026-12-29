# Bloody: synth UI design

Two concepts for a standalone blood-themed synth plugin, 1280 × 760, exported from the Claude design canvas
<https://claude.ai/artifact/JqpmrdkUoNyYCiqzwfN3K5> (page "Bloody synth").

| File | Content |
|---|---|
| `SPEC.md` | Bloody B: signal flow, per-stage algorithms and formulas, global rules, angiogram bindings, control geometry, all 51 parameters. Start here. |
| `BloodyCirculation.dc.html` | **Bloody B, the current direction.** The synth as a circulatory loop: heart, blood vial, vessel, clot, bleed, vein return, oxygen, with a live angiogram strip. |
| `preview-BloodyCirculation.png` | Static render of Bloody B at 2×. |
| `BloodySpecEngine.dc.html`, `BloodySpecParams.dc.html` | The spec as canvas artboards (same data as `SPEC.md`). |
| `Bloody.dc.html` | Bloody A, the earlier conventional layout: two wavetable oscillators, filter, mod matrix, FX rack. Kept for comparison; it has no spec. |
| `preview-Bloody.png` | Static render of Bloody A at 2×. |
| `canvas.json` | Artboard index for the whole canvas (also lists the JT-4000 artboards in `../jt4000-editor`). |

## Reading the `.dc.html` files

- They load `./support.js` from the canvas runtime, so they do not render when opened from disk. View them at the link above, or use the PNG previews.
- `<x-dc>` holds the markup; `{{ name }}` holes are filled by `renderVals()` in the `<script type="text/x-dc">` block.
- In `BloodyCirculation.dc.html`: `M` holds the module rects relative to the faceplate at (8, 90); `P` lists every parameter; `KN` and `SG` place dials and label buttons; `frame`, `stack`, `ecg`, `o2P`, `clotP`, `outP` and `vcfP` generate the drawn curves.

## Caveats

- The previews are static renders made outside the canvas: no animation, default preset.
- Preset values are seeded placeholders; only `ARTERIAL` is hand-set.
- The formulas inside the artboard that draw waveforms and curves are illustrations, not DSP.
