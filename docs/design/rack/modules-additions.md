# Rack · additional modules

Nine module types added after the first 38: five utilities and four 2 HP filters. Notation, shared definitions (S1–S10, X1–X8), signal standards and the Controls / Inputs / Outputs conventions are those of `modules-core.md` and `modules-extended.md`.

These modules are not drawn in the mock-ups. Their panel layout is stored in `rack_catalogue.json` (`xy` on controls, `cell` on jacks) in the same units the mock-up tables use.

Filters are 2 HP, not 1 HP: a jack socket is 26 px wide and 1 HP is 14 px.

## Shared definitions for this file

| Symbol | Meaning |
|---|---|
| F(id) | Filter frequency from a FREQ trimmer and the CV jack: 20 · 400^u(id) · 2^V(cv) Hz (20 Hz … 8 kHz on the trimmer alone, 1 V/oct on the jack). Each module states its own clamp. |
| SVF(f, Q) | The TPT state-variable filter of `dsp.blood` (X2), f64, g = tan(π f / fs), k = 1 / Q. LP, BP and HP are its three outputs for the current input sample. |
| sat(v, L) | L · tanh(v / L). |
| N_ramp | ceil(0.002 · fs): the number of samples in 2 ms. |

Coefficients that depend only on control values and CV may be recomputed only when those change. The result must equal per-sample recomputation.

---

## VEINS · dual four-way multiple
Classic name: MULT 2X4 · HP: 8 · Category: UTILITIES · Catalogue id: `m8`

**Purpose.** VEINS copies one signal to eight outputs, or two signals to four outputs each. It exists because each module type mounts once and the 4 HP multiple has only four outputs.

### Controls
None.

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `m8.ina` IN A | cv | ±12 V | 0 V | Source of A 1 … A 4. |
| `m8.inb` IN B | cv | ±12 V | takes V(`m8.ina`) | Source of B 1 … B 4. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `m8.a1` … `m8.a4` A 1 … A 4 | cv (`m`) | ±12 V | V(`m8.ina`). |
| `m8.b1` … `m8.b4` B 1 … B 4 | cv (`m`) | ±12 V | V(`m8.inb`) if patched(`m8.inb`), else V(`m8.ina`). |

### Algorithm
No state. Every output is an exact copy of its source in the same sample (gain 1, no delay).

### Display
None.

### Edge cases
- Nothing patched: all outputs 0 V.
- It copies any signal type: audio, pitch, gates.

---

## VITALS · voltage and pitch meter
Classic name: METER · HP: 8 · Category: UTILITIES · Catalogue id: `vm`

**Purpose.** VITALS shows what two cables carry: the voltage, the musical note, or the frequency / tempo. Each input has a through output so the meter can sit in the middle of a connection.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `vm.read` | READ | selector | index 0 … 2: V, NOTE, HZ | 0 (V) | Chooses what the display prints. It does not affect the audio path. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `vm.ina` IN A | cv | ±12 V | 0 V | Measured, copied to THRU A. |
| `vm.inb` IN B | cv | ±12 V | 0 V | Measured, copied to THRU B. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `vm.thra` THRU A | cv (`m`) | ±12 V | V(`vm.ina`), same sample. |
| `vm.thrb` THRU B | cv (`m`) | ±12 V | V(`vm.inb`), same sample. |

### Algorithm
Per channel c ∈ {A, B}, state: mean m (0), Schmitt state h (false), samples since the last rising edge n (0), edge seen flag e (false), frequency f (0 Hz), previous deviation d1 (0).

1. x = V(in). O(thru) = x.
2. Mean: m ← m + a · (x − m), a = 1 − exp(−1 / (0.03 · fs)) (30 ms).
3. Deviation d = x − m. Schmitt on d: h becomes true when d > +0.05 V, false when d < −0.05 V.
4. n ← n + 1.
5. On the sample where h changes from false to true:
   - fractional position of the crossing inside the last sample: t = (0.05 − d1) / (d − d1) if d ≠ d1, else 0, clamped to 0 … 1. The period is P = n − 1 + t + t_prev where t_prev is the remainder carried from the previous edge; then t_prev ← 1 − t and n ← 0.
   - if e is true and P ≥ 2: f_new = fs / P, and f ← f_new if f = 0, else f ← 0.5 · f + 0.5 · f_new.
   - e ← true.
