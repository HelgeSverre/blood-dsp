# Bloody Rack: system specification

Status: implementation specification, version 1, reconciled with the final UI mock-up.
Companion files: `modules-core.md` (the 14 core modules) and `modules-extended.md` (the 24 further module types).
Source of the control, jack, layout and behaviour data: the UI mock-up `BloodyRack.dc.html` (`ClassicRack.dc.html` is the same file with the other default skin) and the catalogue generated from it, `rack_catalogue.json`. Where this document fixes something the mock-up leaves open, the text is marked "(design decision)".

Contents

1. Terms
2. Signal standards
3. Engine model and per-sample safety
4. Rack geometry
5. Controls and parameter smoothing
6. Cables: model, gestures, drawing
7. Evaluation order and feedback
8. Transport and clock
9. Header utilities
10. Keyboard, wheels and MIDI
11. Displays
12. Skins
13. Patch serialisation
14. Mounting and ejecting modules
15. Module picker

---

## 1. Terms

| Term | Meaning |
|---|---|
| fs | Host sample rate in Hz. Supported range 44 100 to 192 000 Hz. |
| Sample | One engine step. Every mounted module is evaluated exactly once per sample. |
| Module type | One of the 55 module designs (type id `pu`, `ar`, ...; section 13.3). |
| Module instance | A mounted module. Version 1 allows **one instance per module type**, so the instance id equals the type id. |
| Jack | An input or output socket. Addressed as `moduleId.jackId`, for example `ar.saw`. |
| Cable | A directed mono connection from one output jack to one input jack. |
| Rack position | The pair (row, hp0) of a module's left edge. Position A is lower than B when A.row < B.row, or the rows are equal and A.hp0 < B.hp0. |
| Gap | A maximal run of free HP in a row. |
| Panel value | The value of a control in the units printed on the panel (for a knob: the number in its readout). |
| u | A knob's normalised value: u = (panel value − min) / (max − min), in 0…1. |
| Skin | One of two visual presentations of the same rack, `blood` or `classic` (section 12). |

Module names in this document are the `blood` skin names. Section 12 gives the `classic` names.

## 2. Signal standards

All signals are real numbers in volts. There is no separate "audio" and "control" rate: every signal has one value per sample.

| Signal | Nominal range | Notes |
|---|---|---|
| Audio | −5 … +5 V | Sums and resonances can exceed this; see the hard limit below. |
| Bipolar CV (LFO, bipolar modulation) | −5 … +5 V | |
| Unipolar CV (envelopes, random level, velocity) | 0 … +10 V | |
| Pitch | 1 V per octave | 0 V = C4 = 261.626 Hz. MIDI note n maps to (n − 60) / 12 V. f = 261.626 Hz · 2^V. |
| Gate | 0 V low, +10 V high | |
| Trigger | 0 V idle, +10 V for 1 ms | Pulse length in samples: N_trig = ceil(0.001 · fs). |
| Clock | 0 V low, +10 V high, 50 % duty | See section 8. |

Rules that apply to every module:

1. **Output limit.** Every output jack value is hard-limited: out = clamp(out, −12 V, +12 V). This is the last operation on every output.
2. **Gate, trigger and clock inputs** use a Schmitt trigger with one boolean state h per input, initial value false: h becomes true when the input voltage rises above 2.0 V; h becomes false when it falls below 1.0 V; otherwise h keeps its value. A "rising edge" is the sample on which h changes from false to true.
3. **Unpatched inputs** read 0 V, unless the module specification gives a normalled value.
4. **Default knob + CV rule.** For a parameter with a normalised knob value u and a CV input of V volts: p = clamp(u + V / 10, 0, 1). 10 V sweeps the full range. If the module has an attenuator knob for that input, V is multiplied by the attenuator value first. Pitch-type inputs add volts to the pitch sum instead.
5. **Mono cables.** A cable carries one signal. Stereo modules have separate L and R jacks.

### 2.1 Jack signal types

Every jack carries one of five type codes. The codes are labels for people: they decide the cable colour (section 12.3) and nothing else. Any output can be patched to any input, whatever the types.

| Code | Catalogue name | Meaning |
|---|---|---|
| `a` | audio | audio |
| `p` | pitch | 1 V/octave pitch |
| `m` | cv | modulation CV |
| `g` | gate | gate or trigger |
| `c` | clock | clock |

- Every **output** states its type in the mock-up data. `pu.clk` (PULSE CLOCK) is typed **clock** (`c`), not gate; the clock divider outputs of the extended set are the other clock-typed outputs.
- An **input** takes the type stated in the mock-up data; when none is stated, the type is derived from the jack label by the first matching rule: label contains "OCT" or "PITCH" → `p`; contains "CLOCK" → `c`; contains "GATE", "TRIG", "STRIKE", "RESET", "FREEZE" or "WRITE" → `g`; starts with "IN" → `a`; otherwise `m`. The types listed in the module tables and in the catalogue are the result of this rule.
- A cable takes the colour of its **source output's** type. Input types never colour anything; they are documentation and assistive-technology text only.

## 3. Engine model and per-sample safety

### 3.1 Processing model

- The engine processes host audio blocks. Inside a block it runs a per-sample loop; in each sample it evaluates every mounted module once, in the order defined in section 7.
- A module evaluation reads its input values, advances its state by one sample and writes its output values. An input value is the current-sample value of the connected output, or the previous-sample value when the cable is marked delayed (section 7).
- The host output for the sample is produced by DRAIN. With DRAIN ejected the host output is silence.
- The engine has no host audio input in version 1 (design decision).

### 3.2 Threads and atomic changes

- The UI thread never touches DSP state. It sends commands (set parameter, add cable, remove cable, mount, eject, load patch, transport, note and wheel events) through a lock-free single-producer single-consumer queue.
- The audio thread drains the queue at the start of each host block. Commands therefore take effect on a block boundary; "next sample" in this specification means "the first sample of the next block".
- Graph changes (cables, mounts, ejects) are applied as one atomic swap of the evaluation plan. Memory for a newly mounted module is allocated on the UI thread before the swap; memory of an ejected module is released on the UI thread after the swap. The audio thread never allocates.

### 3.3 Per-sample safety rules

1. **Output limit**: rule 1 of section 2.
2. **NaN and infinity.** After a module is evaluated, each of its outputs is tested. If any output is NaN or ±infinity: all DSP state of that module is reset to the initial values given in its specification (buffers cleared, filters cleared, phases to their initial values, random generators re-seeded), all its outputs are set to 0 V for that sample, and its parameter smoothers keep their current values. The module continues normally on the next sample.
3. **Denormals.** The audio thread runs with flush-to-zero and denormals-are-zero enabled. On platforms without those modes every recursive filter state and delay-line write adds the constant 1e−18 (design decision).
4. **Frequency limits.** Every oscillator and filter clamps its frequency to the limits stated in its module specification; none exceeds 0.45 · fs.
5. **Delay reads.** Every fractional delay read is clamped so that all samples used by the interpolator lie inside the buffer and behind the write position.
6. **Host output.** The final host sample is clamp(x, −1.0, +1.0).
7. **Sample-rate change.** When fs changes, every mounted module is re-initialised (state reset as in rule 2, buffers re-allocated for the new fs). Parameters and cables are kept.

## 4. Rack geometry

All sizes are CSS pixels on a fixed 1440 × 860 canvas, exactly as in the mock-up.

### 4.1 Frame

| Item | Value |
|---|---|
| HP unit | 1 HP = 14 px wide |
| Rows | 2 populated rows (row 0 on top, row 1 below) |
| Row capacity | 100 HP = 1400 px |
| Header | y 0 … 52 |
| Row frame | x 8, width 1424, height 358; row 0 at y 56, row 1 at y 418 |
| Cheeks | 12 px wide strips at the left and right end of each row frame |
| Rails | Two per row, 18 px high, 1400 px wide, starting at x 20; one flush with the top of the row frame, one flush with the bottom. One mounting hole per HP: 14 px pitch, hole centre 7 px from the left edge of each HP, vertically centred in the rail, radius 2.6 px. |
| Module origin | x = 20 + 14 · hp0, y = 60 (row 0) or 422 (row 1) |
| Module panel | width 14 · HP, height 350 px (the panel covers both rails) |
| Bottom area, keyboard shown | Keyboard bed: x 8, y 780, width 1424, height 74 (section 10.2) |
| Bottom area, keyboard hidden | A third, unpopulated rail frame at x 8, y 780, width 1424, height 46 (one rail at its top, cheeks, the texts "ROW 3 · UNPOPULATED · CABLE STORAGE" and "100 HP"), and below it a status strip at x 8, y 830, width 1424, height 24 (section 9). Nothing can be mounted in the third rail. |

