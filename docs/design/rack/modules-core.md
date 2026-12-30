# Bloody Rack: core module specifications

Status: implementation specification, version 1. Companion file: `rack-system.md` (signal standards, evaluation order, transport, patch format).
Control and jack ids, labels, ranges, defaults and units are taken unchanged from the UI mock-up `BloodyRack.dc.html` (final version; `ClassicRack.dc.html` is the same file with the other default skin) and the catalogue `rack_catalogue.json`. Every choice the mock-up leaves open is marked "(design decision)".

Module names, subtitles and labels in this file are those of the `blood` skin. The `classic` skin shows other names, subtitles and three other labels for the same modules (`rack-system.md` section 12); ids, controls, jacks and behaviour are identical in both skins. Version 1 mounts at most one module of each type.

Modules, in order: PULSE, ARTERY, PLATELET, MARROW, VESSEL, BODY, CLOT, LEECH, OXYGEN, TIDE, MUTATION, SUTURE, BLEED, DRAIN.

---

## Shared definitions

These definitions are used by every module section. They are normative.

### S1. Notation

| Symbol | Meaning |
|---|---|
| fs | Host sample rate in Hz. |
| K(id) | Smoothed panel value of knob `id` (5 ms one-pole, `rack-system.md` section 5.3). For a stepped knob: its integer value, unsmoothed. |
| u(id) | Normalised knob value: (K(id) − min) / (max − min), 0 … 1. |
| S(id) | State of a selector or stepper (0-based integer index) or of a toggle (true / false). |
| type code | The letter in brackets after a jack's signal, `a` audio, `p` pitch, `m` cv, `g` gate, `c` clock, is the jack's signal type from the mock-up. It sets the cable colour of an output and has no effect on processing (`rack-system.md` section 2.1). |
| display colours | "Red", "gold" and "blue" in the Display sections are the three display colour slots 0, 1, 2 of the active skin (`rack-system.md` section 12.4). |
| V(id) | Voltage at input jack `id` for the current sample (0 V when unpatched, unless the Inputs table gives a normalled value). |
| O(id) | Voltage written to output jack `id`. The hard limit clamp(O, −12, +12) is applied to every output after the algorithm and is not repeated in the steps. |
| patched(id) | True when a cable is connected to input jack `id`. |
| clamp(x, lo, hi) | min(max(x, lo), hi). |
| frac(x) | x − floor(x). |
| 2^x, a^x | Power functions. |

Knob ids and jack ids are separate namespaces: `ve.cut` is both a knob and an input jack. K(), u() and S() always refer to controls; V() and O() always refer to jacks.

Unless a step says otherwise, steps run once per sample in the listed order, and all state variables are 64-bit floats.

### S2. Edge detection and trigger pulses

- **Schmitt(x, h)**: h = true if x > 2.0; h = false if x < 1.0; else unchanged. Initial h = false. "Rising edge of jack J" means: Schmitt state of J was false before this sample and is true after it.
- **Trigger pulse generator** with counter c (initial 0): "fire" sets c = ceil(0.001 · fs). Each sample: output = +10 V if c > 0 else 0 V; then if c > 0, c −= 1.

### S3. Pitch

f(V) = 261.626 Hz · 2^V.

### S4. Band-limited oscillator primitives

Phase φ is in [0, 1). d is the phase increment per (over)sample of that oscillator, limited to d ≤ 0.45.

```
polyBLEP(t, d):
  if t < d:        x = t / d;        return 2x − x² − 1
  if t > 1 − d:    x = (t − 1) / d;  return x² + 2x + 1
  return 0

polyBLAMP(t, d):
  if t < d:        x = t / d − 1;        return −x³ / 3
  if t > 1 − d:    x = (t − 1) / d + 1;  return  x³ / 3
  return 0

SAW(φ, d)    = 1 − 2φ + polyBLEP(φ, d)                                  # falling ramp, +1 at φ = 0
SQR(φ, w, d) = (φ < w ? +1 : −1) + polyBLEP(φ, d) − polyBLEP(frac(φ + 1 − w), d)
TRI(φ, d)    = 1 − 4·|φ − 0.5| + 4d·(polyBLAMP(φ, d) − polyBLAMP(frac(φ + 0.5), d))   # −1 at φ = 0, +1 at φ = 0.5
```

All three return values in about −1 … +1.

### S5. Filters

- **One-pole low-pass** LP1(fc): a = 1 − exp(−2π · fc / fs); y += a · (x − y). State y, initial 0.
- **One-pole high-pass** HP1(fc): output = x − LP1(fc)(x).
- **Smoothing with time constant τ**: a = 1 − exp(−1 / (τ · fs)); y += a · (target − y).
- **TPT state-variable filter** SVF(fc, Q) (zero-delay-feedback, trapezoidal integrators). States ic1 = 0, ic2 = 0.

  ```
  g  = tan(π · fc / fs)
  k  = 1 / Q
  a1 = 1 / (1 + g·(g + k));  a2 = g·a1;  a3 = g·a2
  v3 = x − ic2
  v1 = a1·ic1 + a2·v3
  v2 = ic2 + a2·ic1 + a3·v3
  ic1 = 2·v1 − ic1
  ic2 = 2·v2 − ic2
  LOW = v2;  BAND = v1;  HIGH = x − k·v1 − v2
  ```

  LOW, BAND and HIGH are 12 dB/octave responses. All three have gain Q at fc. BAND is the non-normalised band-pass (gain Q at fc, falling 6 dB/octave on both sides). VESSEL uses this response for its BAND setting (design decision).

### S6. Delay lines and interpolation

A delay line is a circular buffer. In every sample all reads happen before the write. x[j] denotes the sample written j samples ago (j ≥ 1).

- **Linear read** at delay D (D ≥ 1): i = floor(D), t = D − i; out = (1 − t) · x[i] + t · x[i + 1].
- **Hermite read** (4-point, 3rd-order Catmull-Rom) at delay D (D ≥ 2): i = floor(D), t = D − i; ym = x[i − 1], y0 = x[i], y1 = x[i + 1], y2 = x[i + 2];

  ```
  c1 = 0.5·(y1 − ym)
  c2 = ym − 2.5·y0 + 2·y1 − 0.5·y2
  c3 = 0.5·(y2 − ym) + 1.5·(y0 − y1)
  out = ((c3·t + c2)·t + c1)·t + y0
  ```

Buffer sizes are given in seconds; the buffer holds ceil(seconds · fs) + 4 samples and is cleared to 0 at initialisation.

### S7. Random numbers

- Generator: **xorshift32**. State x is an unsigned 32-bit integer, never 0.
  `x ^= x << 13;  x ^= x >> 17;  x ^= x << 5;` (all operations modulo 2^32).
- rnd() = x / 2^32, uniform in [0, 1). rnd2() = 2 · rnd() − 1, uniform in [−1, 1).
- Seeding rule. Each generator has a stream index s (0, 1, 2 … within its module). seed = FNV1a32(module id as UTF-8, for example the two bytes of "ar") XOR globals.seed XOR (s · 0x9E3779B9 mod 2^32). If the result is 0, use 0x6D2B79F5. FNV1a32: h = 0x811C9DC5; for each byte: h ^= byte; h = (h · 0x01000193) mod 2^32.
- Generators are seeded when the module is mounted, when a patch is loaded, when fs changes and when the NaN rule resets the module. The same patch therefore produces the same random sequences after every load.

### S8. Saturation

- sat(x, c) = c · tanh(x / c): unity gain for small signals, ceiling ±c volts.
- **Anti-aliased tanh** ADAA(x) (first-order antiderivative method). State xp, initial 0. F(x) = |x| + ln(1 + exp(−2·|x|)) − ln 2.
  If |x − xp| < 1e−5: y = tanh(0.5 · (x + xp)); else y = (F(x) − F(xp)) / (x − xp). Then xp = x.

### S9. Oversampling by 2

Used by PLATELET. The module core runs at fs2 = 2 · fs: two "subsamples" per sample. Each subsample output is pushed into a 31-tap FIR history; one decimated output is produced per sample, after the second subsample.

```
h[n] = w[n] · 0.5 · sinc((n − 15) / 2),   n = 0 … 30
sinc(x) = sin(πx) / (πx), sinc(0) = 1
w[n] = 0.42 − 0.5·cos(2πn / 30) + 0.08·cos(4πn / 30)
h is then scaled so that Σ h[n] = 1
out = Σ h[n] · z[n],  z[0] = newest subsample, z[30] = oldest
```

The history z is cleared to 0 at initialisation. The decimator adds a latency of 7.5 samples at fs.

### S10. Envelope curve shape

shape(p, k) maps a linear phase p in 0 … 1 to a curved 0 … 1 ramp:

```
shape(p, k) = p                                  if |k| < 0.001
            = (1 − exp(−k·p)) / (1 − exp(−k))    otherwise
```

k > 0 gives a fast start and a slow finish (the shape of a capacitor charging; at k = 6 the stage is an exponential with time constant T / 6 truncated at its end time T). k < 0 gives a slow start and a fast finish. Stage times T are always the **total duration** of the stage, from its start value to its end value.

---

## PULSE · midi to cv
HP: 8 · Category: I/O · Mock-up id: `pu`

**Purpose.** PULSE converts note events from the on-screen keyboard and MIDI input into pitch, gate and velocity voltages, and outputs the rack's clock. It is the only module that receives note events and the only source of the transport clock. It is monophonic with last-note priority.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `pu.glide` | GLIDE | knob | 0 … 100 % | 0 | g = u(`pu.glide`). g = 0: no glide. g > 0: glide time constant τ = 0.001 s · 1000^g (1 ms … 1 s, exponential taper) (design decision). |
| `pu.oct` | OCTAVE | stepped knob | −2 … 2 | 0 | Pitch offset in volts = K(`pu.oct`) (1 V per step, integer). |
| `pu.bend` | BEND | knob | 0 … 12 st | 2 | Bend range in volts = K(`pu.bend`) / 12 (linear, semitones). |
| `pu.div` | CLK DIV | stepped knob | 1 … 8 | 2 | Clock divisor D = K(`pu.div`), integer. One clock period = D sixteenth notes. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| (none) | | | | PULSE has no input jacks. Its inputs are note events and the transport (`rack-system.md` sections 8 and 10). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `pu.pitch` PITCH | pitch (`p`) | −5 … +5.6 V for MIDI notes 0 … 127 at OCTAVE 0 | 1 V/octave pitch of the current note after glide, plus octave offset and bend. |
| `pu.gate` GATE | gate (`g`) | 0 or +10 V | +10 V while at least one note is held. |
| `pu.vel` VEL | unipolar CV (`m`) | 0.08 … +10 V | 10 V · velocity / 127 of the most recent note-on. |
| `pu.clk` CLOCK | clock (`c`) | 0 or +10 V | 50 % duty clock derived from the transport, divided by CLK DIV. Typed clock, so its cables take the clock colour. |

### Algorithm
State: `held` = empty list of note numbers (capacity 16), `note` = 48, `vel` = 100, `gate` = false, `bendT` = 0 (bend target), `bendS` = 0 (smoothed bend), `pv` = −1.0 V (glided pitch; equals (48 − 60) / 12).

Per event (events are applied at the start of the block in which they arrive, in arrival order):

1. noteOn(n, v): remove n from `held` if present; if `held` has 16 entries remove the oldest; append n. Set `note` = n, `vel` = v, `gate` = true. A note-on while another note is held does not lower the gate (legato; design decision).
2. noteOff(n): remove n from `held`. If `held` is empty: `gate` = false; `note` keeps its value. Otherwise: `note` = the last entry of `held`; `gate` stays true; `vel` is unchanged.
3. bend(b): `bendT` = clamp(b, −1, 1). The source is the on-screen pitch wheel or MIDI pitch bend.
4. mod(v): ignored. PULSE has no output for the mod wheel in version 1 (`rack-system.md` section 10.1).

Per sample:

1. target = (`note` − 60) / 12.
2. Glide: g = u(`pu.glide`). If g = 0: `pv` = target. Otherwise τ = 0.001 · 1000^g and `pv` += (1 − exp(−1 / (τ · fs))) · (target − `pv`). Glide applies to every note change, legato or not (design decision).
3. Bend smoothing: `bendS` += (1 − exp(−1 / (0.005 · fs))) · (`bendT` − `bendS`).
4. O(`pu.pitch`) = `pv` + K(`pu.oct`) + `bendS` · K(`pu.bend`) / 12.
5. O(`pu.gate`) = +10 V if `gate` else 0 V.
6. O(`pu.vel`) = 10 · `vel` / 127.
7. Clock: read the transport variables run, tick and phi16. D = K(`pu.div`). If run is false: O(`pu.clk`) = 0 V. Otherwise pos = ((tick mod D) + phi16) / D and O(`pu.clk`) = +10 V if pos < 0.5 else 0 V.

PULSE uses no random generator and no filter.

