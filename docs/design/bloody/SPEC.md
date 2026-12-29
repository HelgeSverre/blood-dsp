# Bloody B (circulation concept): how it works

The layout, controls and parameter list are the design. The signal processing is a proposal that fits those controls; it has not been built or listened to, so treat the constants as starting values. Every 0–100 control is divided by 100 before the formulas below.

## Signal flow

`HEART → BLOOD → VESSEL → BODY` per voice, then a stereo bus: `CLOT → BLEED → OUTPUT`.

- HEART, BLOOD, VESSEL and BODY run once per voice.
- VEIN takes the bus after CLOT and feeds it back into every voice at the VESSEL input.
- OXYGEN is a per-voice envelope, retriggered by the heart, that shifts the filter, the wavetable position, or both.

## Stages

| Module | What it computes | Parameter mapping |
|---|---|---|
| HEART | A phase accumulator φ at rate f_h. Each cycle fires LUB at φ = 0 and DUB at φ = g. In FREE and HOST each pulse is a unipolar envelope (5 ms attack; LUB decays over 120 ms, DUB over 80 ms); their sum h(t) retriggers OXYGEN and gates VEIN. In KEY, f_h is the note frequency and the pulses hard-reset the red-cell oscillator phase: LUB fully, DUB cross-faded over 8 samples by the DUB level. That makes a double-sync oscillator whose second formant is set by GAP. | RATE 40–200 BPM in FREE. HOST uses host tempo, one cycle per beat. KEY ignores RATE. g = 0.15 + 0.5·GAP. SKIP jitters each cycle period by ±30 %·SKIP and drops the DUB with probability 0.25·SKIP. |
| BLOOD | Three sources mixed by the vial with equal-power gains √r, √w, √p, where r + w + p = 1. RED is the wavetable oscillator (next row). WHITE is white noise through a 2-pole band-pass. PLASMA is a sine sub-oscillator. TYPE sets how red and plasma interact: O none; A plasma phase-modulates red; B red is hard-synced to plasma; AB red is ring-modulated by plasma. Rh+ pans unison copies alternately left and right and inverts every other copy; Rh− sums to mono. | COARSE ±24 semitones and FINE ±50 cents act on RED and WHITE. WHITE band-pass centre f0·(1 + 7·GRIT), Q = 8 − 7·GRIT. PLASMA at f0 / 2^k with k = 0 for DEPTH below 34, 1 for 34–66, 2 above. A: modulation index 4·p. B: slave ratio 1 + 2·p. AB: red·(1 − p + p·plasma). |
| RED CELL | 8 tables × 64 frames × 2048 samples, with band-limited mip-maps per octave and linear interpolation between frames and samples. Warp acts on phase (BEND, SYNC, CRUSH) or on the output (FOLD, CRUSH). Unison stacks 1–7 copies. | POS scans frames 0–63. WARP amount a in 0–1. BEND: φ^(1 + 2.5a). SYNC: (φ·(1 + 3a)) mod 1. FOLD: sin(y·(1 + 4a)·π/2). CRUSH: phase steps 32 → 4 and output levels 16 → 2. DETUNE spreads copies evenly over ±50 cents·DETUNE. |
| VESSEL | A zero-delay-feedback state-variable filter, 2-pole, with LOW, BAND and HIGH outputs. The input stage is gain into tanh (PRESSURE) with a matching output trim. | Cutoff = 40 Hz · 300^DILATE (40 Hz–12 kHz), plus 50 % key tracking, plus the OXYGEN shift. Q = 0.707 + 11·ELASTIC². PRESSURE: 0 to +24 dB of drive, output trimmed by 0.5 dB per dB of drive. |
| OXYGEN | A per-voice envelope o(t) in 0–1. A trigger (note-on, and every LUB in FREE and HOST) ramps it to s in 5 ms; it then decays exponentially toward s·FLOOR. A 0.25 Hz sine, 15 breaths per minute, is added on top. | s = SAT. Decay time constant 30 ms · 2^(8·DEPLETE), 30 ms–7.7 s. Breath depth 0.1·BREATH. FEEDS VESSEL: cutoff shifted by (o − 1)·4 octaves. FEEDS CELLS: POS scaled by 0.25 + 0.75·o. BOTH: both. |
| BODY | A per-voice ADSR amplitude envelope with exponential segments. | A, D and R = 1 ms · 2^(13.3·v), 1 ms–10 s. S is linear 0–1. |
| CLOT | Runs on the stereo bus. A 2 s circular buffer records continuously. A grain player replays the segment recorded during the previous grain, windowed by sin(πu)^k, in two streams offset by half a grain. Output = (1 − c)·dry + c·grains. Above c = 0.5 each new grain re-captures only with probability 2·(1 − c), so at c = 1 the buffer never refreshes. FREEZE forces c = 1. | c = COAG. Grain length 20 ms · 2^(4·SIZE), 20–320 ms. k = 0.25 + 3·(1 − SCAB): a soft bell at 0, close to rectangular at 100. |
| VEIN | Feedback. The bus after CLOT is delayed, low-passed, gated and soft-clipped with tanh, then added to every voice at the VESSEL input, scaled by 1/√voices. The delay is one heart period in FREE and HOST (clamped to 10 ms–2 s) and one note period in KEY, where it behaves as a tuned comb. The module also holds three global modifiers. | Loop gain 0.95·RETURN². DAMP: one-pole low-pass at 18 kHz · 2^(−6·DAMP). VALVE: loop gain × (1 − VALVE·(1 − h(t))). VISCOSITY: one-pole slew on pitch, cutoff, POS and the vial mix, time constant 1 ms · 2^(10·VISCOSITY). PLAQUE: adds 0.6·PLAQUE·(\|x\| − x²) before the filter, plus ±3 % cutoff noise. DRIFT: smoothed random pitch ±15 cents·DRIFT and cutoff ±5 %·DRIFT per voice. |
| BLEED | Stereo effects on the bus, in series. WOUND is a 3-tap modulated delay (5–25 ms) with left/right cross-feed. SPATTER is four delay taps at ¼, ½, ¾ and 1 heart period (375 ms base in KEY), each randomly panned. POOL and STAIN are an 8-line feedback-delay-network reverb. | WOUND = modulation depth and cross-feed. SPATTER = tap level. POOL scales the line lengths 0.3–1.0. STAIN: RT60 0.3–20 s. TONE: tilt filter on the wet signal. MIX: equal-power wet/dry. |
| OUTPUT | Voice allocation, master gain and a soft limiter. | VOICE: POLY, MONO (retrigger) or LEGATO (no retrigger). VOICES 1–16, oldest note stolen first. MASTER gain = v³. |