### 4.2 Gaps

For each row, sort the mounted modules by hp0 and walk from HP 0 to HP 100: every stretch not covered by a module is one gap {row, hp0, hp}. Gaps are listed row 0 first, left to right, then row 1, left to right. This order is the "first gap" order used by the picker.

Each gap is drawn as:

- a dashed outline at x + 3, y + 22, width 14 · hp − 6, height 306 (x, y = the origin a module at that hp0 would have);
- the text "<hp> HP FREE" inside the outline, only when the gap is at least 6 HP wide;
- a round "+" button, 22 px, centred horizontally in the gap at y + 164 (its top edge), 50 % opaque until hovered or focused. Its accessible name is "Add a module to row <row + 1>, <hp> HP free". Pressing it opens the module picker targeted at this gap (section 15).

### 4.3 Panel-internal layout

Coordinates are relative to the module origin.

| Item | Position |
|---|---|
| Title | centred. Top 4 px, 12 px type, for modules wider than 4 HP; top 15 px, 10 px type, for 4 HP modules; hidden on 2 HP modules. The type size shrinks in 0.5 px steps down to 8 px so that long names fit. |
| Subtitle | centred, top 19 px; shown only on modules of 8 HP and wider |
| Rule line | y 33, inset 8 px; shown with the subtitle |
| Panel screws | four at the corners; 2 HP modules show one, top centre |
| Standard display | x 8, y 38, width 14 · HP − 16, height 54 (modules marked "hasDisplay" in the catalogue) |
| Selector row | y 97 (y 196 for `mu.scale`), button height 20, first button at x 8, 4 px gap between buttons |
| Toggle (lamp + label) | 22 px lamp; module-specific x, y (most at x 10, y 96) |
| Stepper | "−" and "+" buttons (18 px) with a text tag between them showing the current option |
| Knob rows | cell tops at y 122 and y 183 (BODY and the 4 HP modules use y 44 and y 105); a cell is label, knob, readout stacked |
| Knob centre x | 28 + 56 · column (standard cell width 56 px); narrow knobs use 42 px cells with centres 21 + 42 · column |
| Knob diameter | 34 px; "big" knobs 46 px; knobs flagged as trimmers are drawn at 24 px in the classic skin only. The flags are visual and do not change behaviour. |
| Jack centre x | 28 + 56 · column; on modules of 4 HP or less: the panel centre (width / 2) |
| Jack centre y | 272 + 42 · row. Rows 0 and 1 are the bottom pair. Negative rows stack upward (row −1 at y 230, row −4 at y 104). DRAIN's three inputs use row 0.5. |
| Jack well | x 4, top = 243 + 42 · min(0, lowest jack row), bottom at y 333; not drawn on modules without jacks |
| Jack cell | 48 × 40 px: 10 px label above a 26 px socket. Outputs sit on a light plate. |
| Bottom strip | centred, 12 px high, 2 px above the panel's bottom edge: the text "<HP> HP" (only on modules wider than 4 HP) followed by the **eject tab**, a 16 × 12 px button with an eject glyph, present on every panel including blanks (section 14.2). |

### 4.4 Default rack

Row 0: PULSE at hp0 0, ARTERY 8, PLATELET 20, MARROW 36, VESSEL 48, BODY 60, CLOT 68, LEECH 80; gap 92…99 (8 HP).
Row 1: OXYGEN 0, TIDE 12, MUTATION 20, SUTURE 36; gap 48…59 (12 HP); BLEED 60, DRAIN 72.

## 5. Controls and parameter smoothing

### 5.1 Control kinds

| Kind | Behaviour | Stored value |
|---|---|---|
| Knob | Continuous control with min, max, default and unit. The UI moves it in steps of 1 panel unit. | number |
| Stepped knob | A knob whose value is used as an integer (octave, divisions, step count). The catalogue lists these as kind "knob"; the module specifications say which knobs are stepped. | integer |
| Selector | A row of 3 or 4 mutually exclusive buttons. | index, 0-based |
| Stepper | "−" and "+" buttons that move through a list and wrap around at both ends. | index, 0-based |
| Toggle | On/off lamp button. | boolean |

### 5.2 Knob gestures (as in the mock-up)

- Vertical drag: a drag of 140 px upward moves the knob from min to max. With Shift held the drag speed is multiplied by 0.25.
- Arrow Up or Right: +1 panel unit. Arrow Down or Left: −1 panel unit.
- Double-click: reset to the default value.
- The value is rounded to an integer panel unit and clamped to min…max after every gesture.
- Knob pointer angle: −135° + 270° · u. The readout shows the formatted panel value with its unit and an explicit "+" for positive values of bipolar knobs.
- Every change writes "<MODULE> <LABEL>: <value>" to status line 2, using the names and labels of the active skin.

### 5.3 Smoothing

- Every **knob** (not stepped knob) has a smoother in the engine. The smoother works on the panel value, before the mapping formula of the module is applied:
  s[n] = s[n−1] + a · (target − s[n−1]), a = 1 − exp(−1 / (0.005 · fs)) (one-pole low-pass, time constant 5 ms). Once |target − s| is below 10⁻⁵ of the control's range, s is set to the target exactly.
- All formulas in the module specifications use the smoothed value. u always means the normalised smoothed value.
- **Stepped knobs, selectors, steppers and toggles** are not smoothed; a new value takes effect on the next sample.
- When a module is mounted or a patch is loaded, each smoother state is set to its target (no glide from a previous value).
- CV inputs are never smoothed by the system. A module that smooths a CV says so in its own algorithm.

### 5.4 Control values outlive the panel

Control values are stored per module type, not per mounted panel. Ejecting a module does not reset its controls; mounting the same type again shows the values it had (section 14). DEFAULT PATCH resets every control of every type.

## 6. Cables

### 6.1 Model

- A cable is the pair (from, to): `from` is an output jack, `to` is an input jack.
- One output jack feeds any number of cables.
- One input jack accepts exactly one cable.
- A cable from a module to itself is allowed; it is a feedback cycle (section 7).
- The cable list is ordered by creation time. The order has no effect on the sound. It decides drawing order (later cables are drawn on top) and the lane of inter-row cables (section 6.4).

### 6.2 UI state

`pending`: either null or the id of one output jack ("a cable is in the user's hand"). Initial value null. `pending` is not saved in patches.

### 6.3 Gestures

| User action | State before | Result |
|---|---|---|
| Click an output jack | pending = null | pending = that output. Status line 2 shows "PATCHING <MODULE> <JACK> > PICK AN INPUT". |
| Click the same output jack | pending = that output | pending = null. Status: "CABLE PUT AWAY". |
| Click a different output jack | pending = another output | pending = the newly clicked output. |
| Click an input jack | pending = an output | **Add / replace**: any existing cable into that input is removed, the cable (pending, input) is appended to the end of the cable list, pending = null. Status: "<MODULE> <JACK> > <MODULE> <JACK>". |
| Click an input jack that has a cable | pending = null | **Remove**: that cable is removed. Status: "UNPLUGGED <MODULE> <JACK>". |
| Click an input jack that has no cable | pending = null | Nothing changes. Status: "PICK AN OUTPUT FIRST". |
| Click the header button while pending ≠ null (it reads "CANCEL CABLE" and is highlighted) | pending = an output | pending = null. Status: "CABLE PUT AWAY". |
| Click the header button while pending = null (it reads "UNPLUG ALL") | | All cables are removed. Status: "ALL CABLES UNPLUGGED". |
| Eject the module that owns the pending output | pending = one of its outputs | pending = null (section 14.2). |
| Press Escape | pending = an output | pending = null (design decision; not in the mock-up). |

Every add, replace or remove triggers a recomputation of the evaluation plan (section 7) and is applied on the next block boundary. The engine applies no fade when a cable changes (design decision).

### 6.4 Drawing

Jack centres are the anchor points a = (ax, ay) for the output and b = (bx, by) for the input, in canvas pixels. slack = SLACK panel value / 100. n is the 0-based index of the cable in the cable list. Numbers in a path are rounded to one decimal.

A cable is drawn in one of two ways.

**Same-row cable** (|by − ay| ≤ 150): one sagging cubic Bézier that stays inside its row.

```
dx    = bx − ax
lo    = max(ay, by)
floor = 414 if lo < 420 else 772            # bottom limit of row 0 / of row 1
sag   = max(8, min((24 + 0.22·|dx|) · slack, 150, (floor − lo) / 0.75))
path  = M a  C (ax + 0.15·dx, ay + sag) (bx − 0.15·dx, by + sag) b
```

The lowest point of such a curve is about 0.75 · sag below the lower jack, so the term (floor − lo) / 0.75 keeps the cable above the bottom of its row. The minimum of 8 px keeps a visible droop at SLACK 0 %.

