# Rack: modular sandbox design and specification

A VCV-Rack-style modular synth sandbox, 1440 × 860, in two skins that share one codebase. Exported from the Claude design canvas
<https://claude.ai/artifact/JqpmrdkUoNyYCiqzwfN3K5> (pages "Bloody Rack" and "Rack spec").

| File | Content |
|---|---|
| `rack-system.md` | System spec: signal standards, rack geometry, cable model, evaluation order and feedback, transport and clock, keyboard and MIDI, skins, patch file format, mount/eject, module picker. Start here. |
| `modules-core.md` | Shared DSP definitions S1–S10 and one spec per core module (14). |
| `modules-extended.md` | Shared definitions X1–X8 and one spec per extended module (24). |
| `modules-additions.md` | One spec per module added after the mock-ups (9): MULT 2X4, METER, COMPARE, MUTES, EUCLID and the 2 HP filters COMB, TWIN, FORM, RASP. |
| `modules-additions-2.md` | One spec per module of the second added set (8): LAG, COIN, SHIFT REG, FREQ SHIFT, CHAOS, CELLS, EKG, BOUNCE. |
| `rack_catalogue.json` | All 55 module types as data: names per skin, category, HP, controls, inputs, outputs. The first 38 were generated from the mock-up; the last 17 carry their panel layout here (`xy`, `cell`) because the mock-ups do not draw them. |
| `BloodyRack.dc.html` | UI mock-up, blood skin. |
| `ClassicRack.dc.html` | UI mock-up, realistic skin. Differs from the blood file in three lines (title, default skin prop, `SKIN` constant). |
| `preview-BloodyRack.png`, `preview-ClassicRack.png`, `preview-picker.png` | Static renders of the default rack in each skin and of the module picker. |

## Module spec template

Every module section has: Purpose, Controls (with exact mapping formulas), Inputs, Outputs, Algorithm (numbered per-sample steps with every state variable and constant), Display, Edge cases. Choices the mock-up left open are marked "(design decision)".

## Status

- Control and jack lists in the specs were checked by script against the mock-up data: ids, labels, ranges, defaults and units match for all 38 modules.
- The DSP has not been reviewed, built or listened to. Treat constants as starting values.
- The mock-up is thinner than the spec: clock, reset and several CV inputs on the extended modules are decorative there, and only the random sequencer advances on RUN.
- The `.dc.html` files load `./support.js` from the canvas runtime, so they do not render when opened from disk. View them at the link above or use the previews. The previews are static renders made outside the canvas.
- The canvas also holds the specs as 45 browsable pages; they are generated from the three markdown files here and are not exported.