## Global behaviour

| Topic | Rule |
|---|---|
| Normalisation | Every 0–100 control is divided by 100 before the formulas on this sheet. |
| Rates | HEART, OXYGEN and the oscillators run per sample. Other parameters update every 32 samples and are smoothed over 5 ms; VISCOSITY lengthens that for the parameters it covers. |
| A/B buffers | Two complete parameter sets. Edits write to the active one. Loading a preset fills both. |
| MORPH | Continuous parameters interpolate linearly from A to B. Switches and selectors use A below 50 % and B from 50 %. An edit while morphing writes the morphed values into the active buffer and ends the morph. |
| RAND | Uniform random values for every section whose lock is open. MASTER and FREEZE are never randomised. The vial is drawn as red 30–90 % and white 0–35 %, capped so the three still sum to 100. |
| Wheels | Pitch wheel ±2 semitones, springing back to centre. Mod wheel is unassigned in this design. |
| Presets | SAVE overwrites the current preset and clears the edited flag. SAVE AS appends a user preset and selects it. The header drops step through presets. |

## Angiogram: what the strip draws

| Element | Driven by | Rule |
|---|---|---|
| Arterial cells | HEART rate and sync | 16 cells (14 × 11 px) travel the 1006 px artery in T = 8 beats, clamped to 2.5–12 s; 2.2 s in KEY. |
| Cell spacing | SKIP | Each cell is offset by up to ±½ slot·SKIP. |
| Cells shown | PRESSURE | 6 + 10·PRESSURE of the 16. |
| White cells | Vial WHITE | round(16·white) cells are drawn bone, the rest red. |
| Wall pinch | DILATE | Half-width 18 px, narrowing at x = 712 to 4 + 14·DILATE px along a Gaussian of σ 60 px. |
| Wall ripple | ELASTIC | A sine of ±2.4 px·ELASTIC, period 31 px, fading away from the pinch. |
| Clots | COAG, SIZE, FREEZE | round(8·COAG) discs of radius 3.5 + 4.5·SIZE px at x 900–970; 8 discs when frozen. |
| Drops | WOUND | round(6·WOUND) drops under the BLEED node. |
| Vein | RETURN, VALVE | Drawn in violet, the one non-red hue, for deoxygenated blood. Opacity 0.35 + 0.65·RETURN; round(12·RETURN) cells travelling right to left; valve ticks every 40 − 30·VALVE px. |
| Oxygen fade | FLOOR, DEPLETE | The artery darkens left to right, reaching opacity (1 − FLOOR)·(0.25 + 0.6·(1 − DEPLETE)) at the right end. |
| Heart glyph | HEART rate | A lub-dub scale pulse (1.14×, then 1.08×), one cycle per beat; 0.45 s in KEY. Still under reduced motion. |