**Inter-row cable** (|by − ay| > 150): the cable leaves the upper jack, bends into the channel between the two rows, runs along it, and drops straight down onto the lower jack.

```
up, dn = the endpoint with the smaller y, the endpoint with the larger y   (direction of the signal does not matter)
d   = dn.x − up.x
r   = min(34, |d| / 2) · sign(d)            # corner radius; 0 when the jacks are vertically aligned
y   = 410 + (n mod 4) · 3                   # lane: 410, 413, 416 or 419, so neighbouring cables do not overlap
sg  = y + 3 · slack
path = M up
       Q (up.x, y) (up.x + r, y)                                   # down from the upper jack, turning into the lane
       C (up.x + r + 0.2·d, sg) (dn.x − r − 0.2·d, sg) (dn.x − r, y)   # along the lane, with a slight sag
       Q (dn.x, y) dn                                              # turning out of the lane, straight down onto the lower jack
```

Common to both:

- A cable takes the colour of its source output's signal type in the active skin (section 12.3).
- Stroke: 5 px, round caps. Below it a shadow: the same path, 8 px, black at 50 % opacity, shifted 3 px down. Above it a highlight: the same path, 1.2 px, white at 30 % opacity, shifted (−1, −1.2) px.
- The whole cable layer (shadow, colour, highlight, pending stub) has opacity = CABLES panel value / 100 (default 80 %). The layer ignores pointer events, so jacks and knobs under a cable stay clickable.
- Plugs: a 16 px circle in the cable colour centred on each end of each cable. Plugs are drawn above the cable layer and are not affected by the opacity setting.
- Pending state: the source jack shows a pulsing ring in the skin's accent colour (1 s period; static when the user prefers reduced motion); every input jack shows a target ring; a dashed stub (dash 7 px, gap 5 px, animated) in the source's type colour hangs from the source jack along the relative curve `c 2 34, 24 44, 34 20`; a loose plug is drawn at (+34, +20) from the jack centre.
- A jack that has at least one cable reports "patched" to assistive technology.

## 7. Evaluation order and feedback

### 7.1 Plan construction

Run this whenever the cable list or the set of mounted modules changes.