6. If n > 4 · fs (no rising edge for 4 s): f ← 0, e ← false.
7. d1 ← d.

### Display
`display()` = [m_A, f_A, m_B, f_B]. No trace channel. Two text lines, A above B, each "<A|B> <value>":

| READ | Value text |
|---|---|
| V | m with sign and two decimals, "+2.00 V". |
| NOTE | If f ≥ 20 Hz: the note of f (A4 = 440 Hz). Otherwise the note of the voltage m read as pitch CV (0 V = C4, 1 V/oct). Format "<note><octave> <±cents>", cents rounded to −50 … +50, e.g. "A4 +0", "C#3 -12" (ASCII minus: the display face has no U+2212). |
| HZ | f ≥ 20 Hz: "440.0 Hz" (one decimal below 1 kHz, "1.25k" above). 0 < f < 20 Hz: tempo "<round(60 f)> BPM". f = 0: "-- Hz". |

Unpatched channel: "<A|B> --".

### Edge cases
- A constant voltage has f = 0: NOTE reads it as pitch CV, HZ shows "-- Hz".
- A 1 ms trigger train is measured correctly: the mean stays near 0 V and every trigger crosses +0.05 V. A pulse too short to lift the mean by 50 mV (under about 8 samples of +10 V at 48 kHz) is counted once only and reads f = 0.
- Frequencies above fs / 2 cannot occur; the highest reading is fs / 2.

---

## TRIAGE · window comparator
Classic name: COMPARE · HP: 8 · Category: CLOCK & LOGIC · Catalogue id: `cm`

**Purpose.** TRIAGE turns a voltage into three gates: above a window, inside it, below it. It makes gates from LFOs, envelopes and random voltages, to feed LOGIC, clocks and triggers.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `cm.thr` | THRESH | knob | −50 … 50 | 0 | Window centre c = K(`cm.thr`) / 10 + V(`cm.cv`) volts (−5 … +5 V on the knob). |
| `cm.wid` | WIDTH | knob | 0 … 100 | 20 | Window width w = K(`cm.wid`) / 20 volts (0 … 5 V; 20 = 1 V). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `cm.in` IN | cv | ±10 V | 0 V | The voltage that is compared. |
| `cm.cv` TH CV | cv | ±10 V | 0 V | Added to the window centre, 1 V per volt. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `cm.above` ABOVE | gate (`g`) | 0 / +10 V | gate(z = +1). |
| `cm.below` BELOW | gate (`g`) | 0 / +10 V | gate(z = −1). |
| `cm.inside` INSIDE | gate (`g`) | 0 / +10 V | gate(z = 0). |

### Algorithm
State: z ∈ {−1, 0, +1}, initially 0. Hysteresis h = 0.05 V.

1. x = V(`cm.in`), lo = c − w / 2, hi = c + w / 2.
2. If z = +1 and x < hi − h: z ← 0. If z = −1 and x > lo + h: z ← 0.
3. If z = 0: if x > hi then z ← +1, else if x < lo then z ← −1.
4. Outputs from z. trace[0] = x.

Step 3 runs after step 2 in the same sample, so a jump across the whole window changes ABOVE to BELOW in one sample.

### Display
`display()` = [lo, hi, z, 0]. Trace channel 0 is the input, window 2 s, range −10 … +10 V, colour slot 2. Two horizontal lines are drawn at lo and hi. T1 = "ABOVE", "INSIDE" or "BELOW" from z; T2 = c with sign and one decimal, "+0.0V".

### Edge cases
- WIDTH 0: lo = hi. This is the plain comparator: ABOVE and BELOW alternate, and leaving one side enters the other in the same sample. INSIDE is high only from a reset until x first leaves the threshold.
- Exactly one of the three gates is high in every sample.
- Unpatched IN with the default settings: x = 0, window −0.5 … +0.5 V, INSIDE high.