## Controls

| Control | Geometry | Behaviour |
|---|---|---|
| Liquid dial | ø 44 px, drawn in a 60-unit box: value arc r 27 w 2.5; glass disc r 21; liquid fills the disc (r 19) below y = 49 − 38·v; bone pointer from r 20 to r 6. | Drag 140 px vertically for full range. Shift = quarter speed. Double-click = default. Arrow keys = ±1. |
| Vial | 52 × 150 px tube with a rounded base; layers from the bottom: red, white, plasma; 1.48 px per percent. | The left handle moves the red/white line, the right handle the white/plasma line. Red and white cannot exceed 100 together. |
| Label button | Every clickable control is a rectangle with two chamfered corners (6 px; 9 px on SAVE and SAVE AS). Off: warm charcoal with bone text. Selected or latched: red fill, dark text. | Click to select one of a group, to latch (Rh, FREEZE, A/B, MORPH) or to fire (INIT, RAND, PREV, NEXT, DN, UP). Header buttons carry a second line with their state. |
| Module card | Warm charcoal card, 10 px radius, 1 px bone hairline at 13 %. Title is bone text after a small red drop; the part after the dot says what the module is in plain words. | Static. |
| Table thumbnails | Eight 35 × 16 px windows, each drawing that table at mid position. | Click to choose the wavetable. The selected one is outlined red. |
| Capillary fader | Glass tube 10 × 72 px that fills from the bottom; bone cap 20 × 10 px; 62 px travel. | Same gestures as the dial. |
| Lock | Padlock in each module's top-right corner. Closed and red = locked. | Click to exclude the module from RAND. |

In the parameter table, ID is the key used in `BloodyCirculation.dc.html`, Init is the value INIT loads, and v is the control divided by 100.

## Parameters (51)