1. Build a directed graph G. Nodes are the mounted modules. For each cable add the edge (module of `from`) → (module of `to`), labelled with the cable. Parallel edges are kept.
2. Mark every cable as "direct".
3. Find the strongly connected components (SCCs) of G using only direct cables.
4. For every SCC that contains a cycle (more than one node, or one node with a direct cable to itself): let m be the module with the lowest rack position in that SCC. Mark as "delayed" every direct cable that enters m from a module of the same SCC (including m itself).
5. Repeat steps 3 and 4 until no SCC contains a cycle.
6. Topologically sort the modules using only direct cables (Kahn's algorithm). Whenever several modules are ready, take the one with the lowest rack position. The result is the evaluation order.

The procedure terminates because each pass removes at least one edge from every remaining cycle. It is deterministic: the same rack and cable list always give the same order and the same delayed cables.

### 7.2 Per-sample execution

For each sample, for each module in evaluation order:

1. For each input jack: if unpatched, use the normalled value (0 V unless specified). If patched by a direct cable, use the source output's value computed earlier in this sample. If patched by a delayed cable, use the source output's value from the previous sample (0 V on the first sample after the source was mounted, reset or ejected; a plan change alone does not interrupt it).
2. Evaluate the module.
3. Apply the output limit and the NaN rule (section 3.3).

After the last module, the transport advances (section 8).

### 7.3 Worked example 1: the default patch (no feedback)

The default patch has 12 cables: `pu.pitch>ar.voct`, `pu.pitch>pl.voct`, `pu.gate>ox.gate`, `ar.saw>ve.in1`, `pl.out>ve.in2`, `ve.out>bo.ina`, `ox.env>bo.cv`, `ti.bi>pl.flow`, `bo.out>le.in`, `le.out>bl.inl`, `bl.outl>dr.inl`, `bl.outr>dr.inr`.

There is no cycle, so no cable is delayed. MARROW, CLOT, MUTATION and SUTURE have no cables; they are still evaluated every sample. Kahn's algorithm with the rack-position tie-break (positions are (row, hp0)):

| Step | Ready set (sorted by rack position) | Taken |
|---|---|---|
| 1 | pu (0,0), ma (0,36), cl (0,68), ti (1,12), mu (1,20), su (1,36) | pu |
| 2 | ar (0,8), ma (0,36), cl (0,68), ox (1,0), ti (1,12), mu (1,20), su (1,36) | ar |
| 3 | ma (0,36), cl (0,68), ox (1,0), ti (1,12), mu (1,20), su (1,36) | ma |
| 4 | cl (0,68), ox (1,0), ti (1,12), mu (1,20), su (1,36) | cl |
| 5 | ox (1,0), ti (1,12), mu (1,20), su (1,36) | ox |
| 6 | ti (1,12), mu (1,20), su (1,36) | ti |
| 7 | pl (0,20), mu (1,20), su (1,36) | pl |
| 8 | ve (0,48), mu (1,20), su (1,36) | ve |
| 9 | bo (0,60), mu (1,20), su (1,36) | bo |
| 10 | le (0,80), mu (1,20), su (1,36) | le |
| 11 | mu (1,20), su (1,36), bl (1,60) | mu |
| 12 | su (1,36), bl (1,60) | su |
| 13 | bl (1,60) | bl |
| 14 | dr (1,72) | dr |

Evaluation order: pu, ar, ma, cl, ox, ti, pl, ve, bo, le, mu, su, bl, dr.

### 7.4 Worked example 2: a feedback patch

Starting from the default patch, the user patches `le.wet` into `ve.in2` (this replaces `pl.out>ve.in2`). The graph now contains the cycle ve → bo → le → ve.

- SCC with a cycle: {ve (0,48), bo (0,60), le (0,80)}. Lowest rack position: ve.
- Cables entering ve from inside the SCC: `le.wet>ve.in2`. It is marked delayed. (`ar.saw>ve.in1` comes from outside the SCC and stays direct.)
- Second pass: no cycle remains.
- Kahn's algorithm on the direct cables. VESSEL now depends only on ar, so it becomes ready earlier than in example 1; PLATELET no longer feeds anything and is taken when its turn comes by position:

| Step | Ready set (sorted by rack position) | Taken |
|---|---|---|
| 1 | pu (0,0), ma (0,36), cl (0,68), ti (1,12), mu (1,20), su (1,36) | pu |
| 2 | ar (0,8), ma (0,36), cl (0,68), ox (1,0), ti (1,12), mu (1,20), su (1,36) | ar |
| 3 | ma (0,36), ve (0,48), cl (0,68), ox (1,0), ti (1,12), mu (1,20), su (1,36) | ma |
| 4 | ve (0,48), cl (0,68), ox (1,0), ti (1,12), mu (1,20), su (1,36) | ve |
| 5 | cl (0,68), ox (1,0), ti (1,12), mu (1,20), su (1,36) | cl |
| 6 | ox (1,0), ti (1,12), mu (1,20), su (1,36) | ox |
| 7 | bo (0,60), ti (1,12), mu (1,20), su (1,36) | bo |
| 8 | le (0,80), ti (1,12), mu (1,20), su (1,36) | le |
| 9 | ti (1,12), mu (1,20), su (1,36), bl (1,60) | ti |
| 10 | pl (0,20), mu (1,20), su (1,36), bl (1,60) | pl |
| 11 | mu (1,20), su (1,36), bl (1,60) | mu |
| 12 | su (1,36), bl (1,60) | su |
| 13 | bl (1,60) | bl |
| 14 | dr (1,72) | dr |

Evaluation order: pu, ar, ma, ve, cl, ox, bo, le, ti, pl, mu, su, bl, dr.

VESSEL reads `le.wet` from the previous sample; every other cable is read in the same sample. The feedback loop therefore contains exactly one sample of extra delay.

## 8. Transport and clock

### 8.1 State

| Variable | Initial | Meaning |
|---|---|---|
| run | false | Transport running flag. Not saved in patches; a loaded patch always starts stopped (design decision). |
| bpm | 96 | TEMPO knob, 40 … 200, smoothed as a knob (section 5.3). |
| phi16 | 0 | Phase inside the current sixteenth note, 0 ≤ phi16 < 1. |
| tick | 0 | Number of completed sixteenth notes since the transport was started (integer). |

The base resolution is 4 ticks per quarter note (sixteenth notes) (design decision). The mock-up steps its sequencer every 30000 / bpm ms with CLK DIV at its default of 2, which equals two sixteenth notes; this specification reproduces that.

### 8.2 Behaviour

- RUN pressed while stopped: run = true, phi16 = 0, tick = 0. Status: "CLOCK RUNNING". The change applies on the next sample.
- RUN pressed while running: run = false. Status: "CLOCK STOPPED". phi16 and tick keep their values but are reset on the next start.
- Per sample, after all modules have been evaluated, while run is true:
  ```
  phi16 += 4 · bpm / (60 · fs)
  if phi16 ≥ 1:  phi16 −= 1;  tick += 1
  ```
- The transport is internal. It does not follow host tempo or host transport in version 1 (design decision).
- DEFAULT PATCH stops the transport.

### 8.3 What PULSE's CLOCK output emits

PULSE derives its CLOCK output (`pu.clk`, signal type clock) from the transport and its CLK DIV value D (integer 1 … 8):

```
if not run:  CLOCK = 0 V
else:        pos = ((tick mod D) + phi16) / D        # 0 ≤ pos < 1
             CLOCK = +10 V if pos < 0.5 else 0 V
```

- The output is a 50 % duty clock (design decision; a gate-shaped clock lets a receiver measure both period and phase).
- Clock frequency: f_clk = 4 · bpm / (60 · D) Hz. D = 1 gives sixteenth notes, D = 2 eighth notes, D = 4 quarter notes, D = 8 half notes.
- The first sample after RUN is pressed has pos = 0, so the output rises immediately: the first rising edge coincides with transport start.
- When the transport stops, CLOCK goes to 0 V on the next sample.
- Changing D while running re-evaluates the formula on the next sample. This can produce one shortened or lengthened pulse.
- In the default patch CLOCK is not patched to anything. Clocked modules (MUTATION, LEECH in sync mode, the clocked modules of the extended set) stand still until the user patches a clock into them.
- With PULSE ejected there is no clock source in the rack; RUN still advances the transport.

## 9. Header utilities

Left to right. x is the left edge in canvas pixels.

| Element | x | Behaviour |
|---|---|---|
| Wordmark and tag | 20 | Skin-dependent text (section 12). No function. |
| Status display | 330, 310 × 38 px | Line 1: "<number of cables> CABLES · <bpm> BPM" while running, "<number of cables> CABLES · CLOCK STOPPED" while stopped. Line 2: the pending-cable prompt if a cable is pending; otherwise the text of the most recent action; otherwise the hint "OUT THEN IN TO PATCH · PATCHED IN UNPLUGS". |
| RUN | 652 | Toggle lamp, label "RUN" in both states. Starts and stops the transport (section 8). |
| KEYS | 714 | Toggle lamp, default on. Shows or hides the keyboard bed (section 10.2). |
| TEMPO (`hd.bpm`) | 784 | Knob, 40 … 200 BPM, default 96. |
| CABLES (`hd.op`) | 876 | Knob, 20 … 100 %, default 80. Opacity of the cable layer = value / 100. Visual only. |
| SLACK (`hd.slack`) | 968 | Knob, 0 … 200 %, default 100. slack = value / 100 in the formulas of section 6.4. Visual only. |
| ADD MODULE | 1062, width 86 | Opens the module picker with no targeted gap (section 15). |
| UNPLUG ALL / CANCEL CABLE | 1154, width 94 | Section 6.3. |
| EMPTY | 1254, width 56 | Ejects every module and removes every cable, to build a rack from nothing. Control values and MUTATION's register stay stored for their types (section 5.4), pending = null. The keyboard, transport and KEYS setting are untouched. Status: "RACK EMPTIED · ADD MODULE TO START". |
| DEFAULT PATCH | 1316, width 104 | Restores the built-in default state (section 13.5): the rack returns to the default module set and positions, every control of every module type returns to its default, the default 12 cables are restored, MUTATION's register returns to its initial pattern, the transport stops, pending = null, an open picker closes, keyboard octave, wheels and held note are reset. The KEYS setting (keyboard shown or hidden) is kept. Status: "DEFAULT PATCH LOADED". |

Header knobs use the same gestures as panel knobs (section 5.2); their status text uses the module name "RACK".

Messages that appear on status line 2 ("most recent action"):

| Trigger | Text |
|---|---|
| Knob change | "<MODULE> <LABEL>: <value>" |
| Selector press | "<MODULE>: <OPTION>" |
| Toggle press | "<MODULE> <LABEL>: ON" or "… OFF" |
| Stepper press | "<MODULE> <PREFIX>: <OPTION>" (PREFIX is the stepper's tag prefix: RANGE, ENGINE, OCT; "SCALE" when it has none) |
| MUTATION bit lamp | "<MODULE> BIT <n>: 1" or "… 0" |
| Cable gestures | the texts of section 6.3 |
| Transport | "CLOCK RUNNING", "CLOCK STOPPED" |
| Key press | "NOTE <name>" |
| Wheels | "PITCH BEND: <signed value −50 … +50>", "MOD WHEEL: <0 … 100>" |
| Mount, eject | "<MODULE> MOUNTED IN ROW <1 or 2>", "<MODULE> EJECTED" |
| DEFAULT PATCH | "DEFAULT PATCH LOADED" |

Status strip (visible only while the keyboard is hidden; section 4.1): left text "<number of mounted modules> MODULES MOUNTED · <total free HP of both rows> HP FREE · <number of cables> CABLES"; right text "KEYBOARD HIDDEN · PRESS KEYS TO SHOW".

## 10. Keyboard, wheels and MIDI

### 10.1 Events

All performance sources are merged into one event stream that is delivered to PULSE:

| Event | Fields |
|---|---|
| noteOn | note (0 … 127), velocity (1 … 127) |
| noteOff | note |
| bend | value in −1 … +1 |
| mod | value in 0 … 1 |

How PULSE turns these events into PITCH, GATE and VEL voltages (note priority, glide, bend range) is specified in `modules-core.md`, section PULSE. With PULSE ejected the events are discarded. The mod event has no destination in version 1: no module has a jack for it, PULSE ignores it, and the wheel is a visible but unrouted performance control (design decision; the mock-up stores the value and uses it nowhere).

Held note, wheel positions and keyboard visibility are performance state. They are not part of a patch.

### 10.2 On-screen keyboard bed

The bed is shown while KEYS is on (the default). It fills the bottom area (x 8, y 780, 1424 × 74) and contains, left to right:

| Element | Position | Behaviour |
|---|---|---|
| OCTAVE "−" and "+" | x 26 and x 60, y 808 | Change `kbdOctave`, an integer −1 … +1, default 0, clamped (no wrap). The text below shows the current range, "C1–C6" at the default. |
| Pitch wheel "PB" | x 96, y 800, 18 × 40 px | Value pb, integer 0 … 100, rest position 50. Vertical drag: 32 px = the full range (upward raises). On release it springs back to 50. Sends bend((pb − 50) / 50) on every change, including the spring-back. The thumb (14 × 8 px) sits at top = round((1 − pb / 100) · 32) px inside the wheel. |
| Mod wheel "MW" | x 122, y 800, 18 × 40 px | Value mw, integer 0 … 100, default 0. Same drag as the pitch wheel; it stays where it is released. Sends mod(mw / 100). |
| Keys | x 156, y 789, 1260 × 56 px | 61 keys, five octaves plus the top C. |

Keys:

- The lowest key is MIDI note base = 24 + 12 · kbdOctave. Key k (0 … 60) plays note base + k. Range by setting: −1: C0–C5 (12 … 72); 0: C1–C6 (24 … 84); +1: C2–C7 (36 … 96).
- 36 white keys. White key i (0 … 35) occupies x = 35 · i, width 34 px, height 56 px. A black key sits at x = 35 · w − 10, width 20 px, height 33 px, where w is the index of the white key to its right. Black keys are drawn and hit-tested above white keys.
- Every C key is labelled with its note name.
- Note names use sharps: C, C#, D, D#, E, F, F#, G, G#, A, A#, B, followed by the octave number floor(note / 12) − 1. MIDI 60 is "C4".
- Pointer down on a key: send noteOn(note, velocity). Pointer up on that key, or the pointer leaving the key: send noteOff(note). The on-screen keyboard plays one note per pointer.
- Velocity (design decision; the mock-up has no velocity source): velocity = round(clamp(40 + 87 · y, 1, 127)), where y is the pointer's vertical position inside the key at pointer down, 0 at the top edge and 1 at the bottom edge of that key. Pressing near the bottom of a key plays louder.
- A key is drawn "on" while PULSE's gate is high and PULSE's current note equals that key's note.
- Changing `kbdOctave` while a key is held does not change the sounding note; the held note is released normally by its pointer-up.

Hiding the bed: pressing KEYS while the bed is shown hides it, releases any held on-screen note (noteOff, gate low) and shows the third rail and the status strip instead (section 4.1). The wheels keep their values while hidden. Pressing KEYS again shows the bed.

### 10.3 MIDI input

When the host or browser provides MIDI input (design decision; the mock-up has none):

- Note-on with velocity ≥ 1 on any channel: noteOn(note, velocity). Note-on with velocity 0 and note-off: noteOff(note).
- Pitch bend (14-bit value b14, 0 … 16383): bend((b14 − 8192) / 8192). The on-screen pitch wheel follows it.
- Controller 1 (value 0 … 127): mod(value / 127). The on-screen mod wheel follows it.
- All other messages are ignored, including sustain pedal and aftertouch.
- MIDI input works whether the bed is shown or hidden.

### 10.4 Computer keyboard

The computer keyboard does not play notes in version 1 (design decision). Arrow keys operate the focused knob (section 5.2).

## 11. Displays

- Displays and lamps are refreshed by the UI at 30 Hz. They are not part of the DSP and never influence it.
- For each mounted module the engine publishes a snapshot structure (lock-free, latest value wins) containing the state variables named in that module's "Display" section.
- **Trace buffers.** A module that shows a waveform owns a ring buffer of 2.0 s of the displayed signal at fs. The UI reads the most recent window (length given per module) and draws one polyline; when the window holds more samples than the display has pixel columns, each column draws the minimum and maximum of its samples.
- Text in displays uses two slots: T1 (top left) and T2 (top right).
- Display colours are three slots per skin (section 12.4). The module specifications name them by their blood-skin colours: "red" = slot 0, "gold" = slot 1, "blue" = slot 2.
- Module names shown inside displays (DRAIN's signal path) use the active skin's names.

## 12. Skins

The rack has two skins, `blood` and `classic`. The skin is chosen by one constant of the UI component (`SKIN`, default `blood`), which a `skin` property with the value `blood` or `classic` overrides. It is fixed for the lifetime of the component; there is no control for it in the rack. The skin is not stored in patches: a patch made in one skin loads unchanged in the other.

**The same in both skins:** module types and ids, HP widths, categories, controls (ids, kinds, ranges, defaults, units), jacks (ids, labels, signal types), layout positions, gestures, status logic, DSP.

**Different per skin:** module names and subtitles (12.1), three visible labels (12.2), cable colours (12.3), display, knob and panel finishes (12.4), the header wordmark, and the shapes of buttons, lamps and jack nuts.

Status texts, accessible names, picker cards and DRAIN's signal-path text always use the active skin's names and labels.

### 12.1 Module names and subtitles

| Type id | blood name | blood subtitle | classic name | classic subtitle | classic finish |
|---|---|---|---|---|---|
| `pu` | PULSE | midi to cv | MIDI>CV | midi interface | black |
| `ar` | ARTERY | analog vco | VCO | analog oscillator | aluminium |
| `pl` | PLATELET | macro oscillator | MACRO OSC | multi model oscillator | cream |
| `ma` | MARROW | modal resonator | RESONATOR | modal resonator | cream |
| `ve` | VESSEL | filter | VCF | multimode filter | aluminium |
| `bo` | BODY | vca mixer | VCA MIX | dual vca mixer | aluminium |
| `cl` | CLOT | granular texture | GRAINS | granular processor | blue |
| `le` | LEECH | tape delay | TAPE DLY | tape delay | black |
| `ox` | OXYGEN | adsr envelope | ADSR | envelope generator | aluminium |
| `ti` | TIDE | lfo | LFO | low frequency osc | aluminium |
| `mu` | MUTATION | random looper | RANDOM SEQ | looping shift register | mustard |
| `su` | SUTURE | function slew | FUNCTION | slew function generator | black |
| `bl` | BLEED | plate shimmer | REVERB | plate shimmer reverb | black |
| `dr` | DRAIN | scope output | SCOPE OUT | scope line output | black |
| `cp` | CAPILLARY | buffered multiple | BUF MULT | buffered multiple | aluminium |
| `di` | DILUTE | attenuverter offset | 3X ATTEN | attenuverter offset | black |
| `qv` | CHAMBERS | quad vca | QUAD VCA | cascading vca mix | aluminium |
| `lg` | SYNAPSE | boolean logic | LOGIC | and or xor not | black |
| `ns` | FEVER | noise sample hold | NOISE S&H | noise + s&h | cream |
| `cd` | NERVE | clock divider | CLOCK DIV | clock div / mult | aluminium |
| `qz` | TYPING | quantizer | QUANTIZER | scale quantizer | cream |
| `sw` | SHUNT | sequential switch | SEQ SWITCH | 4 to 1 and 1 to 4 | black |
| `mh` | PACEMAKER | clocked modulation | MOD HUB | clocked modulation x4 | blue |
| `sq` | DRIP | step sequencer | 8 STEP | step sequencer | aluminium |
| `pg` | MEMBRANE | low pass gate | LPG | low pass gate | cream |
| `rm` | IRON | ring modulator | RING MOD | ring modulator | aluminium |
| `ef` | STETHO | envelope follower | ENV FOLLOW | envelope follower | black |
| `mx` | TRANSFUSE | stereo mixer | MIXER 4 | stereo mixer with pan | black |
| `xf` | SEPTUM | crossfader panner | XFADE | crossfader panner | aluminium |
| `ad` | DOSE | adder octave | ADDER | precision adder | black |
| `wf` | PLASMA | wavefolder | FOLDER | wavefolder | cream |
| `cr` | SCALPEL | bit crusher | CRUSH | bit crusher | black |
| `co` | TOURNIQUET | compressor | COMP | compressor | aluminium |
| `ch` | LYMPH | stereo chorus | CHORUS | stereo chorus | blue |
| `lo` | GRAFT | sample looper | LOOPER | sample looper | black |
| `dm` | THUMP | drum voice | DRUM | percussion voice | mustard |
| `b2` | SCAR | blank panel | BLANK 2 | blank panel | aluminium |
| `b4` | GAUZE | blank panel | BLANK 4 | blank panel | black |

### 12.2 Labels that differ

Exactly three visible labels differ between the skins; every other control and jack label is identical.

| Where | blood | classic |
|---|---|---|
| Knob `cl.scab` | SCAB | TEXTURE |
| Stepper `pl.eng`, option 3 (index 2) | IRON FM | 2-OP FM |
| Stepper `pl.eng`, option 4 (index 3) | THROAT | FORMANT |

The engine names appear in PLATELET's display and in the status text; the stepper tag itself reads "ENGINE n / 8" in both skins.

### 12.3 Cable colour per signal type

| Type | blood | classic |
|---|---|---|
| `a` audio | `#FF2A3C` red | `#E5342B` red |
| `p` pitch | `#E8C56A` gold | `#F4C430` yellow |
| `g` gate | `#EFE3D5` bone | `#F1F1F1` white |
| `m` cv | `#7D8BE8` blue | `#2F7DE1` blue |
| `c` clock | `#C9A6A2` dusty pink | `#3BB54A` green |

Plugs and the pending stub use the same colours.

### 12.4 Finishes

| Item | blood | classic |
|---|---|---|
| Header wordmark / tag | "BLOODY RACK" / "BLOOD DSP" (with the drip ornament) | "MODULAR" / "blood dsp" (no ornament) |
| Panel face | every panel `#5A0E14` | by the module's finish (table 12.1): aluminium `#BBBEC3`, black `#1D1D20`, cream `#E5DEC9`, blue `#28466A`, mustard `#D6A93A` |
| Panel text | light on every panel | dark ink on aluminium, cream and mustard panels; light on black and blue panels |
| Display colour slots 0, 1, 2 | `#FF2A3C`, `#E8C56A`, `#9BA6F2` | `#7CFF9B`, `#FFB84D`, `#F2F2F2` |
| Status display text, line 1 / line 2 | `#FF3B30` / `#E8C56A` | `#7CFF9B` / `#FFB84D` |
| Knobs | liquid-fill knob, red; accent knobs gold | skirted knob with a white pointer line, dark cap; accent knobs with a `#D9482F` cap; trimmer knobs 24 px |
| Output jack plate | bone `#EFE3D5`, gold round nut | light `#ECECEC` (dark `#17171A` on inked panels), hex nut as on inputs |
| Selectors, header buttons | chamfered corners | rounded rectangles |
| Toggle lamps, stepper buttons | round "cell" lamps, drop-shaped steppers | square buttons with an indicator dot |
| Accent / secondary accent (focus outlines, pending-cable ring, picker highlights) | `#FF2A3C` / `#E8C56A` | `#F2B33D` / `#7CD8FF` |

## 13. Patch serialisation

### 13.1 Rules

- A patch is one JSON document, UTF-8.
- **One instance per type.** In version 1 the rack holds at most one module of each type, as in the mock-up. Every entry of `modules` therefore has `id` equal to `type`. The format keeps `id` and `type` as separate fields so that a later version can allow several instances (`ar2`, `ar3`); a version 1 loader drops an entry whose `id` differs from its `type` or whose type is already present, and reports it in the status display.
- The rack layout is the list of `{id, row, hp0}`: the module, its row (0 or 1) and the HP index of its left edge. This is the layout state of the mock-up, stored unchanged.
- Parameter keys are the control ids of the module specifications without the module prefix (control `ar.tune` is stored as `"tune"` inside the module with id `ar`).
- Control ids and jack ids are separate namespaces. `ve.cut` is both a knob (stored under `params`) and an input jack (named in `cables`); the two never collide because `params` holds only controls and `cables` holds only jacks.
- Parameter values: knob and stepped knob: number in panel units. Selector and stepper: 0-based integer index. Toggle: boolean.
- MUTATION additionally stores `"bits"`: an array of 16 integers (0 or 1), register bit 0 first. (The catalogue lists the eight visible bits as toggles `bit1` … `bit8`; they are stored only through `bits`.)
- `shelf` (optional): control values of module types that are **not mounted**, keyed by type id, in the same form as `params`. It carries the values that section 5.4 says outlive an eject. A type missing from both `modules` and `shelf` is at its defaults.
- A parameter missing from the file takes its default. An unknown parameter key is ignored. A numeric value outside its range is clamped.
- Cables are stored as `{"from": "<module>.<jack>", "to": "<module>.<jack>"}`, in cable-list order. A cable that names a module that is not mounted or an unknown jack, that starts at an input, that ends at an output, or that is a second cable into the same input, is dropped on load and reported in the status display.
- A module whose position overlaps another module or exceeds HP 100 is dropped on load together with its cables.
- Not stored: transport run state, pending cable, held note, wheel positions, keyboard visibility, picker state, skin, DSP state (delay buffers, envelopes, phases), display state. MUTATION's register is stored because the user edits it directly.
- `globals.seed` is the patch seed for all random generators (see `modules-core.md`, shared definitions). Default 1.

### 13.2 JSON Schema

```json
{
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "title": "Bloody Rack patch",
  "type": "object",
  "required": ["format", "version", "globals", "modules", "cables"],
  "additionalProperties": false,
  "$defs": {
    "params": {
      "type": "object",
      "additionalProperties": {
        "anyOf": [
          { "type": "number" },
          { "type": "boolean" },
          { "type": "array", "items": { "enum": [0, 1] }, "minItems": 16, "maxItems": 16 }
        ]
      }
    },
    "jackRef": { "type": "string", "pattern": "^[a-z][a-z0-9]+\\.[a-z0-9]+$" }
  },
  "properties": {
    "format": { "const": "bloody-rack-patch" },
    "version": { "const": 1 },
    "name": { "type": "string", "maxLength": 64 },
    "globals": {
      "type": "object",
      "required": ["bpm", "cableOpacity", "slack", "kbdOctave", "seed"],
      "additionalProperties": false,
      "properties": {
        "bpm": { "type": "number", "minimum": 40, "maximum": 200 },
        "cableOpacity": { "type": "number", "minimum": 20, "maximum": 100 },
        "slack": { "type": "number", "minimum": 0, "maximum": 200 },
        "kbdOctave": { "type": "integer", "minimum": -1, "maximum": 1 },
        "seed": { "type": "integer", "minimum": 0, "maximum": 4294967295 }
      }
    },
    "modules": {
      "type": "array",
      "items": {
        "type": "object",
        "required": ["id", "type", "row", "hp0", "params"],
        "additionalProperties": false,
        "properties": {
          "id": { "type": "string", "pattern": "^[a-z][a-z0-9]+$" },
          "type": { "type": "string", "pattern": "^[a-z][a-z0-9]$" },
          "row": { "type": "integer", "minimum": 0, "maximum": 1 },
          "hp0": { "type": "integer", "minimum": 0, "maximum": 99 },
          "params": { "$ref": "#/$defs/params" }
        }
      }
    },
    "shelf": {
      "type": "object",
      "propertyNames": { "pattern": "^[a-z][a-z0-9]$" },
      "additionalProperties": { "$ref": "#/$defs/params" }
    },
    "cables": {
      "type": "array",
      "items": {
        "type": "object",
        "required": ["from", "to"],
        "additionalProperties": false,
        "properties": {
          "from": { "$ref": "#/$defs/jackRef" },
          "to": { "$ref": "#/$defs/jackRef" }
        }
      }
    }
  }
}
```

`globals.bpm`, `globals.cableOpacity` and `globals.slack` are the header knobs `hd.bpm`, `hd.op` and `hd.slack`.

### 13.3 Module type ids

All 55 types, in catalogue order. The first 14 are specified in `modules-core.md`, the next 24 in `modules-extended.md`, the next 9 in `modules-additions.md`, the last 8 in `modules-additions-2.md`. "Default" marks the types mounted in the default rack.

| # | Type id | Module (blood / classic) | HP | Category | Default | Specified in |
|---|---|---|---|---|---|---|
| 1 | `pu` | PULSE / MIDI>CV | 8 | I/O | yes | `modules-core.md` |
| 2 | `ar` | ARTERY / VCO | 12 | SOURCES | yes | `modules-core.md` |
| 3 | `pl` | PLATELET / MACRO OSC | 16 | SOURCES | yes | `modules-core.md` |
| 4 | `ma` | MARROW / RESONATOR | 12 | FILTERS | yes | `modules-core.md` |
| 5 | `ve` | VESSEL / VCF | 12 | FILTERS | yes | `modules-core.md` |
| 6 | `bo` | BODY / VCA MIX | 8 | AMPS & MIXERS | yes | `modules-core.md` |
| 7 | `cl` | CLOT / GRAINS | 12 | EFFECTS | yes | `modules-core.md` |
| 8 | `le` | LEECH / TAPE DLY | 12 | EFFECTS | yes | `modules-core.md` |
| 9 | `ox` | OXYGEN / ADSR | 12 | ENVELOPES & LFOS | yes | `modules-core.md` |
| 10 | `ti` | TIDE / LFO | 8 | ENVELOPES & LFOS | yes | `modules-core.md` |
| 11 | `mu` | MUTATION / RANDOM SEQ | 16 | SEQUENCE & RANDOM | yes | `modules-core.md` |
| 12 | `su` | SUTURE / FUNCTION | 12 | ENVELOPES & LFOS | yes | `modules-core.md` |
| 13 | `bl` | BLEED / REVERB | 12 | EFFECTS | yes | `modules-core.md` |
| 14 | `dr` | DRAIN / SCOPE OUT | 28 | I/O | yes | `modules-core.md` |
| 15 | `cp` | CAPILLARY / BUF MULT | 4 | UTILITIES |  | `modules-extended.md` |
| 16 | `di` | DILUTE / 3X ATTEN | 12 | UTILITIES |  | `modules-extended.md` |
| 17 | `qv` | CHAMBERS / QUAD VCA | 16 | AMPS & MIXERS |  | `modules-extended.md` |
| 18 | `lg` | SYNAPSE / LOGIC | 8 | CLOCK & LOGIC |  | `modules-extended.md` |
| 19 | `ns` | FEVER / NOISE S&H | 8 | UTILITIES |  | `modules-extended.md` |
| 20 | `cd` | NERVE / CLOCK DIV | 8 | CLOCK & LOGIC |  | `modules-extended.md` |
| 21 | `qz` | TYPING / QUANTIZER | 8 | UTILITIES |  | `modules-extended.md` |
| 22 | `sw` | SHUNT / SEQ SWITCH | 16 | CLOCK & LOGIC |  | `modules-extended.md` |
| 23 | `mh` | PACEMAKER / MOD HUB | 16 | ENVELOPES & LFOS |  | `modules-extended.md` |
| 24 | `sq` | DRIP / 8 STEP | 16 | SEQUENCE & RANDOM |  | `modules-extended.md` |
| 25 | `pg` | MEMBRANE / LPG | 8 | AMPS & MIXERS |  | `modules-extended.md` |
| 26 | `rm` | IRON / RING MOD | 4 | UTILITIES |  | `modules-extended.md` |
| 27 | `ef` | STETHO / ENV FOLLOW | 8 | ENVELOPES & LFOS |  | `modules-extended.md` |
| 28 | `mx` | TRANSFUSE / MIXER 4 | 16 | AMPS & MIXERS |  | `modules-extended.md` |
| 29 | `xf` | SEPTUM / XFADE | 8 | AMPS & MIXERS |  | `modules-extended.md` |
| 30 | `ad` | DOSE / ADDER | 4 | UTILITIES |  | `modules-extended.md` |
| 31 | `wf` | PLASMA / FOLDER | 8 | EFFECTS |  | `modules-extended.md` |
| 32 | `cr` | SCALPEL / CRUSH | 8 | EFFECTS |  | `modules-extended.md` |
| 33 | `co` | TOURNIQUET / COMP | 12 | EFFECTS |  | `modules-extended.md` |
| 34 | `ch` | LYMPH / CHORUS | 8 | EFFECTS |  | `modules-extended.md` |
| 35 | `lo` | GRAFT / LOOPER | 12 | EFFECTS |  | `modules-extended.md` |
| 36 | `dm` | THUMP / DRUM | 12 | SOURCES |  | `modules-extended.md` |
| 37 | `b2` | SCAR / BLANK 2 | 2 | UTILITIES |  | `modules-extended.md` |
| 38 | `b4` | GAUZE / BLANK 4 | 4 | UTILITIES |  | `modules-extended.md` |
| 39 | `m8` | VEINS / MULT 2X4 | 8 | UTILITIES |  | `modules-additions.md` |
| 40 | `vm` | VITALS / METER | 8 | UTILITIES |  | `modules-additions.md` |
| 41 | `cm` | TRIAGE / COMPARE | 8 | CLOCK & LOGIC |  | `modules-additions.md` |
| 42 | `mt` | CLAMP / MUTES | 12 | AMPS & MIXERS |  | `modules-additions.md` |
| 43 | `eu` | SINUS / EUCLID | 12 | SEQUENCE & RANDOM |  | `modules-additions.md` |
| 44 | `fc` | SPINE / COMB | 2 | FILTERS |  | `modules-additions.md` |
| 45 | `ft` | LUNGS / TWIN | 2 | FILTERS |  | `modules-additions.md` |
| 46 | `ff` | THROAT / FORM | 2 | FILTERS |  | `modules-additions.md` |
| 47 | `fr` | RUST / RASP | 2 | FILTERS |  | `modules-additions.md` |
| 48 | `sl` | CALLUS / LAG | 4 | UTILITIES |  | `modules-additions-2.md` |
| 49 | `bg` | ALLELE / COIN | 4 | SEQUENCE & RANDOM |  | `modules-additions-2.md` |
| 50 | `sr` | GULLET / SHIFT REG | 8 | SEQUENCE & RANDOM |  | `modules-additions-2.md` |
| 51 | `fq` | VERTIGO / FREQ SHIFT | 8 | EFFECTS |  | `modules-additions-2.md` |
| 52 | `lz` | SEIZURE / CHAOS | 12 | SOURCES |  | `modules-additions-2.md` |
| 53 | `ca` | CULTURE / CELLS | 12 | SEQUENCE & RANDOM |  | `modules-additions-2.md` |
| 54 | `ek` | LIFELINE / EKG | 12 | SOURCES |  | `modules-additions-2.md` |
| 55 | `bb` | SPLATTER / BOUNCE | 8 | ENVELOPES & LFOS |  | `modules-additions-2.md` |

Total width of all 55 types: 530 HP; the rack holds 200 HP, and the default rack uses 180 HP.

### 13.4 Categories

The nine categories, in picker order, with their ids and the types in each:

| Category id | Label | Types |
|---|---|---|
| `src` | SOURCES | `ar` ARTERY, `pl` PLATELET, `dm` THUMP |
| `flt` | FILTERS | `ma` MARROW, `ve` VESSEL |
| `amp` | AMPS & MIXERS | `bo` BODY, `qv` CHAMBERS, `pg` MEMBRANE, `mx` TRANSFUSE, `xf` SEPTUM |
| `mod` | ENVELOPES & LFOS | `ox` OXYGEN, `ti` TIDE, `su` SUTURE, `mh` PACEMAKER, `ef` STETHO |
| `seq` | SEQUENCE & RANDOM | `mu` MUTATION, `sq` DRIP |
| `clk` | CLOCK & LOGIC | `lg` SYNAPSE, `cd` NERVE, `sw` SHUNT |
| `utl` | UTILITIES | `cp` CAPILLARY, `di` DILUTE, `ns` FEVER, `qz` TYPING, `rm` IRON, `ad` DOSE, `b2` SCAR, `b4` GAUZE |
| `fx` | EFFECTS | `cl` CLOT, `le` LEECH, `bl` BLEED, `wf` PLASMA, `cr` SCALPEL, `co` TOURNIQUET, `ch` LYMPH, `lo` GRAFT |
| `io` | I/O | `pu` PULSE, `dr` DRAIN |

`all` (label ALL) is the tenth chip of the picker; it is a filter setting, not a category.

### 13.5 Example: the default patch

This is the complete default patch, generated from the final mock-up data: the 14 default modules at their default positions, every control at its default, the 12 default cables, cable opacity 80 %. No `shelf` is needed because every unmounted type is at its defaults.

```json
{
  "format": "bloody-rack-patch",
  "version": 1,
  "name": "Default patch",
  "globals": {"bpm": 96, "cableOpacity": 80, "slack": 100, "kbdOctave": 0, "seed": 1},
  "modules": [
    { "id": "pu", "type": "pu", "row": 0, "hp0": 0,
      "params": {"glide": 0, "oct": 0, "bend": 2, "div": 2} },
    { "id": "ar", "type": "ar", "row": 0, "hp0": 8,
      "params": {"rng": 2, "tune": 0, "fine": 0, "width": 50, "fm": 0, "pwm": 0, "drift": 10} },
    { "id": "pl", "type": "pl", "row": 0, "hp0": 20,
      "params": {"eng": 2, "freq": 0, "dens": 40, "col": 55, "flow": 30, "level": 80, "decay": 50, "fm": 0, "sub": 0} },
    { "id": "ma", "type": "ma", "row": 0, "hp0": 36,
      "params": {"mode": 0, "pitch": 0, "stiff": 30, "bright": 60, "decay": 70, "pos": 25, "mix": 60} },
    { "id": "ve", "type": "ve", "row": 0, "hp0": 48,
      "params": {"mode": 0, "cut": 58, "res": 35, "drive": 20, "env": 40, "key": 50, "in2": 60} },
    { "id": "bo", "type": "bo", "row": 0, "hp0": 60,
      "params": {"exp": false, "clip": false, "la": 80, "lb": 0, "gain": 80, "cv": 100} },
    { "id": "cl", "type": "cl", "row": 0, "hp0": 68,
      "params": {"frz": false, "pos": 30, "size": 45, "dens": 50, "scab": 40, "pitch": 0, "blend": 50} },
    { "id": "le", "type": "le", "row": 0, "hp0": 80,
      "params": {"sync": false, "time": 38, "feed": 45, "wob": 15, "age": 35, "drive": 10, "mix": 30} },
    { "id": "ox", "type": "ox", "row": 1, "hp0": 0,
      "params": {"spd": 0, "atk": 4, "dec": 35, "sus": 70, "rel": 40, "level": 100, "curve": 0, "vel": 0} },
    { "id": "ti", "type": "ti", "row": 1, "hp0": 12,
      "params": {"slow": false, "rate": 30, "shape": 0, "depth": 70, "phase": 0} },
    { "id": "mu", "type": "mu", "row": 1, "hp0": 20,
      "params": {"scale": 0, "chance": 12, "steps": 8, "range": 2, "gatep": 50, "bits": [1, 0, 1, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 0, 0, 1]} },
    { "id": "su", "type": "su", "row": 1, "hp0": 36,
      "params": {"cyc": false, "rise": 30, "fall": 55, "curve": 0, "level": 100, "offset": 0} },
    { "id": "bl", "type": "bl", "row": 1, "hp0": 60,
      "params": {"mode": 0, "size": 65, "decay": 60, "shim": 25, "damp": 40, "pre": 10, "mix": 35} },
    { "id": "dr", "type": "dr", "row": 1, "hp0": 72,
      "params": {"mute": false, "mono": false, "time": 3, "gain": 100, "level": 80} }
  ],
  "cables": [
    {"from": "pu.pitch", "to": "ar.voct"},
    {"from": "pu.pitch", "to": "pl.voct"},
    {"from": "pu.gate", "to": "ox.gate"},
    {"from": "ar.saw", "to": "ve.in1"},
    {"from": "pl.out", "to": "ve.in2"},
    {"from": "ve.out", "to": "bo.ina"},
    {"from": "ox.env", "to": "bo.cv"},
    {"from": "ti.bi", "to": "pl.flow"},
    {"from": "bo.out", "to": "le.in"},
    {"from": "le.out", "to": "bl.inl"},
    {"from": "bl.outl", "to": "dr.inl"},
    {"from": "bl.outr", "to": "dr.inr"}
  ]
}
```

## 14. Mounting and ejecting modules

### 14.1 State

The rack layout is a list of entries `{id, row, hp0}` (module type id, row 0 or 1, HP index of the left edge). Everything else about the rack's geometry (module rectangles, jack positions, gaps) is derived from this list and the module widths. A type id appears at most once in the list: **version 1 has one instance per module type.** The picker shows a type that is already in the rack as MOUNTED and will not mount it again.

### 14.2 Mount

Input: a module type id and the picker's target (a gap `{row, hp0}`, or none). Mounting is only reachable through the picker (section 15).

1. If the type is already mounted: nothing happens.
2. Choose the gap: the targeted gap if it still exists and is at least as wide as the module; otherwise the first gap, in the order of section 4.2, that is at least as wide as the module. If there is none: nothing happens (the card shows WON'T FIT).
3. Append `{id, row: gap.row, hp0: gap.hp0}` to the layout: the module's left edge sits at the **left edge of the gap**. Any remaining free HP to its right stays a gap.
4. Engine: allocate and clear all buffers, set every state variable to its initial value, seed its random generators, set every smoother to its target. The module's **control values are those currently stored for its type** (section 5.4): defaults if it was never changed, otherwise the values it had when it was last ejected.
5. The module has no cables.
6. Recompute the evaluation plan and swap it in atomically (section 3.2). Other modules' state is not touched and audio continues without interruption.
7. The picker closes. Status: "<MODULE> MOUNTED IN ROW <row + 1>".

### 14.3 Eject

Every panel has an eject tab in its bottom strip (section 4.3), with the accessible name "Eject <MODULE>". Pressing it ejects the module immediately, with no confirmation:

1. Remove the module's entry from the layout. Its HP become free and merge with adjacent free HP into one gap. Other modules do not move (no automatic compaction).
2. Remove every cable that starts or ends at one of its jacks. Inputs of other modules that lose their cable read their unpatched (normalled) value from the next sample on.
3. If `pending` is one of its outputs: pending = null.
4. Engine: remove the module from the evaluation plan and swap the plan atomically. Its outputs no longer exist; no fade is applied (design decision). Release its DSP state and buffers on the UI thread after the swap.
5. Its control values stay stored for its type (section 5.4); MUTATION's register likewise. Its DSP state is discarded: a module mounted again starts from its initial state.
6. Status: "<MODULE> EJECTED".

Every module can be ejected, including PULSE and DRAIN. With DRAIN ejected the host output is silent; with PULSE ejected note events and the clock have no destination.

### 14.4 Moving a module

A module is moved by dragging the bare face of its panel (any point that is not a control, jack, display or the eject tab).

1. Press: the grab offset dx = pointer x − panel left edge is stored.
2. Drag: the target is row = the row the pointer is in (boundary midway between the two rows), hp0 = round((pointer x − dx − 20) / 14) clamped to 0 … 100 − HP. The target fits when the module would overlap no other module there; its own current place counts as free.
3. While dragging, the target is outlined above the cables: accent fill 22 % and 2 px accent border when it fits, red (#E84848) when it does not. The module stays drawn at its old place, dimmed 35 % with a white 50 % border. Status: "MOVE <NAME> · ROW <1|2> · HP <hp0>" or "NO ROOM FOR <NAME> HERE".
4. Release: if the target fits and differs from the current place the module takes it. Status: "<NAME> MOVED". Otherwise nothing changes.

A move keeps the module's cables, control values and DSP state: nothing is reset and the audio does not click. Only the evaluation order of section 7.1 can change, because it depends on rack position.

## 15. Module picker

The picker is the only way to mount a module. This section describes the behaviour of the final mock-up.

### 15.1 Opening

| Action | Target |
|---|---|
| Header button ADD MODULE | none: each module goes "into the first gap that fits" |
| "+" button on an empty stretch of rail (section 4.2) | that gap `{row, hp0}`; a module too wide for it falls back to the first gap that fits |

Opening always clears the search text and selects the category ALL. The picker is a dialog (accessible name "Add module") of 1100 × 650 px at (170, 104), above a backdrop that covers the whole canvas at 74 % black. The rack behind it stays visible and cannot be operated.

### 15.2 Layout

| Element | Position inside the dialog | Content |
|---|---|---|
| Title | 20, 14 | "ADD MODULE" |
| Info line | 172, 20 | With a target gap that still exists: "INTO ROW <row + 1> · <gap hp> HP FREE THERE". Otherwise: "INTO THE FIRST GAP THAT FITS". Followed in both cases by " · <cards shown> OF 55". |
| Search field | 560, 12, 400 × 30 | Placeholder "SEARCH NAME, TYPE OR TAG"; accessible name "Search modules" |
| CLOSE | 990, 12, width 88 | Closes the picker |
| Category chips | y 60, height 24, first at x 20, 6 px apart; chip width = round(6.3 · label length + 20) px | ALL, SOURCES, FILTERS, AMPS & MIXERS, ENVELOPES & LFOS, SEQUENCE & RANDOM, CLOCK & LOGIC, UTILITIES, EFFECTS, I/O. Exactly one is selected. |
| Card grid | 20, 96, 1060 × 538, scrolls vertically | Cards of 164 × 164 px, six per row, at x = 10 + 172 · (i mod 6), y = 10 + 172 · floor(i / 6), i = index among the cards shown. Cards keep catalogue order (section 13.3). |
| Empty text | in the grid, 20, 20 | "NO MODULES MATCH · CLEAR THE SEARCH OR PICK ANOTHER CATEGORY", when no card is shown |

### 15.3 Filtering

A module type is shown when it passes both filters.

1. **Category.** The selected chip is ALL, or the module's category equals the selected chip (categories in section 13.4).
2. **Search.** Take the text of the search field, convert it to lower case, split it at white space and discard empty pieces: these are the tokens. With no tokens every module passes. Otherwise **every** token must match, and a token matches when either
   - it is a substring of the module's haystack, the lower-case text "<name> <subtitle> <category label> <tags>" (name and subtitle in the active skin; tags from the catalogue, space-separated), or
   - it is a subsequence of the module's lower-case name: its characters occur in the name in the same order, not necessarily next to each other (in the blood skin "vsl" matches VESSEL and "plt" matches PLATELET).

The list updates on every change of the search text. Searching does not change the selected category, and changing the category does not clear the search.

### 15.4 Cards

Each card shows:

| Part | Content |
|---|---|
| Miniature | A picture of the module's panel at scale 0.3 (105 px high, width 4.2 px per HP), centred horizontally, 8 px from the top. It is generated from the same data as the real panel, not drawn separately: the panel face in the skin's finish colour; the title bar as a block (modules wider than 2 HP); each selector button, toggle lamp, stepper button and MUTATION bit lamp as a block or dot at its real position; the display area(s) as dark rectangles; every knob as a circle at its real position (radius 17 px, big knobs 23 px, before scaling); every input jack as a grey circle and every output jack as a circle in the skin's output colour (gold in blood, light in classic), radius 10 px before scaling. |
| Name | The module name in the active skin |
| Subtitle | The subtitle in the active skin, upper case |
| Meta line | "<HP> HP · <CATEGORY LABEL>" |
| Badge (top right, only in the two states below) | "MOUNTED" or "WON'T FIT" |

Accessible name of a card: "<name>, <subtitle>, <HP> HP, <category>", then ", already mounted" or ", no gap wide enough" when that applies, then ". " and the catalogue's one-sentence purpose.

### 15.5 Card states

For each card the picker computes the gap the module would go into (step 2 of section 14.2).

| State | Condition | Appearance and behaviour |
|---|---|---|
| Available | The type is not mounted and a gap was found | Normal card, highlighted outline on hover and focus. Pressing it mounts the module (section 14.2) and closes the picker. |
| MOUNTED | The type is already in the rack. This state wins over WON'T FIT. | Badge "MOUNTED", dimmed miniature, dark background, default cursor, marked disabled for assistive technology. Pressing it does nothing; the picker stays open. |
| WON'T FIT | The type is not mounted and no gap in either row is as wide as the module | Badge "WON'T FIT", otherwise as MOUNTED. |

A card is WON'T FIT only when the module fits nowhere. A module that is too wide for the targeted gap but fits another gap stays available and is mounted in that other gap; the info line keeps naming the targeted gap.

### 15.6 Closing

The picker closes when the user presses CLOSE, clicks the backdrop outside the dialog (the backdrop is one button with the accessible name "Close module picker"), or mounts a module. DEFAULT PATCH also closes it. Closing without mounting changes nothing. Escape closes the picker (design decision; the mock-up has no key handling for the picker). The search text and category are discarded on close.