---

## CLAMP · four mutes
Classic name: MUTES · HP: 12 · Category: AMPS & MIXERS · Catalogue id: `mt`

**Purpose.** CLAMP switches four signals on and off without clicks, from its buttons or from gates. Unpatched inputs take the signal of the channel above, so one source can be sent to several gated destinations.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `mt.on1` | CH 1 | toggle | 0 / 1 | 1 | Channel 1 passes when on. |
| `mt.on2` | CH 2 | toggle | 0 / 1 | 1 | Channel 2. |
| `mt.on3` | CH 3 | toggle | 0 / 1 | 1 | Channel 3. |
| `mt.on4` | CH 4 | toggle | 0 / 1 | 1 | Channel 4. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `mt.in1` IN 1 | audio | ±12 V | 0 V | Source of channel 1. |
| `mt.in2` … `mt.in4` IN 2 … IN 4 | audio | ±12 V | the source of the channel above | Source of channels 2 … 4. |
| `mt.g1` … `mt.g4` GATE 1 … GATE 4 | gate | 0 / +10 V | low | While high (Schmitt S2), the channel's state is the opposite of its button. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `mt.out1` … `mt.out4` OUT 1 … OUT 4 | audio (`a`) | ±12 V | src_n · gain_n. |

### Algorithm
State per channel n: gain_n (initially the button state: 1 when on), Schmitt H(`mt.g<n>`).

1. src_1 = V(`mt.in1`). For n = 2 … 4: src_n = V(`mt.in<n>`) if patched, else src_(n−1).
2. want_n = S(`mt.on<n>`) XOR H(`mt.g<n>`). (An unpatched gate is low.)
3. gain_n moves toward want_n (1 or 0) by 1 / N_ramp per sample and stops there: a 2 ms linear ramp.
4. O(`mt.out<n>`) = src_n · gain_n.

### Display
None. Each lamp shows its button state.

### Edge cases
- With the button on, a high gate mutes; with the button off, a high gate opens the channel.
- A reset sets gain_n to the button state as read in the first sample after the reset, without a ramp. A gate that is already high then ramps from there.
- The ramp is counted in whole samples: a full ramp is exactly N_ramp samples and ends on exactly 0 or 1.
- It switches CV and gates as well as audio; a gate through a 2 ms ramp is still a gate.

---

## SINUS · Euclidean rhythm
Classic name: EUCLID · HP: 12 · Category: SEQUENCE & RANDOM · Catalogue id: `eu`

**Purpose.** SINUS makes two gate patterns by spreading a number of hits as evenly as possible over a number of steps. Different step counts on A and B give polyrhythms. It triggers DRUM, envelopes and LPG without using the step sequencer.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `eu.as` | A STEPS | stepped knob | 1 … 16 | 16 | Pattern length n_A. |
| `eu.af` | A FILLS | stepped knob | 0 … 16 | 4 | Hits k_A = min(S(`eu.af`), n_A). |
| `eu.ar` | A ROT | stepped knob | 0 … 15 | 0 | Rotation r_A = S(`eu.ar`) mod n_A. |
| `eu.bs` | B STEPS | stepped knob | 1 … 16 | 12 | Pattern length n_B. |
| `eu.bf` | B FILLS | stepped knob | 0 … 16 | 5 | Hits k_B = min(S(`eu.bf`), n_B). |
| `eu.br` | B ROT | stepped knob | 0 … 15 | 0 | Rotation r_B = S(`eu.br`) mod n_B. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `eu.clk` CLOCK | clock | 0 / +10 V | internal clock: sixteenth notes of the transport | Each rising edge advances both patterns one step. |
| `eu.rst` RESET | gate | 0 / +10 V | low | A rising edge makes the next clock play step 0. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `eu.a` A | gate (`g`) | 0 / +10 V | gate(G and p_A ≥ 0 and hit_A(p_A)). |
| `eu.b` B | gate (`g`) | 0 / +10 V | gate(G and p_B ≥ 0 and hit_B(p_B)). |
| `eu.acc` ACCENT | gate (`g`) | 0 / +10 V | gate(G and p_A ≥ 0 and hit_A(p_A) and (p_A − r_A) mod n_A = 0): the first hit of pattern A. |