### Display
Gold. T1: name of `note` (C, C#, … with octave number floor(note / 12) − 1). T2: "GATE" while `gate` is true; otherwise, while the transport runs, "CLK *" during the high half of the clock and "CLK" during the low half; otherwise "IDLE". Trace: O(`pu.gate`) over the most recent 2.0 s, drawn in the lower part of the display (0 V at the bottom, +10 V at the top).

### Edge cases
- Before the first note event: PITCH = −1 V + octave offset (note 48, C3), GATE = 0 V, VEL = 7.87 V (velocity 100, so that a patched VEL is usable before the first note) (design decision).
- Releasing the newest of several held notes returns the pitch to the previous held note without a new gate edge. Patch a separate trigger into an envelope's RETRIG to retrigger.
- More than 16 held notes: the oldest is forgotten; its note-off is then ignored.
- GLIDE at 0 changes pitch in one sample. The first note after mounting glides from C3.
- Transport stopped: CLOCK stays at 0 V; note outputs work normally.
- CLK DIV changed while running: the clock position is recomputed on the next sample; one pulse is shortened or lengthened.
- PULSE ejected: note, wheel and clock events have no destination; modules that were patched to it read their unpatched values.

---

## ARTERY · analog vco
HP: 12 · Category: SOURCES · Mock-up id: `ar`

**Purpose.** ARTERY is a single voltage-controlled oscillator with three simultaneous band-limited outputs: sawtooth, variable-width pulse and triangle. It offers exponential FM, pulse-width modulation and a slow random pitch drift that makes several oscillators beat against each other.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ar.rng` | RANGE (stepper, list 32', 16', 8', 4', 2') | stepper | index 0 … 4 | 2 (8') | Octave offset in volts = S(`ar.rng`) − 2 (−2, −1, 0, +1, +2 V). |
| `ar.tune` | TUNE | knob | −12 … 12 st | 0 | Pitch offset in volts = K(`ar.tune`) / 12 (linear in semitones). |
| `ar.fine` | FINE | knob | −50 … 50 ct | 0 | Pitch offset in volts = K(`ar.fine`) / 1200 (linear in cents). |
| `ar.width` | WIDTH | knob | 5 … 95 % | 50 | Base pulse width w0 = K(`ar.width`) / 100 (fraction of the period that the pulse is high). |
| `ar.fm` | FM | knob | 0 … 100 % | 0 | FM attenuator a_fm = u(`ar.fm`), linear. At 100 % the FM input is 1 V/octave. Exponential FM (design decision). |
| `ar.pwm` | PWM | knob | 0 … 100 % | 0 | PWM attenuator a_pw = u(`ar.pwm`), linear. At 100 %, ±5 V moves the width by ±50 percentage points. |
| `ar.drift` | DRIFT | knob | 0 … 100 % | 10 | Drift depth in cents = 20 · u(`ar.drift`) (linear; peak deviation). The drift generator of Algorithm step 1 is a design decision. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ar.voct` V/OCT | pitch (`p`) | −5 … +5 V | 0 V | Added to the pitch sum, 1 V/octave. |
| `ar.fm` FM | audio or CV (`m`) | −5 … +5 V | 0 V | Exponential FM: adds a_fm · V(`ar.fm`) volts to the pitch sum. |
| `ar.pwm` PWM | bipolar CV (`m`) | −5 … +5 V | 0 V | Pulse width w = clamp(w0 + a_pw · V(`ar.pwm`) / 10, 0.05, 0.95). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ar.saw` SAW | audio (`a`) | ±5 V | 5 V · SAW (falling ramp). |
| `ar.pul` PULSE | audio (`a`) | ±5 V | 5 V · SQR with width w. Not DC-compensated: at widths other than 50 % the output has a DC offset of 5 V · (2w − 1). |
| `ar.tri` TRI | audio (`a`) | ±5 V | 5 V · TRI. |

### Algorithm
State: phase φ = 0; drift generators: counters n1 = 0, n2 = 0, values a1 = 0, b1 = 0, a2 = 0, b2 = 0; one xorshift32 generator (stream 0).

Constants: N1 = round(1.0 · fs), N2 = round(0.13 · fs).

1. Drift (two linearly interpolated random sequences). If n1 = 0: a1 = b1; b1 = rnd2(). L1 = a1 + (b1 − a1) · n1 / N1. n1 = (n1 + 1) mod N1. The same with n2, a2, b2, N2 gives L2. drift_ct = 20 · u(`ar.drift`) · (0.6 · L1 + 0.4 · L2).
2. Pitch sum: P = V(`ar.voct`) + (S(`ar.rng`) − 2) + K(`ar.tune`) / 12 + K(`ar.fine`) / 1200 + u(`ar.fm`) · V(`ar.fm`) + drift_ct / 1200.
3. Frequency: f = clamp(261.626 · 2^P, 0.1 Hz, min(20000 Hz, 0.45 · fs)). d = f / fs.
4. Pulse width: w = clamp(K(`ar.width`) / 100 + u(`ar.pwm`) · V(`ar.pwm`) / 10, 0.05, 0.95).
5. Outputs, using the primitives of S4 (anti-aliasing: polyBLEP for saw and pulse, polyBLAMP for triangle):
   O(`ar.saw`) = 5 · SAW(φ, d); O(`ar.pul`) = 5 · SQR(φ, w, d); O(`ar.tri`) = 5 · TRI(φ, d).
6. Advance: φ = frac(φ + d).

All three outputs share the phase φ. There is no sync input and no oversampling. (design decision)

### Display
Red. Trace: the output that feeds the oldest cable leaving this module (SAW if no output is patched), window = 2 periods (2 / f seconds, limited to 0.004 … 1.0 s), ±5 V full height. T1: the label of the traced output ("SAW", "PULSE" or "TRI"). T2: the RANGE setting (32', 16', 8', 4', 2').

### Edge cases
- Nothing patched: free-runs at the frequency set by RANGE, TUNE and FINE (261.626 Hz at defaults), with drift.
- The frequency clamp makes the oscillator usable as an LFO down to 0.1 Hz; all three outputs stay at full amplitude at any frequency.
- Above about 0.2 · fs the two-sample polyBLEP corrections of adjacent edges overlap; the output stays bounded and some aliasing is accepted.
- Audio-rate signals into `ar.fm` give exponential FM; the pitch centre shifts upward with FM depth (a property of exponential FM).
- PWM beyond the limits is clamped at 5 % and 95 %; the pulse never becomes silent.
- DRIFT at 0 %: the pitch is exactly the pitch sum.
- RANGE changes take effect on the next sample without a phase reset.

---

## PLATELET · macro oscillator
HP: 16 · Category: SOURCES · Mock-up id: `pl`

**Purpose.** PLATELET is a digital oscillator with eight selectable synthesis engines that share three macro controls: DENSITY, COLOUR and FLOW. Each engine gives the macros its own meaning. The module includes an internal sub-oscillator (also used as an FM source), a level control with CV, and a decay envelope that turns it into a complete percussive voice when TRIG is patched.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `pl.eng` | ENGINE (stepper, list TWIN SAW, FOLDED, IRON FM, THROAT, HARMONIC, CHORD, SWARM, PLUCK) | stepper | index 0 … 7 | 2 (IRON FM) | Engine number E = S(`pl.eng`) + 1 (1 … 8). The classic skin shows engines 3 and 4 as 2-OP FM and FORMANT; the engines are the same. |
| `pl.freq` | FREQ | knob | −24 … 24 st | 0 | Pitch offset in volts = K(`pl.freq`) / 12 (linear in semitones). |
| `pl.dens` | DENSITY | knob | 0 … 100 | 40 | Macro a (before CV) = u(`pl.dens`), linear. Engine-specific meaning: see Algorithm. |
| `pl.col` | COLOUR | knob | 0 … 100 | 55 | Macro b (before CV) = u(`pl.col`), linear. |
| `pl.flow` | FLOW | knob | 0 … 100 | 30 | Macro c (before CV) = u(`pl.flow`), linear. |
| `pl.level` | LEVEL | knob | 0 … 100 % | 80 | Linear amplitude gain u(`pl.level`) (0 … 1; 100 % = ±5 V nominal). |
| `pl.decay` | DECAY | knob | 0 … 100 % | 50 | Engines 1 … 7: envelope decay time constant τ_d = 0.005 s · 800^u (5 ms … 4 s, exponential taper). Engine 8: string decay time T60 = 0.1 s · 100^u (0.1 … 10 s). The presence of a TRIG cable enables the envelope (design decision). |
| `pl.fm` | FM | knob | 0 … 100 % | 0 | Linear FM index β = u(`pl.fm`) (0 … 1). The modulator is the internal sub-oscillator (design decision: the panel has an FM knob and no FM input). |
| `pl.sub` | SUB | knob | 0 … 100 % | 0 | Sub mix sb = u(`pl.sub`): main output = (1 − 0.5 · sb) · engine + 0.5 · sb · sub sine. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `pl.voct` V/OCT | pitch (`p`) | −5 … +5 V | 0 V | Added to the pitch sum, 1 V/octave. |
| `pl.trig` TRIG | trigger or gate (`g`) | 0 … +10 V | 0 V (no cable: drone mode) | Rising edge starts the decay envelope (engines 1 … 7) or plucks the string (engine 8). The presence of a cable switches the envelope on. |
| `pl.col` COLOUR | CV (`m`) | −5 … +10 V | 0 V | b = clamp(u(`pl.col`) + V(`pl.col`) / 10, 0, 1). |
| `pl.flow` FLOW | CV (`m`) | −5 … +10 V | 0 V | c = clamp(u(`pl.flow`) + V(`pl.flow`) / 10, 0, 1). |
| `pl.dens` DENSITY | CV (`m`) | −5 … +10 V | 0 V | a = clamp(u(`pl.dens`) + V(`pl.dens`) / 10, 0, 1). |
| `pl.lvl` LEVEL | unipolar CV (`m`) | 0 … +10 V | +10 V (normalled) | Gain G = u(`pl.level`) · clamp(V(`pl.lvl`) / 10, 0, 1). Multiplicative, so the input works as a built-in linear VCA (design decision; this replaces the default additive rule). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `pl.out` OUT | audio (`a`) | ±5 V nominal | 5 V · G · env · ((1 − 0.5 · sb) · engine output + 0.5 · sb · sub sine), decimated to fs. |
| `pl.aux` AUX | audio (`a`) | ±5 V | 5 V · G · env · sub sine (one octave below the engine pitch), decimated to fs. Independent of the SUB knob (design decision). |

### Algorithm
The oscillator core runs at fs2 = 2 · fs (S9). All eight engines are oversampled, not only the nonlinear ones (design decision). Anti-aliasing: polyBLEP for all saw and square shapes, harmonic fading for the additive engine, a pitch-dependent index limit for FOLDED and IRON FM, and the 2× oversampling with the S9 decimator for everything else.

Common state: master phase φ = 0; sub phase φs = 0; envelope `env` = 0 with stage `est` = IDLE; envelope mix `em` = 1; fade-in gain `fi` = 1; two S9 decimators (OUT and AUX); xorshift32 generators: stream 0 (SWARM phases), stream 1 (PLUCK noise). Engine state is listed per engine and is set to its initial values whenever the engine is selected.

Per sample (at fs):

1. Macros: a = clamp(u(`pl.dens`) + V(`pl.dens`) / 10, 0, 1); b = clamp(u(`pl.col`) + V(`pl.col`) / 10, 0, 1); c = clamp(u(`pl.flow`) + V(`pl.flow`) / 10, 0, 1).
2. Pitch: f0 = clamp(261.626 · 2^(V(`pl.voct`) + K(`pl.freq`) / 12), 8 Hz, min(10000 Hz, 0.2 · fs)). For engine 8 the lower limit is 20 Hz.
3. Gain: G = u(`pl.level`) · clamp(V(`pl.lvl`) / 10, 0, 1) (V = 10 when unpatched). β = u(`pl.fm`). sb = u(`pl.sub`).
4. Engine change: E is the running engine. If S(`pl.eng`) ≠ E: `fi` −= 1 / (0.005 · fs); when `fi` reaches 0: `fi` = 0, E = S(`pl.eng`), initialise its state. Otherwise `fi` = min(1, `fi` + 1 / (0.005 · fs)). (5 ms linear fade-out of the old engine, then 5 ms fade-in of the new one; design decision.) Steps 2, 6 and 7 use E. φ and φs are not reset.
5. Trigger: `tr` = rising edge of V(`pl.trig`).
6. Envelope (engines 1 … 7):
   - If `tr`: `est` = ATTACK.
   - ATTACK: `env` += 1 / (0.001 · fs); if `env` ≥ 1: `env` = 1, `est` = DECAY.
   - DECAY: `env` ·= exp(−1 / (τ_d · fs)), τ_d = 0.005 · 800^u(`pl.decay`); if `env` < 1e−5: `env` = 0, `est` = IDLE.
   - Envelope select: e_t = `env` if patched(`pl.trig`) and E ≠ 8, else 1. `em` += (1 − exp(−1 / (0.005 · fs))) · (e_t − `em`).
7. Run two subsamples. In each subsample:
   1. Sub oscillator: s_sub = sin(2π · φs); φs = frac(φs + 0.5 · f0 / fs2).
   2. Master increment with linear FM from the sub oscillator: inc = (f0 / fs2) · (1 + β · s_sub). inc is ≥ 0.
   3. y = output of engine E (below), using a, b, c, inc and φ.
   4. φ = frac(φ + inc).
   5. Push 5 · G · `em` · `fi` · ((1 − 0.5 · sb) · y + 0.5 · sb · s_sub) into the OUT decimator and 5 · G · `em` · `fi` · s_sub into the AUX decimator.
8. O(`pl.out`) = OUT decimator output; O(`pl.aux`) = AUX decimator output.

The three macros per engine (all eight recipes and macro assignments are design decisions; the mock-up fixes only the engine names):

| E | Name | DENSITY (a) | COLOUR (b) | FLOW (c) |
|---|---|---|---|---|
| 1 | TWIN SAW | Detune of the second saw, 0 … 1200 cents | Cross-fade from the two saws to a square wave | Phase offset of the second saw, 0 … 1 cycle |
| 2 | FOLDED | Amount of second harmonic added before the folder | Fold gain, 1 … 6 | Phase of the second harmonic, 0 … π |
| 3 | IRON FM | Modulator frequency ratio, 8 steps | Modulation index, 0 … 6 rad | Modulator self-feedback, 0 … 1.5 rad |
| 4 | THROAT | Formant sharpness (window exponent 1 … 5) | Vowel, A-E-I-O-U | Blend toward the plain fundamental |
| 5 | HARMONIC | Width of the harmonic bump | Centre harmonic, 1 … 12 | Attenuation of even harmonics |
| 6 | CHORD | Chord type, 8 steps | Voice waveform, sine to saw | Inversion, 0 … 3 |
| 7 | SWARM | Detune spread, 0 … ±1 semitone | Level of the six side saws | High-pass cutoff, 0.25 … 4 × f0 |
| 8 | PLUCK | Excitation brightness | String damping (loop brightness) | Pick position |

**Engine 1, TWIN SAW.** State: φ2 = 0.

1. r2 = 2^(a³) (detune 1200 · a³ cents). d1 = inc; d2 = r2 · inc.
2. θ2 = frac(φ2 + c).
3. y = (1 − b) · 0.5 · (SAW(φ, d1) + SAW(θ2, d2)) + b · SQR(φ, 0.5, d1).
4. φ2 = frac(φ2 + d2).

**Engine 2, FOLDED.** No extra state.

1. x = sin(2πφ) + a · sin(2π · frac(2φ) + π · c).
2. g = min(0.5π · (1 + 5b), max(0.5π, (1.5 · fs / f0 − 2) / (1 + 2a))); y = sin(g · x). (Sine wavefolder; a gain of 1 reproduces the input sine exactly. The limit keeps the highest strong partial below 1.5 · fs; it is inactive below f0 = 2.1 kHz.)

**Engine 3, IRON FM.** Two-operator phase modulation. State: φm = 0, m1 = 0, m2 = 0.

1. Ratio R = RATIOS[floor(min(a · 8, 7))], RATIOS = [0.5, 1, 1.414, 2, 3, 3.5, 5, 7] (design decision).
2. m = sin(2π · φm + 1.5 · c · 0.5 · (m1 + m2)); m2 = m1; m1 = m.
3. I = min(6 · b², max(0, (1.5 · fs − f0) / (R · f0) − 1)); y = sin(2π · φ + I · m). (The limit is inactive below f0 = 1.3 kHz.)
4. φm = frac(φm + R · inc).

**Engine 4, THROAT.** Pitch-synchronous formant synthesis: two sine bursts restart at every period of the master phase and are shaped by a decaying window. No extra state.

1. Vowel table (F1, F2 in Hz): A (730, 1090), E (530, 1840), I (270, 2290), O (570, 840), U (300, 870). v = 4 · b; i = floor(min(v, 3.999)); t = v − i; F1 and F2 are linear interpolations between vowel i and vowel i + 1 with weight t. Both are limited to 0.2 · fs.
2. Window: win = (1 − φ)^(1 + 4a).
3. burst = 0.6 · sin(2π · F1 · φ / f0) + 0.4 · sin(2π · F2 · φ / f0).
4. y = (1 − 0.5 · c) · win · burst + 0.5 · c · sin(2πφ).

Both bursts are 0 at φ = 0 and the window is 0 at φ = 1, so the waveform is continuous at the period boundary.

**Engine 5, HARMONIC.** Additive, 12 harmonics, all derived from the master phase. No extra state.

1. Centre hc = 1 + 11 · b. Width wd = 0.5 + 12 · a².
2. For h = 1 … 12: A_h = exp(−(h − hc)² / wd) · (1 if h is odd, else 1 − c). A_h is then multiplied by clamp((0.45 · fs − h · f0 · (1 + β)) / (0.045 · fs), 0, 1) (linear fade over the last 10 % below 0.45 · fs, 0 above it).
3. norm = max(Σ A_h, 1e−6).
4. y = (Σ A_h · sin(2π · frac(h · φ))) / norm.

**Engine 6, CHORD.** Four voices. State: ψ_j = 0 for j = 0 … 3.

1. Chord table, semitones above the root (design decision), index q = floor(min(a · 8, 7)):

   | q | Name | Notes |
   |---|---|---|
   | 0 | fifth | 0, 7, 12, 19 |
   | 1 | sus4 | 0, 5, 7, 12 |
   | 2 | minor | 0, 3, 7, 12 |
   | 3 | minor 7 | 0, 3, 7, 10 |
   | 4 | minor 9 | 0, 3, 10, 14 |
   | 5 | major 9 | 0, 4, 11, 14 |
   | 6 | major 7 | 0, 4, 7, 11 |
   | 7 | major | 0, 4, 7, 12 |

2. Inversion: ninv = floor(min(c · 4, 3)). Add 12 semitones to the first ninv notes of the list.
3. For each voice j with semitone value st_j: d_j = 2^(st_j / 12) · inc; v_j = (1 − b) · sin(2π · ψ_j) + b · SAW(ψ_j, d_j); ψ_j = frac(ψ_j + d_j).
4. y = 0.35 · Σ v_j.

**Engine 7, SWARM.** Seven saws. State: ψ_j = rnd() from stream 0 for j = 0 … 6 (drawn when the engine is initialised); one TPT one-pole high-pass state z = 0.

1. Offsets OFF = [−1.00, −0.63, −0.21, 0, +0.19, +0.67, +0.94]. Spread sp = a² semitones. d_j = 2^(sp · OFF_j / 12) · inc.
2. s_j = SAW(ψ_j, d_j); ψ_j = frac(ψ_j + d_j). Voice 3 (offset 0) is the centre voice.
3. mix = 0.6 · (s_3 + b · Σ_{j ≠ 3} s_j) / sqrt(1 + 6 · b²).
4. High-pass (TPT one-pole): fc = min(0.25 · f0 · 16^c, 0.45 · fs2); g = tan(π · fc / fs2); v = (mix − z) · g / (1 + g); lp = v + z; z = lp + v; y = mix − lp.

**Engine 8, PLUCK.** Plucked string (delay loop with a damping filter). State: string delay line of 0.06 s at fs2; excitation history line of 0.06 s at fs2; loop filter state lpS = 0; excitation filter state lpE = 0; burst counter nb = 0; `lastV` = V(`pl.voct`) at initialisation.

1. Pluck condition: if patched(`pl.trig`): pluck on `tr`. Otherwise (design decision): pluck when the engine is selected, and whenever |V(`pl.voct`) − `lastV`| ≥ 1/24 V; on each pluck `lastV` = V(`pl.voct`).
2. On a pluck: nb = round(fs2 / f0).
3. Excitation: n = 0.5 · rnd2() (stream 1) if nb > 0 else 0; if nb > 0: nb −= 1. lpE += aE · (n − lpE), aE = 1 − exp(−2π · fE / fs2), fE = min(f0 · 2^(1 + 6a), 0.45 · fs2). Write lpE to the excitation history. Pick comb: ex = lpE − (history value max(1, round((0.02 + 0.48 · c) · fs2 / f0)) subsamples ago).
4. Loop filter coefficient: fB = min(f0 · 2^(1 + 6b), 0.45 · fs2); aB = 1 − exp(−2π · fB / fs2); p = 1 − aB.
5. Loop delay: fx = max(f0 · (1 + β · s_sub), 20 Hz); ω = 2π · fx / fs2; Dlp = atan2(p · sin ω, 1 − p · cos ω) / ω (phase delay of the loop filter in subsamples); Dr = max(fs2 / fx − Dlp, 4).
6. r = Hermite read of the string line at delay Dr. lpS += aB · (r − lpS).
7. Loop gain: gL = min(10^(−3 / (T60 · f0)), 0.9999), T60 = 0.1 · 100^u(`pl.decay`).
8. Write ex + gL · lpS to the string line. y = r.

The amplitude envelope of step 6 of the common algorithm is bypassed for engine 8 (e_t = 1); the string's own decay shapes the note.

### Display
Gold. T1: "<E> <engine name>" (engine 3 shows "3 IRON FM"). T2: "D<K(pl.dens)> C<K(pl.col)> F<K(pl.flow)>" with the knob values as integers (the default patch shows "D40 C55 F30"). Trace: O(`pl.out`), window 2 / f0 seconds (limited to 0.004 … 0.25 s), ±5 V full height.

### Edge cases
- TRIG unpatched: engines 1 … 7 sound continuously (drone) at the LEVEL setting; DECAY has no effect on them. Engine 8 plucks on every pitch change of at least half a semitone at V/OCT.
- TRIG patched, no trigger yet: silence for engines 1 … 7.
- A trigger during ATTACK or DECAY restarts the attack from the current envelope level (no click, no reset to 0).
- Patching or unpatching TRIG cross-fades between envelope and drone over 5 ms.
- LEVEL input below 0 V: gain 0. Above +10 V: gain limited to the LEVEL knob value.
- Engine switch while sounding: the running engine fades out over 5 ms, then the new engine starts from its initial state with a 5 ms fade-in. Switching back within the fade-out keeps the running engine. The string of engine 8 is cleared.
- FM at 100 %: the instantaneous frequency swings between 0 and 2 · f0 at half the note frequency. It never goes negative.
- Stepped macros (IRON FM ratio, CHORD type and inversion) change on the sample their threshold is crossed; with CV modulation near a threshold they switch at audio rate.
- HARMONIC with all harmonics above the limit: silent main output; AUX still carries the sub sine.
- Peak level above ±5 V occurs in SWARM (up to about ±8 V) and in CHORD; the ±12 V output limit applies.

---

## MARROW · modal resonator
HP: 12 · Category: FILTERS · Mock-up id: `ma`

**Purpose.** MARROW is a bank of 16 tuned resonators that sounds like a struck bar, a stiff string or a hollow tube. It is excited by a trigger at STRIKE, by any audio signal at IN, or by both. STIFF moves the mode frequencies, BRIGHT sets how much the upper modes are excited and how fast they die, and the strike position knob removes groups of modes.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ma.mode` | MODAL / STRING / CAVITY | selector | index 0 … 2 | 0 (MODAL) | Selects the mode-ratio formula (Algorithm step 3). |
| `ma.pitch` | PITCH | knob | −24 … 24 st | 0 | Pitch offset in volts = K(`ma.pitch`) / 12. |
| `ma.stiff` | STIFF | knob | 0 … 100 | 30 | s = u(`ma.stiff`), linear; inharmonicity parameter of the mode-ratio formula. |
| `ma.bright` | BRIGHT | knob | 0 … 100 | 60 | br = u(`ma.bright`), linear. Mode excitation slope exp(−1.2 · (1 − br) · (k − 1)) and damping exponent 0.3 + 1.2 · (1 − br). |
| `ma.decay` | DECAY | knob | 0 … 100 | 70 | T60 of the lowest mode = 0.05 s · 400^dc (0.05 … 20 s, exponential taper), dc from the knob and the DECAY input. |
| `ma.pos` | STRIKE | knob | 0 … 100 | 25 | Strike position ps = 0.02 + 0.48 · u(`ma.pos`) (fraction of the resonator length, 0.02 … 0.5). |
| `ma.mix` | MIX | knob | 0 … 100 % | 60 | Linear dry/wet cross-fade mx = u(`ma.mix`). Forced to 1 when IN is unpatched (as in the mock-up). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ma.in` IN | audio (`a`) | ±5 V | 0 V | Excites all modes with gain 0.25 / 5 V; also the dry signal of the MIX cross-fade. The gain 0.25 is a starting value (design decision). |
| `ma.strike` STRIKE | trigger or gate (`g`) | 0 … +10 V | 0 V | Rising edge: unit-amplitude strike of every mode. The strike strength is fixed; the trigger voltage is not measured (design decision). |
| `ma.voct` V/OCT | pitch (`p`) | −5 … +5 V | 0 V | Added to the pitch sum, 1 V/octave. |
| `ma.dec` DECAY | CV (`m`) | −5 … +10 V | 0 V | dc = clamp(u(`ma.decay`) + V(`ma.dec`) / 10, 0, 1). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ma.out` OUT | audio (`a`) | ±8 V wet ceiling plus dry | (1 − mx) · V(`ma.in`) + mx · wet. |
| `ma.aux` AUX | audio (`a`) | ±8 V | Wet only, with the sign of every second mode inverted (a different pick-up position; pairs with OUT for stereo) (design decision). |

### Algorithm
State: 16 SVFs (S5), each with ic1 = 0, ic2 = 0; coefficient sets (g_k, kq_k, A_k) for k = 1 … 16; control counter cc = 0. No random generator.

1. Controls: s = u(`ma.stiff`); br = u(`ma.bright`); dc = clamp(u(`ma.decay`) + V(`ma.dec`) / 10, 0, 1); ps = 0.02 + 0.48 · u(`ma.pos`); mx = u(`ma.mix`) if patched(`ma.in`) else 1.
2. Fundamental: f0 = clamp(261.626 · 2^(V(`ma.voct`) + K(`ma.pitch`) / 12), 16 Hz, 0.2 · fs).
3. Every 16th sample (when cc = 0; cc = (cc + 1) mod 16), recompute for k = 1 … 16 (design decision: coefficients are held for 16 samples):
   - Mode ratio r_k by S(`ma.mode`) (16 modes; the three ratio formulas are design decisions):

     | Index | Name | r_k | Ratios 1 … 6 at s = 0 | at s = 1 |
     |---|---|---|---|---|
     | 0 | MODAL | k^(1.2 + s) | 1, 2.30, 3.74, 5.28, 6.90, 8.59 | 1, 4.59, 11.21, 21.11, 34.49, 51.51 |
     | 1 | STRING | k · sqrt((1 + B · k²) / (1 + B)), B = 1e−5 · 2000^s | 1, 2.000, 3.000, 4.000, 5.001, 6.001 | 1, 2.058, 3.227, 4.550, 6.063, 7.791 |
     | 2 | CAVITY | (2k − 1)^(1 − 0.35 · s) | 1, 3, 5, 7, 9, 11 | 1, 2.04, 2.85, 3.54, 4.17, 4.75 |

   - f_k = f0 · r_k.
   - Fade near the upper limit: m_k = clamp((0.45 · fs − f_k) / (0.05 · fs), 0, 1).
   - Decay: T1 = 0.05 · 400^dc; T60_k = T1 · r_k^(−(0.3 + 1.2 · (1 − br))); Q_k = max(0.5, π · f_k · T60_k / 6.908).
   - g_k = tan(π · min(f_k, 0.45 · fs) / fs); kq_k = 1 / Q_k.
   - Excitation weight: A_k = exp(−1.2 · (1 − br) · (k − 1)) · sin(π · k · ps) · m_k.
   - norm = max(sqrt(Σ A_k²), 1e−6).
4. Excitation: st = 1 if V(`ma.strike`) has a rising edge on this sample, else 0. xin = 0.25 · V(`ma.in`) / 5.
5. For each mode k: input x_k = A_k · (st / (2 · g_k) + xin). Run SVF with g_k and kq_k; take b_k = BAND. (The factor 1 / (2 · g_k) makes a strike ring at amplitude about A_k regardless of the mode frequency.)
6. Sums: S1 = Σ b_k; S2 = Σ (−1)^(k−1) · b_k.
7. wet = sat(5 · S1 / norm, 8); waux = sat(5 · S2 / norm, 8) (S8).
8. O(`ma.out`) = (1 − mx) · V(`ma.in`) + mx · wet. O(`ma.aux`) = waux.

### Display
Red. T1: the selected mode name ("MODAL", "STRING" or "CAVITY"). Trace: O(`ma.out`), window 4 / f0 seconds (limited to 0.004 … 0.25 s), ±5 V full height.

### Edge cases
- Nothing patched: silence. The module needs a trigger at STRIKE or audio at IN.
- IN unpatched: MIX is ignored and OUT is fully wet. IN patched with MIX at 0 %: OUT is the dry input; AUX still carries the resonator.
- A new strike while ringing adds to the ringing modes (no reset); depending on phase a mode gets louder or quieter.
- A gate held high at STRIKE produces one strike; a new strike needs a new rising edge.
- Modes above 0.45 · fs are silent; between 0.40 · fs and 0.45 · fs they fade linearly. At high pitch with MODAL and high STIFF only a few modes remain.
- Strike position 0.5 (knob at 100): all even-numbered modes have zero weight.
- A loud sustained input at a mode frequency with long DECAY is limited by the ±8 V soft saturation.
- Selector, STIFF and pitch changes while ringing retune the running filters; the stored energy continues at the new frequencies.
- DECAY modulation applies to the ringing sound within 16 samples.

---

## VESSEL · filter
HP: 12 · Category: FILTERS · Mock-up id: `ve`

**Purpose.** VESSEL is a 12 dB/octave state-variable filter with low-pass, band-pass and high-pass responses, a two-input mixer with drive at its input, and three cutoff modulation paths: the CUTOFF input through a bipolar attenuator, keyboard tracking from V/OCT, and the knob.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ve.mode` | LOW / BAND / HIGH | selector | index 0 … 2 | 0 (LOW) | Selects the SVF output: LOW, BAND or HIGH (S5). |
| `ve.cut` | CUTOFF | knob | 0 … 100 | 58 | Base cutoff fb = 20 Hz · 1000^u (20 Hz … 20 kHz, exponential taper; 1.1 kHz at the default) (design decision). |
| `ve.res` | RES | knob | 0 … 100 | 35 | Resonance r (before CV) = u(`ve.res`); Q = 0.5 · 100^r (0.5 … 50, exponential taper). No self-oscillation (design decision). |
| `ve.drive` | DRIVE | knob | 0 … 100 | 20 | Input gain gd = 10^(24 · u / 20) (0 … +24 dB, linear in dB) into a ±10 V tanh saturator (design decision). |
| `ve.env` | ENV AMT | knob | −100 … 100 | 40 | Attenuverter for the CUTOFF input: ea = K(`ve.env`) / 100 octaves per volt (−1 … +1). |
| `ve.key` | TRACK | knob | 0 … 100 % | 50 | Keyboard tracking kt = u(`ve.key`) octaves per volt of V/OCT (100 % = cutoff follows pitch exactly). |
| `ve.in2` | IN 2 | knob | 0 … 100 % | 60 | Linear gain of input 2: l2 = u(`ve.in2`). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ve.in1` IN 1 | audio (`a`) | ±5 V | 0 V | Mixed at unity gain. |
| `ve.in2` IN 2 | audio (`a`) | ±5 V | 0 V | Mixed at gain l2. |
| `ve.cut` CUTOFF | CV (`m`) | −5 … +10 V | 0 V | Cutoff shift of ea · V(`ve.cut`) octaves. |
| `ve.res` RES | CV (`m`) | −5 … +10 V | 0 V | r = clamp(u(`ve.res`) + V(`ve.res`) / 10, 0, 1). |
| `ve.voct` V/OCT | pitch (`p`) | −5 … +5 V | 0 V | Cutoff shift of kt · V(`ve.voct`) octaves. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ve.out` OUT | audio (`a`) | ±10 V before resonance gain | The selected SVF response of the driven input mix. |

### Algorithm
State: ADAA state xp = 0 (S8); compensator state cp = 0; SVF states ic1 = 0, ic2 = 0. No random generator. Anti-aliasing: first-order antiderivative anti-aliasing on the saturator; the filter itself is linear and runs at fs without oversampling.

1. Mix: x = V(`ve.in1`) + u(`ve.in2`) · V(`ve.in2`).
2. Drive: gd = 10^(24 · u(`ve.drive`) / 20). cp ← 1.5 · ADAA(gd · x / 10) − 0.5 · cp; xs = 10 · cp. (Saturator 10 V · tanh(gd · x / 10 V): at gd = 1 a ±5 V signal loses 0.7 dB.)
3. Cutoff: fc = clamp(20 · 1000^u(`ve.cut`) · 2^((K(`ve.env`) / 100) · V(`ve.cut`) + u(`ve.key`) · V(`ve.voct`)), 10 Hz, min(20000 Hz, 0.45 · fs)).
4. Resonance: r = clamp(u(`ve.res`) + V(`ve.res`) / 10, 0, 1); Q = 0.5 · 100^r.
5. Run SVF(fc, Q) on xs (coefficients computed every sample).
6. O(`ve.out`) = LOW if S(`ve.mode`) = 0, BAND if 1, HIGH if 2.

The saturator is placed before the filter only; there is no nonlinearity inside the filter loop (design decision). For small signals the ADAA is the average of two successive samples, which alone would cost 2.0 dB at 10 kHz and 5.1 dB at 15 kHz (fs = 48 kHz); the one-pole compensator cp, gain 1.5 / (1 + 0.5 z⁻¹), brings that to 0.3 dB and 1.0 dB.

### Display
Red. The display shows the magnitude response of the current filter, not a waveform: frequency axis 20 Hz … 20 kHz logarithmic across the width; vertical axis +22 dB at the text baseline to −42 dB at the bottom; curve = 20 · log10 |H(f)| of the selected response computed from the knob-only values fb and Q (CV not included), filled below the curve at 30 % opacity. T1: "LOW", "BAND" or "HIGH". T2: "CUT <K(ve.cut)>".

### Edge cases
- Both inputs unpatched: output 0 V (the filter does not self-oscillate).
- BAND and the resonant peaks of LOW and HIGH have gain Q at the cutoff, up to 34 dB at full RES; a signal at the cutoff frequency is limited by the ±12 V output clamp. Lower DRIVE or the source level for a clean resonant sound.
- ENV AMT negative: a rising CUTOFF voltage lowers the cutoff.
- Cutoff modulation is exponential and has no rate limit; audio-rate modulation is allowed. The trapezoidal SVF stays stable for any modulation because its coefficients are recomputed every sample.
- Selector changes switch the output tap on the next sample; all three responses share the same state, so there is no transient beyond the difference between the responses.
- DRIVE at 100 with hot inputs produces a near-square wave of ±10 V into the filter.

---

## BODY · vca mixer
HP: 8 · Category: AMPS & MIXERS · Mock-up id: `bo`

**Purpose.** BODY mixes two inputs and passes the sum through one voltage-controlled amplifier. The CV AMT knob sets how far the CV input closes the amplifier, the EXPO switch changes the control law from linear to exponential, and SOFT CLIP rounds off peaks.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `bo.la` | LEVEL A | knob | 0 … 100 % | 80 | Linear gain of input A: u(`bo.la`). |
| `bo.lb` | LEVEL B | knob | 0 … 100 % | 0 | Linear gain of input B: u(`bo.lb`). |
| `bo.gain` | GAIN | knob | 0 … 100 % | 80 | Linear master gain gm = 1.25 · u(`bo.gain`) (0 … 1.25; 80 % = unity; 100 % = +1.94 dB) (as in the mock-up). |
| `bo.cv` | CV AMT | knob | 0 … 100 % | 100 | CV depth am = u(`bo.cv`): control value ctl = (1 − am) + am · cvn. At 0 % the CV is ignored; at 100 % the CV fully controls the amplifier (design decision). |
| `bo.exp` | EXPO | toggle | off / on | off | Off: amplifier gain = ctl (linear). On: amplifier gain = (1000^ctl − 1) / 999 (exponential, 60 dB span, exactly 0 at ctl = 0 and 1 at ctl = 1) (design decision). |
| `bo.clip` | SOFT CLIP | toggle | off / on | off | On: output = sat(y, 8) (S8; ceiling ±8 V). (design decision) Off: no shaping (only the ±12 V limit). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `bo.ina` IN A | audio or CV (`a`) | ±5 V | 0 V | Mixed at gain u(`bo.la`). |
| `bo.inb` IN B | audio or CV (`a`) | ±5 V | 0 V | Mixed at gain u(`bo.lb`). |
| `bo.cv` CV | unipolar CV (`m`) | 0 … +10 V | +10 V (normalled) | cvn = clamp(V(`bo.cv`) / 10, 0, 1); see `bo.cv` knob. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `bo.out` OUT | audio (`a`) | ±12 V | Mixed inputs times master gain times amplifier gain, optionally soft-clipped. |

### Algorithm
BODY has no state. No random generator, no filter, no oversampling (design decision: the soft clipper is not anti-aliased).

1. mix = u(`bo.la`) · V(`bo.ina`) + u(`bo.lb`) · V(`bo.inb`).
2. cvn = clamp(V(`bo.cv`) / 10, 0, 1) (V = +10 V when unpatched). ctl = (1 − u(`bo.cv`)) + u(`bo.cv`) · cvn.
3. ga = (1000^ctl − 1) / 999 if S(`bo.exp`) is on, else ctl.
4. y = mix · 1.25 · u(`bo.gain`) · ga.
5. O(`bo.out`) = sat(y, 8) if S(`bo.clip`) is on, else y.

The module is DC-coupled: it processes control voltages as well as audio.

### Display
BODY has no display. The two toggle lamps show S(`bo.exp`) and S(`bo.clip`).

### Edge cases
- CV unpatched: the amplifier is fully open (ctl = 1) and the module is a two-input mixer.
- CV at or below 0 V with CV AMT at 100 %: complete silence in both linear and EXPO mode.
- CV above +10 V does not raise the gain above the GAIN setting.
- Negative CV is treated as 0 V; the amplifier does not invert.
- With SOFT CLIP off, sums above ±12 V are hard-limited.
- Toggling EXPO or SOFT CLIP while sounding changes the gain law on the next sample; a level step is audible when ctl is between 0 and 1.

---

## CLOT · granular texture
HP: 12 · Category: EFFECTS · Mock-up id: `cl`

**Purpose.** CLOT records its input continuously into a 4-second buffer and plays it back as overlapping grains spread across a stereo output. Grain position, length, rate and pitch are adjustable; FREEZE stops recording so that the grains keep reworking the captured sound. SCAB moves the texture from smooth and regular to hard-edged and irregular.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `cl.frz` | FREEZE | toggle | off / on | off | On: recording stops. Combined with the FREEZE input by logical OR. |
| `cl.pos` | POS | knob | 0 … 100 | 30 | Position p (before CV) = u(`cl.pos`). Grain start delay behind the record head = Dmin + p² · (Dmax − Dmin) (quadratic taper; Algorithm step 5). Buffer length 4 s (design decision). |
| `cl.size` | SIZE | knob | 0 … 100 | 45 | Grain duration Gs = 0.010 s · 50^z (10 … 500 ms, exponential taper), z from the knob and the SIZE input. |
| `cl.dens` | DENSITY | knob | 0 … 100 | 50 | Overlap ov = 0.5 · 16^u (0.5 … 8 simultaneous grains, exponential taper). Grain rate = ov / Gs grains per second (design decision). |
| `cl.scab` | SCAB | knob | 0 … 100 | 40 | sc = u(`cl.scab`). Window taper fraction α = 1 − 0.95 · sc (1 = smooth raised-cosine window, 0.05 = nearly rectangular) and timing jitter ±90 % · sc of the grain interval (design decision). The classic skin labels this knob TEXTURE. |
| `cl.pitch` | PITCH | knob | −12 … 12 st | 0 | Grain playback rate rt = 2^(K(`cl.pitch`) / 12) (0.5 … 2). |
| `cl.blend` | BLEND | knob | 0 … 100 % | 50 | Linear dry/wet cross-fade bl = u(`cl.blend`). Forced to 1 while frozen (as in the mock-up). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `cl.in` IN | audio (`a`) | ±5 V | 0 V | Recorded into the buffer; also the dry signal. |
| `cl.pos` POS | CV (`m`) | −5 … +10 V | 0 V | p = clamp(u(`cl.pos`) + V(`cl.pos`) / 10, 0, 1). |
| `cl.frz` FREEZE | gate (`g`) | 0 … +10 V | 0 V | Frozen while the Schmitt state is high (OR with the toggle). |
| `cl.size` SIZE | CV (`m`) | −5 … +10 V | 0 V | z = clamp(u(`cl.size`) + V(`cl.size`) / 10, 0, 1). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `cl.outl` OUT L | audio (`a`) | ±5 V nominal | (1 − bl) · input + bl · left grain sum. |
| `cl.outr` OUT R | audio (`a`) | ±5 V nominal | (1 − bl) · input + bl · right grain sum. |

### Algorithm
State: mono record buffer of B = 4.0 s (S6), write index wi = 0; record gain `rg` = 1; 32 grain voices, all inactive; scheduler countdown `cd` = 0 (samples); smoothed blend `bs` = u(`cl.blend`); one xorshift32 generator (stream 0). A grain voice holds: active flag, sample counter i, length Ng, start position sp (buffer index, float), rate rt, left gain gl, right gain gr, taper α.

1. Controls: p = clamp(u(`cl.pos`) + V(`cl.pos`) / 10, 0, 1); z = clamp(u(`cl.size`) + V(`cl.size`) / 10, 0, 1); Gs = 0.010 · 50^z; ov = 0.5 · 16^u(`cl.dens`); sc = u(`cl.scab`); rt = 2^(K(`cl.pitch`) / 12).
2. Freeze: fz = S(`cl.frz`) OR Schmitt state of V(`cl.frz`).
3. Record: `rg` moves towards (0 if fz else 1) by 1 / (0.005 · fs) per sample (X7). If `rg` > 0: buffer[wi] = `rg` · V(`cl.in`); wi = (wi + 1) mod buffer length. Otherwise nothing is written and wi does not move.
4. Scheduler: `cd` −= 1. If `cd` ≤ 0:
   - interval = (Gs · fs / ov) · (1 + 0.9 · sc · rnd2()); `cd` += max(1, interval).
   - Take the first inactive voice. If all 32 are active the grain is skipped.
   - Ng = max(16, round(Gs · fs)).
   - Start delay (step 5): sp = wi − D · fs (modulo the buffer length).
   - Pan: pn = rnd(); gl = cos(0.5π · pn); gr = sin(0.5π · pn) (equal-power, uniformly random position; design decision).
   - Latch rt and α = 1 − 0.95 · sc; i = 0; active = true.
5. Start delay D in seconds: Dmin = rt · Gs + 0.002; Dmax = B − Gs − 0.002; D = Dmin + p² · (Dmax − Dmin). These limits guarantee that a grain never reads past the record head and never falls out of the buffer, frozen or not.
6. For each active voice: x = i / (Ng − 1); window w = 0.5 · (1 − cos(2π · x / α)) if x < α / 2; w = 0.5 · (1 − cos(2π · (1 − x) / α)) if x > 1 − α / 2; else w = 1. Sample s = Hermite interpolation (S6 formula) of the buffer at index sp + i · rt (modulo the buffer length). wl += gl · w · s; wr += gr · w · s. i += 1; if i = Ng: active = false.
7. Normalise: nrm = 1 / sqrt(max(1, ov)). wetL = nrm · wl; wetR = nrm · wr.
8. Blend: target = 1 if fz else u(`cl.blend`); `bs` += (1 − exp(−1 / (0.005 · fs))) · (target − `bs`).
9. O(`cl.outl`) = (1 − `bs`) · V(`cl.in`) + `bs` · wetL. O(`cl.outr`) = (1 − `bs`) · V(`cl.in`) + `bs` · wetR.

### Display
Red. T1: "FROZEN" while fz is true, otherwise "GRAINS". Trace: O(`cl.outl`), window 0.1 s, ±5 V full height.

### Edge cases
- IN unpatched: the buffer fills with silence and the outputs go silent once the last recorded audio is older than 4 s. With FREEZE on, the frozen content keeps playing with IN unpatched.
- First 4 s after mounting: grains that start in the unrecorded part of the buffer are silent.
- While frozen the output is fully wet regardless of BLEND; the change is cross-faded over 5 ms.
- POS at 0 gives the shortest latency: one grain span plus 2 ms behind the input.
- Grains in flight keep the SIZE, PITCH, pan and window they started with; knob changes affect new grains only.
- With maximum DENSITY and maximum SCAB the jittered schedule can request more than 32 grains; extra grains are dropped.
- PITCH above 0 reads faster than recording; the start-delay rule prevents the read position from overtaking the record head.
- Freeze toggled during a grain: running grains continue to read. The recorded signal fades to 0 over 5 ms before recording stops and fades in over 5 ms when it resumes, so the buffer has no step at the splice.

---

## LEECH · tape delay
HP: 12 · Category: EFFECTS · Mock-up id: `le`

**Purpose.** LEECH is a mono delay modelled on a tape loop: changing the delay time bends the pitch of the repeats, the repeats lose treble and bass with every pass, the tape adds wow, flutter and hiss, and the record stage saturates. The delay time can be locked to a clock in musical ratios.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `le.sync` | CLOCK SYNC | toggle | off / on | off | On: delay time = measured clock period × a ratio chosen by TIME (Algorithm step 3). |
| `le.time` | TIME | knob | 0 … 100 | 38 | Free mode: Td = 0.040 s + 0.960 s · tu (40 … 1000 ms, **linear** taper; the readout shows round(40 + 9.6 · K) ms). Sync mode: ratio index floor(min(8 · tu, 7)). tu from the knob and the TIME input. |
| `le.feed` | REPEAT | knob | 0 … 100 % | 45 | Feedback gain fb = 1.1 · fu (0 … 1.1, linear), fu from the knob and the REPEAT input. Above 91 % the loop gain exceeds 1 and the repeats build up until the tape saturates (design decision). |
| `le.wob` | WOBBLE | knob | 0 … 100 | 15 | wb = u(`le.wob`), linear. Delay modulation: wow 0.6 Hz with ±2.0 ms · wb, flutter 7.3 Hz with ±0.15 ms · wb (design decision). |
| `le.age` | AGE | knob | 0 … 100 | 35 | ag = u(`le.age`). Repeat low-pass 14000 Hz · 0.05^ag (14 kHz … 700 Hz); repeat high-pass 20 Hz · 10^ag (20 … 200 Hz); hiss amplitude 0.025 V · ag² (design decision). |
| `le.drive` | DRIVE | knob | 0 … 100 | 10 | Record gain gd = 10^(18 · u / 20) (0 … +18 dB, linear in dB) into the ±10 V tape saturator. |
| `le.mix` | MIX | knob | 0 … 100 % | 30 | Linear dry/wet cross-fade mx = u(`le.mix`) at the OUT jack. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `le.in` IN | audio (`a`) | ±5 V | 0 V | Signal to be delayed; dry signal at OUT. |
| `le.time` TIME | CV (`m`) | −5 … +10 V | 0 V | tu = clamp(u(`le.time`) + V(`le.time`) / 10, 0, 1). |
| `le.feed` REPEAT | CV (`m`) | −5 … +10 V | 0 V | fu = clamp(u(`le.feed`) + V(`le.feed`) / 10, 0, 1). |
| `le.clk` CLOCK | clock (`c`) | 0 … +10 V | 0 V | Rising edges are timed to measure the clock period P. Used only while CLOCK SYNC is on. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `le.wet` WET | audio (`a`) | ±10 V | The filtered tape playback signal only. |
| `le.out` OUT | audio (`a`) | ±10 V | (1 − mx) · input + mx · tape playback. |

### Algorithm
State: tape buffer of 2.5 s (S6); smoothed delay `ds` (seconds) = 0.4048 (the default TIME) until the first sample; flag `first` = true; one ADAA state (S8) = 0; wow phase pw = 0; flutter phase pf = 0; playback filter states lpT = 0, hpT = 0 (the low-pass state inside HP1); clock timer `ct` = 0 (samples), `edges` = 0, period P = 0 (samples); one xorshift32 generator (stream 0).

1. Controls: tu = clamp(u(`le.time`) + V(`le.time`) / 10, 0, 1); fu = clamp(u(`le.feed`) + V(`le.feed`) / 10, 0, 1); wb = u(`le.wob`); ag = u(`le.age`).
2. Clock period: `ct` += 1. On a rising edge of V(`le.clk`): if `edges` ≥ 1: P = `ct`. `ct` = 0; `edges` = min(`edges` + 1, 2). (P is valid when `edges` = 2.)
3. Target delay time Tt (seconds):
   - If S(`le.sync`) is on and `edges` = 2: Tt = (P / fs) · RATIO[floor(min(8 · tu, 7))], RATIO = [1/4, 1/3, 1/2, 2/3, 3/4, 1, 3/2, 2]. (design decision) While Tt > 2.0: Tt = Tt / 2. Tt = max(Tt, 0.010).
   - Otherwise: Tt = 0.040 + 0.960 · tu.
4. Tape inertia: if `first`: `first` = false; `ds` = Tt (a patch that loads with another TIME does not sweep the pitch of its first echoes). Then `ds` += (1 − exp(−1 / (0.15 · fs))) · (Tt − `ds`) (time constant 150 ms; this produces the pitch glide when the time changes). (design decision)
5. Wow and flutter: pw = frac(pw + 0.6 / fs); pf = frac(pf + 7.3 / fs); dm = wb · (0.0020 · sin(2π · pw) + 0.00015 · sin(2π · pf)).
6. Read: D = max((`ds` + dm) · fs − 0.5, 4) samples (the half sample makes up for the delay of the record saturator, so an echo peaks exactly `ds` seconds after its input); r = Hermite read of the tape buffer at delay D.
7. Playback filter: lpT += aL · (r − lpT) with fL = min(14000 · 0.05^ag, 0.45 · fs), aL = 1 − exp(−2π · fL / fs); then w = HP1(20 · 10^ag) applied to lpT.
8. Record: hiss = 0.025 · ag² · rnd2(); gd = 10^(18 · u(`le.drive`) / 20); rec = 10 · ADAA((gd · V(`le.in`) + 1.1 · fu · w + hiss) / 10) (S8, the anti-aliased tanh). Write rec to the tape buffer. (For small signals the saturator is the mean of two samples; with the half-sample read of step 6 that costs about 0.5 dB at 5 kHz and 2.5 dB at 10 kHz per pass.)
9. O(`le.wet`) = w. O(`le.out`) = (1 − u(`le.mix`)) · V(`le.in`) + u(`le.mix`) · w.

Both the output and the feedback path take the filtered playback signal w, so every repeat is filtered once more than the previous one.

### Display
Gold. T1: the current delay time `ds` in milliseconds, rounded, with the suffix "ms" (in free mode with no CV this equals the knob readout round(40 + 9.6 · K(`le.time`))). Trace: O(`le.out`), window 0.5 s, ±5 V full height.

### Edge cases
- IN unpatched: the tape keeps circulating what it holds; with REPEAT below 91 % it decays to hiss. With AGE above 0 the hiss is audible at WET even with no input.
- REPEAT above 91 % (loop gain above 1): self-sustaining regeneration, bounded at ±10 V by the saturator and darkened by the AGE filters.
- Changing TIME or the clock period glides the delay over about 0.5 s and shifts the pitch of the audio already on the tape.
- CLOCK SYNC on with fewer than two clock edges received: the free-mode time is used.
- Clock stopped after it has run: the last measured period is kept.
- A synced time above 2 s is halved until it fits; below 10 ms it is held at 10 ms.
- CLOCK SYNC off: the CLOCK input is ignored (the period is still measured, so switching sync on takes effect at once).
- MIX at 0 %: OUT is the dry input; WET still carries the repeats.

---

## OXYGEN · adsr envelope
HP: 12 · Category: ENVELOPES & LFOS · Mock-up id: `ox`

**Purpose.** OXYGEN is a four-stage envelope generator with a continuously variable curve shape, three time ranges, level control with velocity sensitivity, normal and inverted outputs and an end-of-envelope trigger. Its RETRIG input restarts the attack during a held gate and works as a one-shot trigger when no gate is present.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ox.spd` | FAST / MED / SLOW | selector | index 0 … 2 | 0 (FAST) | Base time T0 = 0.0005 s (FAST), 0.002 s (MED), 0.010 s (SLOW). |
| `ox.atk` | ATK | knob | 0 … 100 | 4 | Attack time Ta = T0 · 2000^u (exponential taper). FAST: 0.5 ms … 1 s; MED: 2 ms … 4 s; SLOW: 10 ms … 20 s (design decision). |
| `ox.dec` | DEC | knob | 0 … 100 | 35 | Decay time Td = T0 · 2000^u, same ranges. |
| `ox.sus` | SUS | knob | 0 … 100 | 70 | Sustain level Sl = u(`ox.sus`), linear fraction of the peak. |
| `ox.rel` | REL | knob | 0 … 100 | 40 | Release time Tr = T0 · 2000^u, same ranges. |
| `ox.level` | LEVEL | knob | 0 … 100 % | 100 | Peak level factor lv = u(`ox.level`), linear (100 % = +10 V peak). |
| `ox.curve` | CURVE | knob | −100 … 100 | 0 | Shape parameter k = 6 · K(`ox.curve`) / 100 for shape(p, k) (S10). 0 = linear segments; +100 = exponential segments with time constant T / 6; −100 = the mirrored shape. |
| `ox.vel` | VEL | knob | 0 … 100 % | 0 | Velocity sensitivity vs = u(`ox.vel`): peak factor = (1 − vs) + vs · (latched LEVEL input / 10 V). At 0 % the LEVEL input has no effect. The panel has a VEL knob and no velocity input, so VEL is defined as the depth of the LEVEL input (design decision). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ox.gate` GATE | gate (`g`) | 0 … +10 V | 0 V | Rising edge starts the attack; falling edge starts the release. |
| `ox.retrig` RETRIG | trigger (`g`) | 0 … +10 V | 0 V | Rising edge restarts the attack from the current level. With the gate low it runs a one-shot attack followed by the release (design decision). |
| `ox.lvl` LEVEL | unipolar CV (`m`) | 0 … +10 V | +10 V (normalled) | Sampled at every attack start: lat = clamp(V(`ox.lvl`) / 10, 0, 1). Scales the peak through the VEL knob. Patch PULSE VEL here. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ox.end` END | trigger (`g`) | 0 or +10 V | 1 ms trigger when the release stage completes (design decision). |
| `ox.inv` INV | CV (`m`) | −10 … 0 V | −1 × ENV (design decision). |
| `ox.env` ENV | unipolar CV (`m`) | 0 … +10 V | 10 V · peak factor · envelope value. |

### Algorithm
State: stage `st` = IDLE (one of IDLE, ATTACK, DECAY, SUSTAIN, RELEASE); envelope value `e` = 0 (0 … 1; above 1 during an attack that follows a lower latched level); stage phase `p` = 0; stage start value `e0` = 0; latched level `lat` = 1; Schmitt states of GATE and RETRIG; one trigger pulse generator (S2). No random generator.

Per sample:

1. Times: T0 from S(`ox.spd`); Ta = T0 · 2000^u(`ox.atk`); Td = T0 · 2000^u(`ox.dec`); Tr = T0 · 2000^u(`ox.rel`); Sl = u(`ox.sus`); k = 6 · K(`ox.curve`) / 100.
2. Edges: gh = Schmitt state of V(`ox.gate`); gr = its rising edge; gf = its falling edge (true → false); rt = rising edge of V(`ox.retrig`).
3. Transitions, evaluated in this order:
   - If gr or rt: f_old = (1 − u(`ox.vel`)) + u(`ox.vel`) · `lat`; `lat` = clamp(V(`ox.lvl`) / 10, 0, 1) (1 when unpatched); f_new = (1 − u(`ox.vel`)) + u(`ox.vel`) · `lat`; `st` = ATTACK; `p` = 0; `e0` = `e` · f_old / f_new if f_new > 1e−9, else `e`. (The new latch changes the peak factor in this sample; rescaling the start value keeps ENV continuous. `e0` can exceed 1; the attack then falls to 1.)
   - Else if gf and `st` is ATTACK, DECAY or SUSTAIN: `st` = RELEASE; `p` = 0; `e0` = `e`.
4. Stage processing:
   - ATTACK: `p` += 1 / (Ta · fs); `e` = `e0` + (1 − `e0`) · shape(min(`p`, 1), k). If `p` ≥ 1: `e` = 1; `p` = 0; if gh: `st` = DECAY; else: `st` = RELEASE, `e0` = 1.
   - DECAY: `p` += 1 / (Td · fs); `e` = Sl + (1 − Sl) · (1 − shape(min(`p`, 1), k)). If `p` ≥ 1: `st` = SUSTAIN.
   - SUSTAIN: `e` = Sl.
   - RELEASE: `p` += 1 / (Tr · fs); `e` = `e0` · (1 − shape(min(`p`, 1), k)). If `p` ≥ 1: `e` = 0; `st` = IDLE; fire the END trigger.
   - IDLE: `e` = 0.
5. Peak factor: pk = u(`ox.level`) · ((1 − u(`ox.vel`)) + u(`ox.vel`) · `lat`).
6. O(`ox.env`) = 10 · pk · `e`. O(`ox.inv`) = −10 · pk · `e`. O(`ox.end`) = trigger pulse generator output.

Time convention: Ta, Td and Tr are total stage durations and do not depend on the start level (constant-time stages). (design decision) With CURVE at +100 each stage is a truncated exponential with time constant T / 6: the attack has a fast start and a slow finish, decay and release drop fast and settle slowly. With CURVE at −100 the attack starts slowly and decay and release hold before dropping.

### Display
Gold. The display draws the envelope shape computed from the current knob values, not the running output: attack, decay, a sustain plateau and release, laid out left to right with widths proportional to Ta, Td, a fixed plateau of 25 % of the width, and Tr (the three timed stages share the remaining 75 % in proportion to their times, each at least 4 % of the width), drawn with the current CURVE and scaled vertically by u(`ox.level`). The area under the curve is filled at 30 % opacity. T1: "FAST", "MED" or "SLOW". A marker dot on the curve shows the running stage and phase (`st`, `p`).

### Edge cases
- Nothing patched: ENV and INV stay at 0 V; END stays at 0 V.
- Gate released during ATTACK or DECAY: the release starts at once from the current level and takes the full release time.
- New gate or RETRIG during RELEASE or any other stage: the attack starts from the current level (no reset to 0) and takes the full attack time.
- RETRIG with the gate low (or GATE unpatched): attack, then release; the decay stage and the sustain level are skipped. This makes the module an attack-release generator driven by triggers.
- GATE and RETRIG rising on the same sample count as one attack start.
- SUS changed during SUSTAIN: the output follows the smoothed knob. SUS at 100: the decay stage has no audible effect.
- Time knobs changed during a stage change the remaining rate of that stage without a jump (the phase is kept).
- SLOW/MED/FAST changed during a stage: the same rule; the phase is kept.
- LEVEL input changes during a note have no effect until the next attack start. At that attack start ENV does not step: the attack runs from the current output to the new peak. LEVEL knob changes apply at once.
- END fires only when a release completes; a release interrupted by a new attack fires no trigger.

---

## TIDE · lfo
HP: 8 · Category: ENVELOPES & LFOS · Mock-up id: `ti`

**Purpose.** TIDE is a low-frequency oscillator with a waveform control that morphs continuously from sine through triangle and sawtooth to square. It has a bipolar and a unipolar output, a phase offset, a reset input and a slow range for very long sweeps.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ti.slow` | SLOW | toggle | off / on | off | On: frequency is multiplied by 0.1 (design decision; range 0.005 … 2 Hz). |
| `ti.rate` | RATE | knob | 0 … 100 | 30 | f = 0.05 Hz · 400^r (0.05 … 20 Hz, exponential taper), r from the knob and the RATE input. The readout shows 0.05 · 400^(K / 100) Hz with two decimals. |
| `ti.shape` | SHAPE | knob | 0 … 100 | 0 | Morph position sh = 3 · u(`ti.shape`): 0 = sine, 1 = triangle, 2 = falling sawtooth, 3 = square; linear cross-fade between neighbours. |
| `ti.depth` | DEPTH | knob | 0 … 100 % | 70 | Linear amplitude dp = u(`ti.depth`) (100 % = ±5 V at BI, 0 … 10 V at UNI). |
| `ti.phase` | PHASE | knob | 0 … 360 ° | 0 | Phase offset po = K(`ti.phase`) / 360 cycles, added to the running phase. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ti.rate` RATE | CV (`m`) | −5 … +10 V | 0 V | r = clamp(u(`ti.rate`) + V(`ti.rate`) / 10, 0, 1). |
| `ti.reset` RESET | trigger (`g`) | 0 … +10 V | 0 V | Rising edge sets the running phase to 0. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ti.uni` UNI | unipolar CV (`m`) | 0 … +10 V | 10 V · dp · (0.5 + 0.5 · w). Rests at 0 V when DEPTH is 0 (design decision). |
| `ti.bi` BI | bipolar CV (`m`) | −5 … +5 V | 5 V · dp · w. |

### Algorithm
State: running phase φ = 0. No random generator, no filter. The waveforms are not band-limited (design decision: the maximum frequency is 20 Hz).

1. Reset: on a rising edge of V(`ti.reset`): φ = 0.
2. Rate: r = clamp(u(`ti.rate`) + V(`ti.rate`) / 10, 0, 1); f = 0.05 · 400^r · (0.1 if S(`ti.slow`) is on, else 1).
3. Read phase: q = frac(φ + K(`ti.phase`) / 360).
4. Waveforms: W0 = sin(2π · q); W1 = 1 − 4 · |frac(q + 0.25) − 0.5| (triangle aligned with the sine: 0 at q = 0, +1 at q = 0.25); W2 = 1 − 2 · q; W3 = +1 if q < 0.5 else −1.
5. Morph: sh = min(3 · u(`ti.shape`), 2.999); n = floor(sh); t = sh − n; w = (1 − t) · W_n + t · W_(n+1).
6. O(`ti.bi`) = 5 · u(`ti.depth`) · w. O(`ti.uni`) = 10 · u(`ti.depth`) · (0.5 + 0.5 · w).
7. Advance: φ = frac(φ + f / fs).

### Display
Blue (`#9BA6F2`). T1: the knob rate 0.05 · 400^(K(`ti.rate`) / 100) in Hz with two decimals and the suffix "Hz" (the SLOW factor and CV are not included in the text). Trace: one cycle of the current waveform w over q = 0 … 1 computed from SHAPE, DEPTH and PHASE (a static picture), with a marker at the running phase φ.

### Edge cases
- Nothing patched: free-runs.
- RESET during a cycle: the output jumps to the value at phase offset PHASE.
- Sawtooth and square edges are single-sample steps. Smooth them with SUTURE if a destination clicks.
- At SHAPE 100 the morph weight of the square is 0.999, not 1; the difference is 0.1 % of the amplitude.
- PHASE changes move the output immediately (through the 5 ms knob smoothing); at 360° the offset equals 0°.
- Rate CV below 0 V lowers the rate down to the minimum of the range; the rate never reaches 0.
- SLOW toggled while running: the frequency changes on the next sample with no phase jump.

---

## MUTATION · random looper
HP: 16 · Category: SEQUENCE & RANDOM · Mock-up id: `mu`

**Purpose.** MUTATION is a clocked 16-bit shift register that loops a pattern of bits and derives a stepped pitch voltage and a gate pattern from it. CHANCE sets how likely the bit that re-enters the loop is inverted: at 0 the pattern repeats exactly, at intermediate settings it drifts, at 100 it is random. The first eight bits are shown as lamps and can be edited by hand. A white-noise output is included.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `mu.chance` | CHANCE | knob | 0 … 100 % | 12 | Flip probability per clock: Pflip = 0.5 · ch, ch from the knob and the CHANCE input (0 … 0.5; design decision: 100 % means each new bit is random with equal odds). |
| `mu.steps` | STEPS | stepped knob | 2 … 16 | 8 | Loop length n = K(`mu.steps`) bits. |
| `mu.range` | RANGE | stepped knob | 1 … 5 oct | 2 | CV span R = K(`mu.range`) volts: CV covers 0 … R V. |
| `mu.gatep` | GATE | knob | 0 … 100 % | 50 | Gate length = max(1 ms, u(`mu.gatep`) · clock period). At 100 % the gate stays high until the next clock (design decision). |
| `mu.scale` | FREE / MINOR / MAJOR / PENTA | selector | index 0 … 3 | 0 (FREE) | Pitch quantisation table (Algorithm step 7). |
| (no id in the mock-up tables; the catalogue lists them as `mu.bit1` … `mu.bit8`) | (unlabelled; "MUTATION bit 1" … "bit 8") | 8 toggles | 0 / 1 each | 1, 0, 1, 1, 0, 0, 1, 0 | Lamp i shows register bit b[i − 1]; pressing it inverts that bit immediately. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `mu.clk` CLOCK | clock (`c`) | 0 … +10 V | 0 V | Each rising edge advances the register by one step. |
| `mu.reset` RESET | trigger (`g`) | 0 … +10 V | 0 V | Rising edge rotates the loop back to its first step (Algorithm step 2). Mutations are kept (design decision). |
| `mu.chance` CHANCE | CV (`m`) | −5 … +10 V | 0 V | ch = clamp(u(`mu.chance`) + V(`mu.chance`) / 10, 0, 1). |
| `mu.write` WRITE | gate (`g`) | 0 … +10 V | 0 V | While high at a clock edge, the new bit is forced to 1 (design decision). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `mu.noise` NOISE | audio (`a`) | ±5 V | Uniform white noise, a new value every sample, independent of the clock. |
| `mu.gate` GATE | gate (`g`) | 0 or +10 V | High after a clock edge when bit b[0] is 1, for the gate length. |
| `mu.cv` CV | pitch (`p`) | 0 … +5 V | The 8-bit value of bits b[0] … b[7] scaled to 0 … R volts and quantised to the selected scale. Unipolar; b[0] is the most significant bit (design decision). |

### Algorithm
State: register b[0 … 15] (each 0 or 1), initial value 1, 0, 1, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 0, 0, 1 (or the `bits` array of the loaded patch); step counter `k` = 0; previous loop length `np` = 8; clock timer `ct` = 0 (samples); clock period `P` = round(0.25 · fs) (samples); gate counter `gc` = 0 (samples); reset guard `rg` = 0 (samples); Schmitt states of CLOCK, RESET and WRITE; two xorshift32 generators: stream 0 for flip decisions, stream 1 for noise.

Per sample:

1. Loop length: n = K(`mu.steps`). If n ≠ `np`: `k` = 0; `np` = n.
2. Reset: on a rising edge of V(`mu.reset`): rotate the first n bits left by `k` positions (new b[j] = old b[(j + `k`) mod n] for j = 0 … n − 1); `k` = 0; `rg` = ceil(0.001 · fs). This undoes the `k` rotations made since the last reset and keeps all mutations. If `rg` > 0 at the end of the sample: `rg` −= 1.
3. Clock timing: `ct` += 1.
4. On a rising edge of V(`mu.clk`), unless `rg` > 0 (a clock within 1 ms after a reset is ignored so that the first step is played in full):
   1. `P` = `ct`; `ct` = 0.
   2. ch = clamp(u(`mu.chance`) + V(`mu.chance`) / 10, 0, 1). last = b[n − 1].
   3. New bit: if the Schmitt state of V(`mu.write`) is high: nb = 1. Else if rnd() (stream 0) < 0.5 · ch: nb = 1 − last. Else nb = last. (One random number is drawn on every clock, also when WRITE is high.)
   4. Shift: for j = n − 1 down to 1: b[j] = b[j − 1]. b[0] = nb. Bits b[n] … b[15] are not changed.
   5. `k` = (`k` + 1) mod n.
   6. Gate: if b[0] = 1: `gc` = max(ceil(0.001 · fs), round(u(`mu.gatep`) · `P`)), and if u(`mu.gatep`) ≥ 0.999: `gc` = 2^31 − 1 (the gate then stays high until a clock edge that leaves b[0] = 0). If b[0] = 0: `gc` = 0.
5. Gate output: O(`mu.gate`) = +10 V if `gc` > 0 else 0 V. Then if `gc` > 0: `gc` −= 1.
6. Register value: x = Σ_{j = 0 … 7} b[j] · 2^(7 − j) (b[0] is the most significant bit; 0 … 255).
7. CV: v = (x / 255) · K(`mu.range`) volts. Quantise by S(`mu.scale`):
   - 0 FREE: no quantisation; O(`mu.cv`) = v.
   - Otherwise: s = 12 · v semitones. Allowed pitches are all values 12 · o + t with integer o and t from the table. Pick the allowed pitch nearest to s; on an exact tie pick the lower one. O(`mu.cv`) = that pitch / 12.

     | Index | Name | Table t (semitones above C) |
     |---|---|---|
     | 1 | MINOR | 0, 2, 3, 5, 7, 8, 10 (natural minor) |
     | 2 | MAJOR | 0, 2, 4, 5, 7, 9, 11 |
     | 3 | PENTA | 0, 3, 5, 7, 10 (minor pentatonic; design decision) |

   The scale root is C (0 V). Steps 6 and 7 run every sample, so bit edits, RANGE and scale changes are heard immediately, not only at the next clock.
8. Noise: O(`mu.noise`) = 5 · rnd2() (stream 1).

Bit lamp press (event, applied at the block start): b[i] = 1 − b[i] for the pressed lamp i (0 … 7).

Behaviour summary of the update rule: with ch = 0 the first n bits rotate unchanged and the CV and gate patterns repeat every n clocks. With 0 < ch < 1 each clock inverts the re-entering bit with probability ch / 2, so the pattern changes by one bit now and then. With ch = 1 every new bit is 0 or 1 with equal probability.

### Display
Gold. T1: "LOOP <n>". T2: "LOCKED" if K(`mu.chance`) = 0, "RANDOM" if K(`mu.chance`) > 60, otherwise "DRIFTING". Graph: n bars of equal width; bar i (0 … n − 1) has height proportional to 3 + 30 · x_i / 255 pixels, where x_i is the register value that will be output i clocks from now if no bit is inverted: x_i = Σ_{j = 0 … 7} bit(j, i) · 2^(7 − j), with bit(j, i) = b[(j − i) mod n] for j < n and b[j] for j ≥ n. All bars are filled at 30 % opacity; bar 0 (the current value) is outlined. The eight lamps below the display show b[0] … b[7].

### Edge cases
- No clock patched: the register never moves; CV holds the value of the current bits; NOISE runs; the bit lamps still edit the register and the CV follows.
- STEPS below 8: bits n … 7 are part of the CV value but never move; they act as a fixed offset chosen with the lamps. STEPS above 8: bits 8 … n − 1 are a hidden part of the loop.
- STEPS changed: the step counter restarts at 0; the bits are not rearranged.
- RESET and CLOCK on the same sample or within 1 ms: the reset is applied and the clock is ignored.
- WRITE held high: the loop fills with ones (CV rises toward the top of the range, gate on every step).
- Gate length before two clocks have been received uses the default period of 0.25 s.
- GATE at 100 %: consecutive 1-bits produce one long gate; GATE at 0 %: 1 ms triggers.
- MINOR, MAJOR, PENTA: the highest quantised value can exceed R by up to one scale step when rounding upward.
- A patch stores the 16 register bits; loading a patch restores the pattern and sets the step counter to 0.

---

## SUTURE · function slew
HP: 12 · Category: ENVELOPES & LFOS · Mock-up id: `su`

**Purpose.** SUTURE has two jobs chosen by what is patched. With a signal at IN it is a slew limiter with separate rise and fall times (portamento, envelope following, smoothing of stepped voltages). With IN unpatched it is a rise-fall function generator started by TRIG, which becomes an LFO when CYCLE is on.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `su.cyc` | CYCLE | toggle | off / on | off | Function mode: on = the function restarts when it ends. No effect in slew mode. |
| `su.rise` | RISE | knob | 0 … 100 | 30 | Rise time Tr = 0.001 s · 10000^u (1 ms … 10 s, exponential taper), then scaled by the TIME input. |
| `su.fall` | FALL | knob | 0 … 100 | 55 | Fall time Tf = 0.001 s · 10000^u (1 ms … 10 s, exponential taper), then scaled by the TIME input. |
| `su.curve` | CURVE | knob | −100 … 100 | 0 | Function mode: k = 6 · K(`su.curve`) / 100 for shape(p, k) (S10). Slew mode: blend cs = |K(`su.curve`)| / 100 from linear slew (0) to exponential approach (1); the sign is ignored (design decision). |
| `su.level` | LEVEL | knob | 0 … 100 % | 100 | Linear gain lv = u(`su.level`). Function mode: 100 % = 10 V peak. Slew mode: 100 % = unity gain. The function output is unipolar (design decision). |
| `su.offset` | OFFSET | knob | −100 … 100 | 0 | DC offset added to the output: of = 5 V · K(`su.offset`) / 100 (−5 … +5 V, linear) (design decision). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `su.in` IN | any (`m`) | ±10 V | 0 V | A cable here selects slew mode; the output follows this voltage at the limited rate. |
| `su.trig` TRIG | trigger (`g`) | 0 … +10 V | 0 V | Function mode: rising edge starts the rise. Ignored in slew mode. |
| `su.time` TIME | CV (`m`) | −5 … +5 V | 0 V | Both times are multiplied by 2^(−V(`su.time`)): +1 V halves them, −1 V doubles them (design decision). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `su.end` END | gate (`g`) | 0 or +10 V | Function mode: 1 ms trigger when the fall completes (design decision). Slew mode: +10 V while the output has reached the input (difference below 1 mV), else 0 V (design decision). |
| `su.out` OUT | CV (`m`) | −12 … +12 V | Function mode: 10 V · lv · y + of (y = 0 … 1). Slew mode: lv · slewed voltage + of. |

### Algorithm
State: mode `sm` = false (true = slew mode); function stage `st` = IDLE (one of IDLE, RISE, FALL); function value `y` = 0; phase `p` = 0; start value `y0` = 0; slew value `ys` = 0 V; previous CYCLE state `cp` = false; one trigger pulse generator (S2). No random generator.

Per sample:

1. Times: m = 2^(−V(`su.time`)); Tr = clamp(0.001 · 10000^u(`su.rise`) · m, 0.0005, 60); Tf = clamp(0.001 · 10000^u(`su.fall`) · m, 0.0005, 60) (seconds).
2. Mode: new = patched(`su.in`). If new and not `sm`: `ys` = V(`su.in`) (start settled, no slew from a stale value). If `sm` and not new: `st` = IDLE; `y` = 0; `cp` = false (so that a lit CYCLE restarts the function in step 4.2). `sm` = new.
3. Slew mode (`sm` true):
   1. e = V(`su.in`) − `ys`. T = Tr if e > 0 else Tf. cs = |K(`su.curve`)| / 100.
   2. Linear part: dl = sign(e) · min(|e|, 10 / (T · fs)) (a 10 V change takes T seconds).
   3. Exponential part: de = e · (1 − exp(−3 / (T · fs))) (one-pole approach with time constant T / 3).
   4. `ys` += (1 − cs) · dl + cs · de.
   5. O(`su.out`) = u(`su.level`) · `ys` + 5 · K(`su.offset`) / 100.
   6. O(`su.end`) = +10 V if |V(`su.in`) − `ys`| < 0.001 else 0 V.
4. Function mode (`sm` false):
   1. k = 6 · K(`su.curve`) / 100. tg = rising edge of V(`su.trig`). cy = S(`su.cyc`).
   2. Start conditions: if `st` = IDLE and (tg, or (cy is on and `cp` is false)): `st` = RISE; `p` = 0; `y0` = `y`. If `st` = FALL and tg: `st` = RISE; `p` = 0; `y0` = `y` (retrigger from the current level). A trigger during RISE is ignored (design decision). `cp` = cy.
   3. RISE: `p` += 1 / (Tr · fs); `y` = `y0` + (1 − `y0`) · shape(min(`p`, 1), k). If `p` ≥ 1: over = (`p` − 1) · Tr · fs; `st` = FALL; `p` = over / (Tf · fs); `y` = 1 − shape(`p`, k).
   4. FALL: `p` += 1 / (Tf · fs); `y` = 1 − shape(min(`p`, 1), k). If `p` ≥ 1: over = (`p` − 1) · Tf · fs; fire the END trigger; if cy is on: `st` = RISE, `y0` = 0, `p` = over / (Tr · fs), `y` = shape(`p`, k); else `y` = 0, `st` = IDLE.
   5. IDLE: `y` = 0.
   6. O(`su.out`) = 10 · u(`su.level`) · `y` + 5 · K(`su.offset`) / 100.
   7. O(`su.end`) = trigger pulse generator output.

Time convention: in function mode Tr and Tf are total stage durations (S10). In slew mode T is the time a 10 V step takes with CURVE at 0; with |CURVE| at 100 the step is an exponential that covers 95 % of the distance in T.

### Display
Blue (`#9BA6F2`). T1: "SLEW" when IN is patched; otherwise "CYCLE" when CYCLE is on; otherwise "ONE SHOT". Trace: O(`su.out`), window 2 · (Tr + Tf) seconds limited to 0.02 … 2.0 s, vertical scale −10 … +10 V.

### Edge cases
- Nothing patched, CYCLE off: the output is the OFFSET voltage.
- CYCLE on: free-running rise-fall wave with period Tr + Tf (2 ms … 20 s from the knobs alone; 1 ms … 120 s with the TIME input). The period is exact on average also when Tr · fs or Tf · fs is not a whole number; the peak sample is within one increment of the full level. With OFFSET at −100 and LEVEL at 100 it is a ±5 V bipolar LFO. A trigger during the fall restarts the rise early.
- CYCLE switched off during a cycle: the current rise and fall complete, then the function stops at 0.
- One-shot retrigger during the fall rises from the current level over the full rise time.
- Slew mode with RISE and FALL at 0: 1 ms per 10 V, close to a pass-through. Audio-rate inputs are low-pass filtered and distorted by the rate limit (usable as a crude filter).
- Slew mode ignores TRIG and CYCLE. Unplugging IN returns to function mode at 0 (IDLE), and a lit CYCLE starts a new rise immediately.
- The exponential slew part never reaches the input exactly; the END gate in slew mode uses the 1 mV window.
- LEVEL and OFFSET can drive the output beyond ±10 V; the ±12 V limit applies.

---

## BLEED · plate shimmer
HP: 12 · Category: EFFECTS · Mock-up id: `bl`

**Purpose.** BLEED is a stereo reverb built on an eight-line feedback delay network with input diffusion, modulated delay lines and damping. A pitch shifter inside the feedback path raises part of the tail by one octave on every pass (shimmer). Three size classes are selectable, and FREEZE holds the tail indefinitely.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `bl.mode` | PLATE / HALL / VOID | selector | index 0 … 2 | 0 (PLATE) | Selects the delay-length set, the decay range and the modulation depth (Algorithm tables). |
| `bl.size` | SIZE | knob | 0 … 100 | 65 | Delay-length scale sz = 0.3 + 0.7 · u(`bl.size`) (linear, 0.3 … 1.0 × the table lengths). |
| `bl.decay` | DECAY | knob | 0 … 100 | 60 | T60 = Tmin · (Tmax / Tmin)^dc (exponential taper), dc from the knob and the DECAY input. PLATE 0.3 … 12 s, HALL 0.6 … 30 s, VOID 2 … 120 s (design decision). |
| `bl.shim` | SHIMMER | knob | 0 … 100 | 25 | sh = u(`bl.shim`): fraction of the feedback of lines 0 and 4 that is replaced by its octave-up copy (linear cross-fade). Placing the shifter inside the feedback path of two lines keeps the loop gain bounded (design decision). |
| `bl.damp` | DAMP | knob | 0 … 100 | 40 | Feedback low-pass cutoff fd = 16000 Hz · 32^(−u) (16 kHz … 500 Hz, exponential taper). |
| `bl.pre` | PRE DLY | knob | 0 … 100 | 10 | Pre-delay tp = 0.25 s · u(`bl.pre`) (0 … 250 ms, linear taper). |
| `bl.mix` | MIX | knob | 0 … 100 % | 35 | Linear dry/wet cross-fade mx = u(`bl.mix`), per channel. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `bl.inl` IN L | audio (`a`) | ±5 V | Copy of IN R when only IN R is patched; else 0 V | Left input. |
| `bl.inr` IN R | audio (`a`) | ±5 V | Copy of IN L when only IN L is patched; else 0 V | Right input. |
| `bl.dec` DECAY | CV (`m`) | −5 … +10 V | 0 V | dc = clamp(u(`bl.decay`) + V(`bl.dec`) / 10, 0, 1). |
| `bl.frz` FREEZE | gate (`g`) | 0 … +10 V | 0 V | While high: the tail is held (feedback gain 1, damping, shimmer and line modulation off, input to the network muted; all cross-faded) (design decision). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `bl.outl` OUT L | audio (`a`) | ±12 V | (1 − mx) · left input + mx · left wet. |
| `bl.outr` OUT R | audio (`a`) | ±12 V | (1 − mx) · right input + mx · right wet. |

### Algorithm
Structure: stereo input → pre-delay → 4 series allpass diffusers per channel → 8-line feedback delay network (FDN) with a Hadamard feedback matrix → two decorrelated output sums. All delay reads use linear interpolation (S6) (design decision).

Constants (all values in this table are design decisions):

| Item | Values |
|---|---|
| Diffuser delays, left (ms) | 4.77, 3.59, 12.73, 9.31 |
| Diffuser delays, right (ms) | 5.03, 3.89, 11.87, 9.79 |
| Diffuser coefficient | 0.625 |
| FDN lengths PLATE (ms), lines 0 … 7 | 21.3, 25.7, 29.9, 33.1, 37.9, 41.3, 44.9, 49.7 |
| FDN lengths HALL (ms) | 43.7, 53.1, 61.3, 71.9, 79.3, 88.7, 97.1, 107.9 |
| FDN lengths VOID (ms) | 97.3, 113.9, 131.7, 149.3, 167.9, 181.1, 199.3, 223.7 |
| T60 range (Tmin, Tmax) in s | PLATE (0.3, 12), HALL (0.6, 30), VOID (2, 120) |
| Modulation depth (ms, peak) | PLATE 0.08, HALL 0.25, VOID 0.90 |
| Modulation rate of line i (Hz) | 0.10 + 0.07 · i |
| Output signs, left | +1, −1, +1, −1, +1, −1, +1, −1 |
| Output signs, right | +1, +1, −1, −1, +1, +1, −1, −1 |
| Pitch shifter window | W = 0.060 s |

State: two pre-delay buffers of 0.26 s; eight diffuser buffers (delay as listed, rounded to whole samples, minimum 1); eight FDN buffers of 0.26 s; eight damping states lp_i = 0; eight LFO phases ph_i = i / 8; eight smoothed lengths len_i (ms), initialised to their targets; smoothed modulation depth `dp` (ms), initialised to its target; one 12 dB/oct low-pass (S5 SVF, Q 0.707) per pitch shifter; two pitch shifters (for lines 0 and 4), each with a buffer of 0.1 s and a phase ψ = 0; input gain `ig` = 1; Schmitt state of FREEZE. No random generator.

Per sample:

1. Inputs with normalling: xl = V(`bl.inl`), xr = V(`bl.inr`); if only one of the two jacks is patched, both take that jack's voltage.
2. Freeze: fz = Schmitt state of V(`bl.frz`). `ig` += (1 − exp(−1 / (0.005 · fs))) · ((0 if fz else 1) − `ig`).
3. Pre-delay: write xl and xr; read both at delay max(1, 0.25 · u(`bl.pre`) · fs) samples → pl, pr.
4. Diffusion, per channel, four stages in series. One stage with delay buffer z and coefficient c = 0.625: zo = read of z; out = −c · in + zo; write in + c · out to z. Results: dl, dr.
5. Line lengths: target_i = TABLE[S(`bl.mode`)][i] · (0.3 + 0.7 · u(`bl.size`)) ms; if fz, target_i is rounded to a whole number of samples. len_i += (1 − exp(−1 / (0.05 · fs))) · (target_i − len_i) (50 ms smoothing; SIZE and mode changes therefore glide in pitch). ph_i = frac(ph_i + (0.10 + 0.07 · i) / fs). Modulation depth: `dp` += (1 − exp(−1 / (0.05 · fs))) · ((0 if fz else DEPTH[S(`bl.mode`)]) − `dp`). Read delay of line i: D_i = max(1, (len_i + `dp` · sin(2π · ph_i)) · fs / 1000) samples. o_i = linear read of line i at D_i.
6. Damping: fd = min(16000 · 32^(−u(`bl.damp`)), 0.45 · fs); a0 = 1 − exp(−2π · fd / fs); ad = a0 + (1 − `ig`) · (1 − a0) (FREEZE cross-fades the damping off with the 5 ms input gain); lp_i += ad · (o_i − lp_i).
7. Decay: dc = clamp(u(`bl.decay`) + V(`bl.dec`) / 10, 0, 1); T60 = Tmin · (Tmax / Tmin)^dc for the selected mode; g0_i = 10^(−3 · (len_i / 1000) / T60); g_i = g0_i + (1 − `ig`) · (1 − g0_i); e_i = g_i · lp_i.
8. Feedback matrix: f = H8 · e / sqrt(8), where H8 is the 8 × 8 Hadamard matrix defined by H1 = [1], H2n = [[Hn, Hn], [Hn, −Hn]] (computed with a fast Walsh-Hadamard transform: three butterfly stages).
9. Shimmer: sh = `ig` · u(`bl.shim`). For i in {0, 4}: f_i = (1 − sh) · f_i + sh · PS_i(f_i). The pitch shifters run every sample regardless of sh.
10. Write: line i receives sat(f_i + `ig` · inj_i, 12) (S8), with inj_i = 0.5 · dl for even i and 0.5 · dr for odd i.
11. Wet: wl = 0.25 · Σ SL_i · o_i; wr = 0.25 · Σ SR_i · o_i (SL, SR = the output sign rows).
12. O(`bl.outl`) = (1 − u(`bl.mix`)) · xl + u(`bl.mix`) · wl. O(`bl.outr`) = (1 − u(`bl.mix`)) · xr + u(`bl.mix`) · wr.

Pitch shifter PS (one octave up, two cross-faded delay taps): write LP(x) to its buffer, LP = SVF low-pass at min(7000 Hz, 0.15 · fs), Q 0.707 (the taps read at double speed, so content above fs / 4 would alias). ψ = frac(ψ + 1 / (W · fs)). For tap t in {0, 1}: ψ_t = frac(ψ + 0.5 · t); delay_t = W · fs · (1 − ψ_t) + 2 samples; gain_t = 0.5 − 0.5 · cos(2π · ψ_t); PS output = Σ gain_t · (linear read at delay_t). Each tap's delay shrinks by one sample per sample, so it reads at double speed; the raised-cosine gains sum to 1 and hide the jump when a tap wraps.

### Display
Red. T1: "PLATE", "HALL" or "VOID". Trace: O(`bl.outl`), window 0.1 s, ±5 V full height.

### Edge cases
- Both inputs unpatched: the tail of earlier input decays; then silence.
- Mono use: patch either input; both network channels receive it and the two outputs are still decorrelated.
- FREEZE high: the lines settle on whole-sample delays and the line modulation fades out within about 150 ms, after which the stored tail circulates without loss apart from the saturator. A frozen tail is static: it has no line modulation, so it does not shimmer or drift; new input is not added (5 ms fade) but still passes dry at the MIX setting. FREEZE low again: decay, damping and shimmer resume from the held state.
- SHIMMER at 100: lines 0 and 4 feed back only their octave-up copies; each pass moves energy upward until DAMP removes it. The pitch shifter has about unity gain, so the loop gain does not exceed the DECAY setting; the ±12 V saturator on each line input is the final guard.
- Long DECAY in VOID with loud input reaches the saturator; lower the input level for a clean tail.
- Mode or SIZE changes while sounding bend the pitch of the tail for about 150 ms; the modulation depth glides with the lengths.
- PRE DLY changes while sounding shift the read position through the 5 ms knob smoothing; a short pitch blip is heard.
- DECAY CV is evaluated every sample; a gate into DECAY works as a "swell" control.

---

## DRAIN · scope output
HP: 28 · Category: I/O · Mock-up id: `dr`

**Purpose.** DRAIN is the rack's output module and its measuring instrument. Its stereo input pair goes to the host audio output through a master level, mute and mono switch. Its oscilloscope shows either that signal or, when PROBE is patched, any other signal in the rack without affecting what is heard.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `dr.time` | TIME | stepped knob | 1 … 8 × | 3 | Scope window = K(`dr.time`) periods of the reference note (Algorithm step 7). The mock-up shows the note name beside the time setting; tying the window to the PULSE note follows from that (design decision). |
| `dr.gain` | SCOPE | knob | 0 … 200 % | 100 | Scope vertical gain gs = K(`dr.gain`) / 100 (linear). At 100 % the full display height is ±10 V and the two horizontal grid lines are at ±5 V (design decision). Does not affect the audio. |
| `dr.level` | MASTER | knob | 0 … 100 % | 80 | Master gain gmst = u² (quadratic taper; 100 % = 0 dB, 80 % = −3.9 dB, 50 % = −12 dB, 0 % = silence) (design decision). |
| `dr.mute` | MUTE | toggle | off / on | off | On: the host output fades to silence in 5 ms. The scope keeps running. |
| `dr.mono` | MONO | toggle | off / on | off | On: both host channels carry (L + R) / 2. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `dr.inl` IN L | audio (`a`) | ±5 V | Copy of IN R when only IN R is patched; else 0 V | Left channel to the host. |
| `dr.inr` IN R | audio (`a`) | ±5 V | Copy of IN L when only IN L is patched; else 0 V | Right channel to the host. |
| `dr.probe` PROBE | any (`a`) | ±10 V | 0 V | Scope source when patched. Never reaches the host output. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| (none) | | | DRAIN has no output jacks. |
| host L, host R (not jacks) | host audio | −1.0 … +1.0 (full scale) | Volts × master gain / 10, hard-limited at ±1.0. ±5 V at MASTER 100 % is −6 dBFS; ±10 V is 0 dBFS (design decision). |

### Algorithm
State: mute gain `mg` = 1; meter state `ms` = 0 (mean square); scope ring buffer of 2.0 s. No random generator.

Per sample:

1. Inputs with normalling: l = V(`dr.inl`), r = V(`dr.inr`); if only one of the two jacks is patched, both take that jack's voltage.
2. Mono: if S(`dr.mono`) is on: l = r = 0.5 · (l + r).
3. Mute gain: `mg` += (1 − exp(−1 / (0.005 · fs))) · ((0 if S(`dr.mute`) is on else 1) − `mg`). On the first sample after a reset `mg` is set to that target directly, so a patch saved with MUTE on starts silent.
4. Master: gmst = u(`dr.level`)². hl = clamp(l · gmst · `mg` / 10, −1, 1); hr = clamp(r · gmst · `mg` / 10, −1, 1). hl and hr are the host output samples of this module.
5. Meter: `ms` += (1 − exp(−1 / (0.3 · fs))) · (0.5 · (hl² + hr²) − `ms`) (300 ms integration).
6. Scope source: sc = V(`dr.probe`) if patched(`dr.probe`), else 0.5 · (l + r) using the values after step 2. Write sc to the scope ring buffer.
7. Scope window (computed by the UI at each refresh, not per sample): reference frequency fr = 261.626 · 2^((note − 60) / 12 + octave) Hz, using `note` and K(`pu.oct`) of PULSE; if PULSE is not mounted fr = 130.813 Hz. Window length Tw = min(K(`dr.time`) / fr, 1.0 s). Trigger: the window starts at the most recent rising zero crossing (sample below 0 V followed by a sample at or above 0 V, and the signal was below −0.05 V since the previous accepted crossing) that leaves a full window before the newest sample; if the last 2.0 s − Tw contain no such crossing, the window is the most recent Tw seconds. Vertical position of a sample: sc · K(`dr.gain`) / 100 / 10 as a fraction of half the display height, clipped at the display edges.

### Display
Two displays.

- **Oscilloscope** (376 × 150 px, red): the trace of step 7 on a grid of one centre line, two horizontal lines at ± half scale and seven vertical divisions. T1: "NO SIGNAL" when none of the three inputs is patched; otherwise the signal path as module names joined by " > ", found by walking upstream from DRAIN: at each module take the first patched jack of its main-input list and move to the module that feeds it, for at most 6 steps (main-input lists, in the order tried: MARROW: IN; VESSEL: IN 1, IN 2; BODY: IN A, IN B; CLOT: IN; LEECH: IN; SUTURE: IN; BLEED: IN L, IN R; DRAIN: PROBE, IN L, IN R; CAPILLARY: IN A, IN B; DILUTE: IN 1, IN 2, IN 3; CHAMBERS: IN 4, IN 3, IN 2, IN 1; FEVER: IN; TYPING: IN; SHUNT: IN, IN 1, IN 2, IN 3, IN 4; MEMBRANE: IN; IRON: X, Y; STETHO: IN; TRANSFUSE: IN 1, IN 2, IN 3, IN 4; SEPTUM: IN A, IN B; DOSE: IN A, IN B; PLASMA: IN; SCALPEL: IN; TOURNIQUET: IN; LYMPH: IN; GRAFT: IN; a module without a list ends the walk); prefixed with "PROBE: " when PROBE is patched. Module names are those of the active skin. T2: "<K(dr.time)>x <note name>" with the note name of the reference note.
- **Level meter** (200 × 46 px): 20 segments. Level in dBFS = 10 · log10(max(`ms`, 1e−12)). Segment i (1 … 20) is lit when the level is ≥ −60 + 3 · i dB (segment 20 lights at 0 dBFS RMS). (design decision) Colour gold; red when more than 16 segments are lit. T1: "MUTED" when S(`dr.mute`) is on, else "LEVEL". T2: "<K(dr.level)>%". The meter reads the signal after master gain and mute, so it shows 0 segments while muted.

The label "TO HOST · STEREO" is printed beside the meter.

### Edge cases
- Nothing patched: silence at the host, scope flat with "NO SIGNAL".
- Only one of IN L / IN R patched: that signal goes to both host channels.
- PROBE patched alone: the scope shows the probe; the host output is silent.
- Signals above ±10 V at MASTER 100 % are hard-clipped at host full scale. The meter's top segments turn red before that point.
- MUTE fades in and out over 5 ms; MONO switches on the next sample (a level step is possible when L and R differ).
- The scope window is tied to the played note so that a pitched signal shows TIME periods; unpitched or detuned material scrolls or free-runs.
- Very low reference notes: the window is limited to 1.0 s.
- DRAIN ejected: the host output is silent.
