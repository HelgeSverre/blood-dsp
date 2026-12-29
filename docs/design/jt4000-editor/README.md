# JT-4000 Micro editor & librarian: UI design

Design for the 1280 × 760 plugin window, exported from the Claude design canvas
<https://claude.ai/artifact/JqpmrdkUoNyYCiqzwfN3K5>. Brief: `prompt.md` in the repo root.

| File | Content |
|---|---|
| `SPEC.md` | Colour tokens, type, component geometry, panel bounds, per-control coordinates, CC and preset-byte map. Start here. |
| `Main.dc.html` | Editor artboard: markup, CSS and the logic that computes every control position, arc, curve and checksum. |
| `CommitModal.dc.html` | Guided `SETTINGS → SYSEX RECEIVE` commit modal, 560 × 440, centred at (360, 160). |
| `SpecTokens.dc.html`, `SpecLayout.dc.html` | The spec tables as artboards (same data as `SPEC.md`). |
| `canvas.json` | Artboard index and frame sizes. |

## Reading the `.dc.html` files

- They load `./support.js` from the canvas runtime, so they do not render when opened from disk. View them at the link above; read them here as source.
- `<x-dc>` holds the markup; `{{ name }}` holes are filled by `renderVals()` in the `<script type="text/x-dc">` block.
- In `Main.dc.html`, `M` holds the module rects relative to the faceplate at (8, 90); `KN`, `FD` and `SG` place knobs, faders and segment buttons inside them.
- `arcP`, `wave`, `vcfP` and `adsr` generate the knob arc, scope, filter-response and envelope paths; `bytes` and `cs` build the 64-byte preset and its 7-bit checksum.

## Mock data

- Slot 01 FATSAW carries the values dumped from hardware. All other patch values, and the 8 `USER` patches, are seeded placeholders.
- The VCF curve's cutoff-to-frequency mapping is schematic.