### Algorithm
hit(i) for a pattern with n steps, k hits and rotation r: with j = (i − r) mod n, the step is a hit when (j · k) mod n < k. For k = 0 no step is a hit; for k = n every step is.

State: positions p_A, p_B (initially −1 = "before the first step"), Schmitt states of CLOCK and RESET, previous internal clock level, previous run flag.

1. Clock level G and its rising edge E:
   - patched(`eu.clk`): G = H(`eu.clk`), E = edge(`eu.clk`).
   - otherwise: G = io.run and io.phi16 < 0.5; E = G and not G of the previous sample. On the sample where io.run changes from false to true, p_A ← −1 and p_B ← −1 before E is evaluated.
2. If edge(`eu.rst`): p_A ← −1, p_B ← −1.
3. If E: p_A ← (p_A + 1) mod n_A, p_B ← (p_B + 1) mod n_B.
4. If p_A ≥ n_A (STEPS was lowered): p_A ← p_A mod n_A. Same for B.
5. Outputs as defined above. A gate is as long as the clock pulse that produced it.

### Display
`display()` = [bits_A, bits_B, pos, len] with bits_X = Σ hit_X(i) · 2^i for i < n_X; pos = q_A + 32 · q_B where q = p, or 31 when p = −1; len = n_A + 32 · n_B. No trace channel. Two rows of dots, A above B, n dots per row spread over the display width: a hit is a filled dot, a rest is a small dim dot, the current step has a ring. T1/T2 are not used.

### Edge cases
- Transport stopped and CLOCK unpatched: no steps, all outputs low.
- STEPS, FILLS and ROT take effect immediately; the position is kept (step 4).
- A reset edge and a clock edge in the same sample: the reset is applied first, so that clock plays step 0.

---

## SPINE · tuned comb filter
Classic name: COMB · HP: 2 · Category: FILTERS · Catalogue id: `fc`

**Purpose.** SPINE is a feedback comb: a very short tuned delay whose output is fed back. It puts a harmonic series of peaks on any input, tracks 1 V/oct, and rings like a string when excited with noise or clicks. Negative feedback moves the peaks to the odd harmonics an octave lower (a hollow, clarinet-like colour).

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `fc.freq` | FREQ | knob (trimmer) | 0 … 100 | 50 | f = clamp(F(`fc.freq`), 20, min(8000, fs / 4)) Hz: the frequency of the first peak (positive feedback). |
| `fc.fb` | FDBK | knob (trimmer) | −50 … 50 | 35 | Feedback g = 0.98 · K(`fc.fb`) / 50. (The range is −50 … 50 so that the readout fits the 2 HP panel.) |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `fc.in` IN | audio | ±5 V | 0 V | Filter input. |
| `fc.cv` CV | pitch | ±5 V | 0 V | 1 V/oct on the frequency (see F). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `fc.out` OUT | audio (`a`) | ±12 V | y · (1 − 0.6 · |g|). |

### Algorithm
State: a delay line of ceil(fs / 20) + 8 samples holding past values of y (all 0), damping memory lp (0).

1. D = fs / f samples.
2. z = the delay line read (D − 0.25) samples behind the value being written in this sample, by 4-point Hermite interpolation (X4). (0.25 samples is the low-frequency delay of the damping filter of step 3, so the first peak sits at f.)
3. Damping: lp ← 0.8 · z + 0.2 · lp.
4. y = V(`fc.in`) + g · sat(lp, 8).
5. Write y into the delay line. O(`fc.out`) = y · (1 − 0.6 · |g|).

### Display
None.