| ID | Module | Label | Range | Init | Mapping |
|---|---|---|---|---|---|
| hs | HEART | SYNC | FREE / HOST / KEY | FREE | Source of the heart rate |
| hr | HEART | RATE | 40–200 | 72 | BPM, FREE only |
| hg | HEART | GAP | 0–100 | 40 | DUB position g = 0.15 + 0.5·v |
| hk | HEART | DUB | 0–100 | 60 | DUB pulse level |
| hx | HEART | SKIP | 0–100 | 0 | Period jitter ±30 %·v; DUB dropped with probability 0.25·v |
| vr | BLOOD | RED (vial) | 0–100 | 100 | Red share r |
| vw | BLOOD | WHITE (vial) | 0–100 | 0 | White share w; plasma p = 1 − r − w |
| bt | BLOOD | TYPE | O / A / B / AB | O | None / phase mod / hard sync / ring |
| bh | BLOOD | RH | Rh− / Rh+ | Rh− | Mono core / stereo pair |
| bc | BLOOD | COARSE | −24…+24 | 0 | Semitones |
| bf | BLOOD | FINE | −50…+50 | 0 | Cents |
| bg | BLOOD | GRIT | 0–100 | 0 | White band-pass centre f0·(1 + 7v), Q = 8 − 7v |
| bd | BLOOD | DEPTH | 0–100 | 0 | Plasma octave: 0, −1, −2 in thirds |
| ct | RED CELL | TABLE | 1–8 | 1 PLASMA | PLASMA, ARTERY, CLOT, MARROW, IRON, VEIN, PULSE, HEMO |
| cm | RED CELL | WARP MODE | BEND / SYNC / FOLD / CRUSH | BEND | See RED CELL stage |
| cp | RED CELL | POS | 0–100 | 0 | Frame 0–63 |
| cw | RED CELL | WARP | 0–100 | 0 | Warp amount a |
| cu | RED CELL | UNISON | 1–7 | 1 | Copies |
| cd | RED CELL | DETUNE | 0–100 | 0 | Spread ±50 cents·v |
| fm | VESSEL | MODE | LOW / BAND / HIGH | LOW | Filter output |
| fc | VESSEL | DILATE | 0–100 | 100 | Cutoff 40 Hz · 300^v |
| fe | VESSEL | ELASTIC | 0–100 | 0 | Q = 0.707 + 11v² |
| fp | VESSEL | PRESSURE | 0–100 | 0 | Drive 0 to +24 dB |
| rr | VEIN | RETURN | 0–100 | 0 | Loop gain 0.95v² |
| rv | VEIN | VALVE | 0–100 | 0 | Gates the loop to the heartbeat |
| rd | VEIN | DAMP | 0–100 | 0 | Loop low-pass 18 kHz · 2^(−6v) |
| vi | VEIN | VISCOSITY | 0–100 | 0 | Slew 1 ms · 2^(10v) |
| pl | VEIN | PLAQUE | 0–100 | 0 | Asymmetric shaping and cutoff noise |
| df | VEIN | DRIFT | 0–100 | 0 | Pitch ±15 cents·v, cutoff ±5 %·v |
| of | OXYGEN | FEEDS | VESSEL / CELLS / BOTH | VESSEL | Destination |
| os | OXYGEN | SAT | 0–100 | 100 | Peak level s; readout shows 70 + 0.3·v % |
| od | OXYGEN | DEPLETE | 0–100 | 0 | Decay 30 ms · 2^(8v) |
| ol | OXYGEN | FLOOR | 0–100 | 100 | Resting level s·v |
| ob | OXYGEN | BREATH | 0–100 | 0 | Depth 0.1·v of a 0.25 Hz sine |
| kc | CLOT | COAG | 0–100 | 0 | Dry to grains |
| ks | CLOT | SIZE | 0–100 | 50 | Grain 20 ms · 2^(4v) |
| kh | CLOT | SCAB | 0–100 | 0 | Window exponent 0.25 + 3·(1 − v) |
| kf | CLOT | FREEZE | OFF / ON | OFF | Forces COAG to 100 and stops capture |
| w1 | BLEED | WOUND | 0–100 | 0 | Chorus depth and cross-feed |
| w2 | BLEED | SPATTER | 0–100 | 0 | Delay tap level |
| w3 | BLEED | POOL | 0–100 | 50 | Reverb size 0.3–1.0 |
| w4 | BLEED | STAIN | 0–100 | 0 | RT60 0.3–20 s |
| w5 | BLEED | TONE | 0–100 | 60 | Wet tilt, dark to bright |
| w6 | BLEED | MIX | 0–100 | 0 | Wet/dry |
| ea | BODY | A | 0–100 | 0 | 1 ms · 2^(13.3v) |
| ed | BODY | D | 0–100 | 0 | 1 ms · 2^(13.3v) |
| es | BODY | S | 0–100 | 100 | Level |
| er | BODY | R | 0–100 | 10 | 1 ms · 2^(13.3v) |
| vm | OUTPUT | VOICE | POLY / MONO / LEGATO | POLY | Allocation |
| vn | OUTPUT | VOICES | 1–16 | 8 | Polyphony |
| vol | OUTPUT | MASTER | 0–100 | 80 | Gain v³ |