### Edge cases
- FDBK 0: the output equals the input.
- The loop gain is below 1 for every setting (|g| ≤ 0.98, damping gain ≤ 1, sat slope ≤ 1), so the filter does not self-oscillate. At ±50 a click rings to −60 dB in about 0.9 s at 400 Hz and about 17 s at 20 Hz.
- Tuning: the first peak is within 0.1 % of f up to about 2 kHz; at 8 kHz and fs = 48 kHz it is 0.7 % sharp, because the damping filter's delay falls below 0.25 samples there.
- Frequency changes re-tune the delay without clearing it; fast CV gives pitch-bend and flanging.

---

## LUNGS · twin peak filter
Classic name: TWIN · HP: 2 · Category: FILTERS · Catalogue id: `ft`

**Purpose.** LUNGS subtracts two resonant low-pass filters tuned apart. The result is a band-pass with two resonant peaks whose distance is a control: narrow, it is one vocal-sounding band; wide, two formants that move together with the frequency. (After the twin-peak principle of Rob Hordijk.)

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ft.freq` | FREQ | knob (trimmer) | 0 … 100 | 50 | Centre f = F(`ft.freq`). |
| `ft.spr` | SPRD | knob (trimmer) | 0 … 100 | 40 | Peak distance s = 0.1 + 3.9 · u(`ft.spr`) octaves. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ft.in` IN | audio | ±5 V | 0 V | Filter input. |
| `ft.cv` CV | pitch | ±5 V | 0 V | 1 V/oct on the centre frequency. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ft.out` OUT | audio (`a`) | ±10 V | sat((LP_2 − LP_1) / 3, 10). |

### Algorithm
State: two SVFs (all states 0).

1. f_1 = clamp(f · 2^(−s / 2), 10, min(18000, 0.45 · fs)), f_2 = clamp(f · 2^(+s / 2), 10, min(18000, 0.45 · fs)).
2. LP_1 = low-pass output of SVF(f_1, 6), LP_2 = low-pass output of SVF(f_2, 6), both fed with V(`ft.in`).
3. O(`ft.out`) = sat((LP_2 − LP_1) / 3, 10).

Below f_1 both filters pass and cancel to first order (the response rises at 6 dB/oct there); above f_2 both fall at 12 dB/oct; between them only LP_2 passes. Each filter contributes a resonant peak of gain 6 at its own frequency (2 after the division by 3). At the smallest SPRD the two peaks merge into one band of gain 1.4.

### Display
None.

### Edge cases
- Both frequencies at the same clamp limit: the output is 0.
- DC is rejected (both low-passes have gain 1 at 0 Hz).

---

## THROAT · formant filter
Classic name: FORM · HP: 2 · Category: FILTERS · Catalogue id: `ff`

**Purpose.** THROAT imposes the three lowest formants of a sung vowel on its input and morphs continuously through A, E, I, O, U. SIZE moves all formants together, as a larger or smaller vocal tract.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ff.vow` | VOWL | knob (trimmer) | 0 … 100 | 0 | Vowel position p = 4 · u(`ff.vow`): 0 = A, 1 = E, 2 = I, 3 = O, 4 = U. |
| `ff.size` | SIZE | knob (trimmer) | 0 … 100 | 50 | Formant shift sh = 2 · (u(`ff.size`) − 0.5) + V(`ff.cv`) octaves (−1 … +1 on the trimmer). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ff.in` IN | audio | ±5 V | 0 V | Filter input. Bright sources (saw, pulse, noise) work best. |
| `ff.cv` CV | pitch | ±5 V | 0 V | Adds to the formant shift, 1 V/oct. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ff.out` OUT | audio (`a`) | ±12 V | 1.5 · Σ_k A_k · B_k. |

### Algorithm
Vowel table (frequencies in Hz, linear amplitudes):

| Vowel | F1 | F2 | F3 | A1 | A2 | A3 |
|---|---|---|---|---|---|---|
| A | 730 | 1090 | 2440 | 1.00 | 0.50 | 0.25 |
| E | 530 | 1840 | 2480 | 1.00 | 0.35 | 0.28 |
| I | 270 | 2290 | 3010 | 1.00 | 0.25 | 0.22 |
| O | 570 | 840 | 2410 | 1.00 | 0.45 | 0.10 |
| U | 300 | 870 | 2240 | 1.00 | 0.30 | 0.08 |

Fixed Q per formant: Q_1 = 8, Q_2 = 10, Q_3 = 12. State: three SVFs.

1. i = min(floor(p), 3), t = p − i.
2. For k = 1 … 3: F_k = F_k[i]^(1 − t) · F_k[i + 1]^t · 2^sh, clamped to 40 … min(16000, 0.45 · fs). A_k = (1 − t) · A_k[i] + t · A_k[i + 1].
3. B_k = (1 / Q_k) · BP output of SVF(F_k, Q_k) fed with V(`ff.in`): a band-pass with gain 1 at F_k.
4. O(`ff.out`) = 1.5 · (A_1 B_1 + A_2 B_2 + A_3 B_3).

### Display
None.

### Edge cases
- The frequency interpolation is geometric, so a morph sounds even in pitch.
- The measured peak levels follow the table within 1 dB for A, E and I. For O and U the weak upper formants read up to 1.6 dB high, because they sit on the skirts of the strong ones (parallel structure).
- With a sine input the output level depends strongly on where the sine lies relative to the formants; this is the purpose of the module.

---

## RUST · starved state filter
Classic name: RASP · HP: 2 · Category: FILTERS · Catalogue id: `fr`

**Purpose.** RUST is a two-pole low-pass built from two integrators that cannot move fast enough. Each integrator's input is limited, so loud or resonant signals make the filter fall behind, and the resonance turns from a clean ring into a rasping, unstable growl. One control, BITE, lowers the damping and the limit together. (After the behaviour of filters built from slew-limited amplifiers.)

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `fr.freq` | FREQ | knob (trimmer) | 0 … 100 | 50 | f = clamp(F(`fr.freq`), 10, min(12000, 0.3 · fs)). |
| `fr.bite` | BITE | knob (trimmer) | 0 … 100 | 35 | b = u(`fr.bite`). Damping r = 1.0 − 0.92 · b (1.0 … 0.08). Limit L = 6 · (1 − 0.85 · b) volts (6 … 0.9 V). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `fr.in` IN | audio | ±5 V | 0 V | Filter input. |
| `fr.cv` CV | pitch | ±5 V | 0 V | 1 V/oct on the frequency. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `fr.out` OUT | audio (`a`) | ±12 V | The mean of the low-pass state after each of the two sub-steps. |

### Algorithm
State: bp (0), lp (0). The core runs twice per sample with the same input x = V(`fr.in`) (2× oversampling, zero-order hold). g = 2 · sin(π · f / (2 · fs)).

One sub-step:
1. hp = x − lp − r · bp.
2. bp ← bp + g · sat(hp, L).
3. lp ← lp + g · sat(bp, L).
4. bp ← clamp(bp, −24, 24), lp ← clamp(lp, −24, 24) (safety bound. It is reached by loud inputs at high FREQ and BITE, for example a ±5 V square at BITE 100 with the cutoff at 8 kHz; the engine's ±12 V output limit then clips.)

O(`fr.out`) = (lp after sub-step 1 + lp after sub-step 2) / 2.

For small signals sat is the identity and the filter is a 12 dB/oct low-pass with Q = 1 / r. For large signals the integrators slew at most g · L per sub-step: the cutoff drops and the resonance breaks up.

### Display
None.

### Edge cases
- BITE 0: Q = 1, limit 6 V; a ±5 V input passes almost cleanly below the cutoff (THD 0.14 % at a quarter of the cutoff) and is compressed to gain 0.82 at the cutoff.
- BITE 100: Q = 12.5 for millivolt signals only; at 0.1 V the resonance is already compressed to a gain of about 5, and a ±5 V input has about 10 % THD.
- Input silence: the states decay to 0 for every setting (r > 0).
