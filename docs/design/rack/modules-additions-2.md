# Rack · additional modules, second set

Eight module types added after the first 47: four utilities (LAG, COIN, SHIFT REG, FREQ SHIFT) and four generators built on simulations (CHAOS, CELLS, EKG, BOUNCE). Notation, shared definitions (S1–S10, X1–X8), signal standards and the Controls / Inputs / Outputs conventions are those of `modules-core.md` and `modules-extended.md`.

These modules are not drawn in the mock-ups. Their panel layout is stored in `rack_catalogue.json` (`xy` on controls, `cell` on jacks).

## Shared definitions for this file

| Symbol | Meaning |
|---|---|
| H(id) | Schmitt state of input jack `id` (S2). An unpatched jack is low. |
| edge(id) | Rising edge of input jack `id` (S2). |
| gate(b) | +10 V when b is true, else 0 V. |
| rnd() | Next value of the module's xorshift32 generator, stream 0, uniform in [0, 1). rnd2() is uniform in [−1, 1). The generator is re-seeded from the patch seed on a reset. Draws happen only where a step says so, in the order written. |
| sat(v, L) | L · tanh(v / L). |
| N_trig | ceil(0.001 · fs): the number of samples in 1 ms (S2). |
| internal clock | Sixteenth notes of the transport: level G = io.run and io.phi16 < 0.5; edge E = G and not G of the previous sample. |

---

## CALLUS · slew limiter
Classic name: LAG · HP: 4 · Category: UTILITIES · Catalogue id: `sl`

**Purpose.** CALLUS limits how fast a voltage can change, with separate times for rising and falling. It turns stepped pitch into glides, gates into simple attack-release envelopes, and random steps into smooth curves. MOVE is high while the output is still travelling.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `sl.rise` | RISE | knob (trimmer) | 0 … 100 | 30 | Time for a 10 V rise: T_r = 0.001 · 10^(4 · u(`sl.rise`)) s (1 ms … 10 s). At K = 0 the rise is not limited. |
| `sl.fall` | FALL | knob (trimmer) | 0 … 100 | 30 | Time for a 10 V fall: T_f, same mapping. At K = 0 the fall is not limited. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `sl.in` IN | cv | ±12 V | 0 V | The voltage that is followed. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `sl.out` OUT | cv (`m`) | ±12 V | y. |
| `sl.move` MOVE | gate (`g`) | 0 / +10 V | gate(\|x − y\| > 0.001 V), evaluated after y was updated. |

### Algorithm
State: y (0 V).

1. x = V(`sl.in`).
2. If x > y: if K(`sl.rise`) = 0 then y ← x, else y ← min(x, y + 10 / (T_r · fs)).
3. If x < y: if K(`sl.fall`) = 0 then y ← x, else y ← max(x, y − 10 / (T_f · fs)).
4. Outputs as defined above.

### Display
None.

### Edge cases
- The slew is linear: a 5 V step takes half the set time.
- A reset sets y to 0 V; the output then travels to the input at the set rate.
- Both knobs at 0: OUT equals IN and MOVE stays low.

---

## ALLELE · random gate router
Classic name: COIN · HP: 4 · Category: SEQUENCE & RANDOM · Catalogue id: `bg`

**Purpose.** ALLELE sends each incoming gate to output A or to output B, decided by a weighted coin toss. It makes variations from one clock: fills on B, skipped steps, random accents.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `bg.prob` | PROB | knob | 0 … 100 | 50 | Probability of B: p = clamp(u(`bg.prob`) + V(`bg.pcv`) / 10, 0, 1). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `bg.in` IN | gate | 0 / +10 V | low | Each rising edge tosses the coin. |
| `bg.pcv` P CV | cv | ±10 V | 0 V | Added to the probability, 10 % per volt. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `bg.a` A | gate (`g`) | 0 / +10 V | gate(H(`bg.in`) and side = A). |
| `bg.b` B | gate (`g`) | 0 / +10 V | gate(H(`bg.in`) and side = B). |

### Algorithm
State: side (A), Schmitt state of IN.

1. On edge(`bg.in`): r = rnd(); side ← B if r < p, else A. p is read in that sample.
2. Outputs as defined above. A gate is as long as the input gate.

### Display
None.

### Edge cases
- PROB 0: every gate leaves at A. PROB 100: every gate leaves at B (r < 1 always).
- Exactly one output is high while the input is high; both are low while it is low.
- The sequence of sides is the same after every reset with the same patch seed.

---

## GULLET · analog shift register
Classic name: SHIFT REG · HP: 8 · Category: SEQUENCE & RANDOM · Catalogue id: `sr`

**Purpose.** GULLET samples a voltage on every clock and passes the older samples down a chain of four outputs. Four oscillators fed from the four outputs play the same melody as a canon. With nothing at IN it makes four related random voltages.

### Controls
None.

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `sr.in` IN | cv | ±12 V | a new random voltage per clock: 10 · rnd() − 5 V | Sampled into stage 1 on each clock. |
| `sr.clk` CLOCK | clock | 0 / +10 V | internal clock | Each rising edge shifts the register. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `sr.o1` … `sr.o4` 1 … 4 | cv (`m`) | ±12 V | s_1 … s_4. |

### Algorithm
State: s_1 … s_4 (0 V), Schmitt state of CLOCK, previous internal clock level.

1. Clock edge E: edge(`sr.clk`) if patched(`sr.clk`), else the edge of the internal clock.
2. If E: s_4 ← s_3, s_3 ← s_2, s_2 ← s_1, s_1 ← V(`sr.in`) if patched(`sr.in`), else 10 · rnd() − 5. (rnd() is drawn only when IN is unpatched.)
3. O(`sr.o<n>`) = s_n.

### Display
`display()` = [s_1, s_2, s_3, s_4]. No trace channel. Four vertical bars, stage 1 at the left, each drawn from the centre line: up for positive, down for negative, ±5 V = full height (larger values are clipped). T1/T2 are not used.

### Edge cases
- Transport stopped and CLOCK unpatched: the stages hold.
- Both clock sources are tracked in every sample: unpatching CLOCK in the middle of a sixteenth causes no extra shift, and plugging in a cable that is already high counts as a rising edge.
- The input is sampled in the same sample as the clock edge.

---

## VERTIGO · frequency shifter
Classic name: FREQ SHIFT · HP: 8 · Category: EFFECTS · Catalogue id: `fq`

**Purpose.** VERTIGO moves every frequency of its input up or down by the same number of hertz. Unlike a pitch shift this breaks harmonic relations: small shifts give slow beating and phasing, large shifts give bell-like and metallic tones. Feedback turns the shift into rising or falling spirals.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `fq.shift` | SHIFT | knob (big) | −50 … 50 | 10 | With k = K(`fq.shift`) / 50: f_s = clamp(1000 · k · \|k\|² + 100 · V(`fq.cv`), −4000, 4000) Hz. (Default: +8 Hz.) |
| `fq.fb` | FDBK | knob | 0 … 100 | 0 | Feedback g = 0.9 · u(`fq.fb`). |
| `fq.mix` | MIX | knob | 0 … 100 | 100 | m = u(`fq.mix`): 0 = input only, 1 = shifted only. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `fq.in` IN | audio | ±5 V | 0 V | The signal that is shifted. |
| `fq.cv` CV | cv | ±10 V | 0 V | Adds 100 Hz per volt to the shift (linear, through zero). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `fq.up` UP | audio (`a`) | ±12 V | (1 − m) · V(`fq.in`) + m · up. |
| `fq.down` DOWN | audio (`a`) | ±12 V | (1 − m) · V(`fq.in`) + m · dn. |

### Algorithm
A pair of all-pass chains produces two copies of the input, I and Q, that are 90° apart at every frequency. Each chain is four sections in series; a section with coefficient c has the difference equation y[n] = c² · (x[n] + y[n − 2]) − x[n − 2].

| Chain | c of sections 1 … 4 | After the chain |
|---|---|---|
| I | 0.6923878, 0.9360654322959, 0.9882295226860, 0.9987488452737 | one sample of delay |
| Q | 0.4021921162426, 0.8561710882420, 0.9722909545651, 0.9952884791278 | nothing |

State: the two chains (all 0), carrier phase θ (0), previous shifted value up_prev (0).

1. x = V(`fq.in`) + g · sat(up_prev, 8).
2. I and Q = outputs of the two chains fed with x.
3. θ ← frac(θ + f_s / fs) (frac keeps θ in [0, 1) for negative f_s too). c = cos(2π θ), s = sin(2π θ).
4. up = I · c + Q · s. dn = I · c − Q · s.
5. up_prev ← up. Outputs as defined above.

With these chains Q leads I by 90°, so `up` moves a sine at f to f + f_s and `dn` moves it to f − f_s.

### Display
None.

### Edge cases
- f_s = 0: UP and DOWN are the input with its phases changed, not the input itself.
- The unwanted sideband is at least 44 dB below the wanted one for input frequencies from 0.002 · fs to 0.498 · fs (measured at fs = 48 kHz; worst point near 1.8 kHz).
- Frequencies shifted below 0 Hz fold back up; frequencies shifted above fs / 2 alias. No band-limiting is applied.
- One pass through the shifter has a gain of up to √2 where the two sidebands coincide (0 Hz and fs / 2), so the loop gain can exceed 1 above FDBK ≈ 78. sat keeps the loop bounded, but at some shifts it rings on without input: at FDBK 100 and f_s = ±250 Hz it holds about 2.7 V, including DC for the negative shift. At FDBK 75 and below it always decays.
- With the jack limited to ±12 V the largest reachable shift is ±2200 Hz; the ±4000 Hz clamp is a safety bound.

---

## SEIZURE · chaotic attractor
Classic name: CHAOS · HP: 12 · Category: SOURCES · Catalogue id: `lz`

**Purpose.** SEIZURE runs the Lorenz system: three voltages that circle two points and switch between them in a pattern that never repeats. Slow, it is a modulation source with three related outputs; fast, it is a noisy oscillator. LOBE tells which of the two points the orbit is circling.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `lz.rate` | RATE | knob | 0 … 100 | 35 | Speed v = min(0.02 · 25000^u(`lz.rate`) · 2^V(`lz.ratecv`), 0.02 · fs) time units per second (0.02 … 500 on the knob). One loop around a lobe takes about 0.7 time units at the defaults (0.5 … 1.0 over the knob ranges). |
| `lz.chaos` | CHAOS | knob | 0 … 100 | 0 | ρ = 30 + 26 · u(`lz.chaos`) (30 … 56): larger orbits, more lobe switches. |
| `lz.shape` | SHAPE | knob | 0 … 100 | 73 | β = 1.2 + 2.0 · u(`lz.shape`) (1.2 … 3.2; 73 ≈ the classic 8/3). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `lz.ratecv` RATE | pitch | ±5 V | 0 V | Doubles the speed per volt. |
| `lz.rst` RESET | gate | 0 / +10 V | low | A rising edge puts the system back at its start point. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `lz.x` X | cv (`m`) | about ±5 V (±8 V at CHAOS 100) | 0.25 · x. |
| `lz.y` Y | cv (`m`) | about ±5 V (±9 V at CHAOS 100) | 0.18 · y. |
| `lz.z` Z | cv (`m`) | about −7 … +5.5 V (−12 … +10 V at CHAOS 100) | 0.25 · (z − (ρ − 1)). |
| `lz.lobe` LOBE | gate (`g`) | 0 / +10 V | gate(x > 0). |

### Algorithm
The system, with σ = 10: dx/dt = σ · (y − x), dy/dt = x · (ρ − z) − y, dz/dt = x · y − β · z.

State: x, y, z. Start point: (1, 1, ρ − 1) with the ρ of that sample.

1. On the first sample after a reset and on edge(`lz.rst`): (x, y, z) ← start point.
2. One classic fourth-order Runge–Kutta step of length dt = v / fs.
3. If x, y or z is not finite, or |x| > 1000: (x, y, z) ← start point.
4. Outputs as defined above. trace[0] = O(`lz.x`), trace[1] = O(`lz.z`).

`pub fn rk4(x, y, z, rho, beta, dt) -> (f64, f64, f64)` is the step of 2, exported for the display's preview.

### Display
`display()` = [O(`lz.x`), O(`lz.z`), v, ρ]. Trace channels 0 (X) and 1 (Z). The display plots Z (vertical, −7.3 · q … +6 · q V) against X (horizontal, ±6.2 · sqrt(q) V), with q = (ρ − 1) / 29 so that the figure fills the display at every CHAOS setting, for the most recent 6 / v seconds, clamped to 0.02 … 5 s, as one line: the two-lobed figure of the attractor. A dot marks the current point. Colour slot 0. T1 = "R <ρ with one decimal>", T2 = the speed: "<v> /S" with two decimals below 10 and none above.

Before audio has run the display draws 400 steps of dt = 0.015 from the start point with the knob values.

### Edge cases
- The speed is limited so that dt ≤ 0.02; the integration is stable there for every knob setting.
- ρ and β stay above the value where the two fixed points become stable (ρ > 27.9 for β ≤ 3.2), so the orbit does not come to rest.
- Two resets give the same orbit. The orbit does not depend on the patch seed.

---

## CULTURE · cellular automaton sequencer
Classic name: CELLS · HP: 12 · Category: SEQUENCE & RANDOM · Catalogue id: `ca`

**Purpose.** CULTURE grows a row of up to 16 cells by one of the 256 elementary cellular automaton rules and plays the row as a gate pattern, one cell per clock. When the row has been played, the next generation is computed. Some rules repeat, some die, some (30, 45, 110) run for a long time before they repeat; on a ring this short every rule repeats or dies in the end. MUT flips a random cell now and then to keep a dead or stuck row alive.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ca.rule` | RULE | stepped knob | 0 … 255 | 110 | Rule number R (Wolfram numbering). |
| `ca.len` | LEN | stepped knob | 4 … 16 | 16 | Row length L. The row is a ring: cell 0 and cell L − 1 are neighbours. |
| `ca.mut` | MUT | knob | 0 … 100 | 0 | Probability u(`ca.mut`) that one random cell flips in a new generation. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ca.clk` CLOCK | clock | 0 / +10 V | internal clock | Each rising edge moves to the next cell. |
| `ca.rst` RESET | gate | 0 / +10 V | low | A rising edge restores the start row; the next clock plays cell 0. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ca.gate` GATE | gate (`g`) | 0 / +10 V | gate(G and p ≥ 0 and cell(p)). G is the clock level. |
| `ca.cv` CV | cv (`m`) | 0 … +4 V | 4 · n / 15, where n = 8 · cell(p) + 4 · cell(p + 1) + 2 · cell(p + 2) + cell(p + 3), indices modulo L. 0 V while p = −1. |
| `ca.gen` GEN | gate (`g`) | 0 / +10 V | 1 ms trigger when a new generation is computed. |
| `ca.dens` DENS | cv (`m`) | 0 … +10 V | 10 · (number of live cells) / L. |

### Algorithm
State: row (bit i = cell i), the two previous generations prev_1 and prev_2 (0), position p (−1), Schmitt states, previous internal clock level, previous run flag, one trigger pulse generator. Start row: only cell floor(L / 2) is alive.

next(row): for every i < L, with l = cell((i − 1) mod L), c = cell(i), r = cell((i + 1) mod L): the new cell i is bit (4 · l + 2 · c + r) of R. All cells are computed from the old row.

1. L = S(`ca.len`). If L changed: cells i ≥ L are cleared in row, prev_1 and prev_2; if p ≥ L then p ← p mod L.
2. Clock level G and edge E: from CLOCK if patched, else the internal clock. With CLOCK unpatched, on the sample where io.run changes from false to true: p ← −1.
3. On the first sample after a reset and on edge(`ca.rst`): row ← start row, prev_1 ← 0, prev_2 ← 0, p ← −1.
4. If E: p ← p + 1. If p ≥ L:
   - prev_2 ← prev_1, prev_1 ← row, row ← next(row).
   - r1 = rnd(). If r1 < u(`ca.mut`): r2 = rnd(), and cell floor(r2 · L) of row is flipped. (r2 is drawn only then.)
   - p ← 0. Fire GEN.
5. Outputs as defined above.

`pub fn next_row(row: u32, len: i32, rule: i32) -> u32` is next(row), exported for tests.

### Display
`display()` = [row, prev_1, prev_2, q + 32 · L] with q = p, or 31 while p = −1. No trace channel. Three rows of L square cells: prev_2 at the top (faint), prev_1 in the middle (dim), the current row at the bottom (bright). A live cell is a filled square, a dead cell a small dot. The cell at p has a frame. Colour slot 1. T1/T2 are not used. Before audio has run: the start row for the LEN knob, no previous generations, no frame.

### Edge cases
- Rule 0 kills the row in one generation; with MUT at 0 it then stays empty and GATE stays low.
- RULE takes effect at the next generation; LEN takes effect immediately. Lowering LEN clears the cells beyond it: from the start row at LEN 16 (cell 8 alive), LEN 8 or less leaves an empty row until a reset or a mutation.
- A reset does not cut a GEN trigger that is running.
- A reset edge and a clock edge in the same sample: the reset is applied first, so that clock plays cell 0 of the start row.
- Transport stopped and CLOCK unpatched: no steps, GATE low.

---

## LIFELINE · heartbeat oscillator
Classic name: EKG · HP: 12 · Category: SOURCES · Catalogue id: `ek`

**Purpose.** LIFELINE produces the trace of a heart monitor: a small P wave, the sharp QRS spike and a round T wave, once per beat. Slow, it is a modulation shape with a built-in accent and a gate on every beat. At audio rate it is a thin, nasal oscillator. ARRHY makes the rhythm irregular and drops beats. A gate at FLAT stops the heart.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ek.rate` | RATE | knob | 0 … 100 | 10 | f = clamp(0.5 · 2^(11 · u(`ek.rate`) + V(`ek.voct`)), 0.05, fs / 8) Hz (0.5 Hz = 30 BPM … 1024 Hz on the knob; default 1.07 Hz = 64 BPM). |
| `ek.width` | WIDTH | knob | 0 … 100 | 50 | Width factor of all five waves: ws = 2^(2 · u(`ek.width`) − 1) (0.5 … 2). |
| `ek.arr` | ARRHY | knob | 0 … 100 | 0 | Irregularity a = u(`ek.arr`). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ek.voct` V/OCT | pitch | ±5 V | 0 V | 1 V/oct on the rate. |
| `ek.sync` SYNC | gate | 0 / +10 V | low | A rising edge starts a new beat at once. |
| `ek.flat` FLAT | gate | 0 / +10 V | low | While high: no beats, OUT at 0 V. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ek.out` OUT | audio (`a`) | −1.25 … +5 V | 5 · b · w(φ). |
| `ek.beat` BEAT | gate (`g`) | 0 / +10 V | gate(not flat and b = 1 and 0.32 ≤ φ < 0.40): high during the QRS spike. |
| `ek.phase` PHASE | cv (`m`) | 0 … +10 V | 10 · φ. |

### Algorithm
The wave is a sum of five bell curves over the beat phase φ in [0, 1):

| Wave | Centre c_k | Width σ_k | Height A_k |
|---|---|---|---|
| P | 0.18 | 0.025 | 0.15 |
| Q | 0.335 | 0.008 | −0.12 |
| R | 0.36 | 0.011 | 1.00 |
| S | 0.385 | 0.009 | −0.25 |
| T | 0.58 | 0.045 | 0.30 |

w(φ) = Σ_k A_k · exp(−0.5 · (d_k / s_k)²), with d_k = φ − c_k wrapped into −0.5 … +0.5 and s_k = max(ws · σ_k, σ_min). σ_min = 1.5 · f_b / fs keeps every bell at least 1.5 samples wide at audio rates.

`pub fn wave(phi: f64, ws: f64, sigma_min: f64) -> f64` is w, exported for the display's preview.

State: φ (0), period factor mf (1), beat amplitude b (1), Schmitt states of SYNC and FLAT.

"New beat": r1 = rnd2(), r2 = rnd() (both always drawn, in this order); mf ← 1 + 0.4 · a · r1; b ← 0 if r2 < 0.12 · a, else 1.

1. flat = H(`ek.flat`). If flat: O(`ek.out`) = 0, O(`ek.beat`) = 0, O(`ek.phase`) = 10 · φ, trace[0] = 0, and the sample ends here (φ holds; a SYNC edge in this sample is still consumed by its Schmitt state and ignored).
2. On edge(`ek.sync`): φ ← 0 and a new beat.
3. Beat rate f_b = f / mf. φ ← φ + f_b / fs. If φ ≥ 1: φ ← φ − floor(φ) and a new beat.
4. Outputs as defined above. trace[0] = O(`ek.out`).

### Display
`display()` = [60 · f, b, flat as 0 / 1, 0]. Trace channel 0 is OUT, range −2 … +6 V, window 2.5 / f seconds clamped to 0.02 … 4 s. Colour slot 0. T1 = "<round(60 f)> BPM" for f < 20 Hz, else "<round(f)> HZ". T2 = "FLAT" while flat, "SKIP" while b = 0, else empty.

Before audio has run the display draws 2.5 beats of w with the WIDTH knob.

### Edge cases
- ARRHY 0: every beat has the same length and none is dropped. The random generator is still drawn on every beat.
- ARRHY 100: each beat is 0.6 … 1.4 times the set period and about one beat in eight is dropped (b = 0: OUT stays at 0 V and BEAT stays low for that beat).
- The wave has a positive mean of about 0.06 (0.3 V at OUT) at WIDTH 50; it is proportional to the width factor (0.03 at WIDTH 0, 0.13 at WIDTH 100) and rises at audio rates (0.095 at 1 kHz). No DC blocker is applied, so that the slow trace keeps its flat baseline.
- At high rates the bells are widened to 1.5 samples: at 1 kHz and fs = 48 kHz the spike is 3.7 V instead of 5 V and folded harmonics are 97 dB below the fundamental. Far above the knob range (V/OCT only) the widening swallows the baseline: at fs / 8 OUT swings +0.7 … +4.4 V.

---

## SPLATTER · bouncing ball
Classic name: BOUNCE · HP: 8 · Category: ENVELOPES & LFOS · Catalogue id: `bb`

**Purpose.** SPLATTER drops a ball and reports every time it hits the floor. The hits come faster and weaker until the ball rests: an accelerating burst of triggers with a matching velocity voltage, the sound of a dropped coin or ping-pong ball when it triggers a drum or an envelope. With nothing at DROP it drops itself again whenever it has come to rest.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `bb.grav` | GRAV | knob | 0 … 100 | 50 | Time of the first fall: T = clamp(2 · 0.01^u(`bb.grav`) · 2^(−V(`bb.gcv`)), 0.005, 8) s (2 s … 20 ms on the knob). Gravity g = 2 / T² height units per s². |
| `bb.elast` | ELAST | knob | 0 … 100 | 70 | Fraction of the speed kept at each hit: e = 0.3 + 0.67 · u(`bb.elast`) (0.3 … 0.97). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `bb.drop` DROP | gate | 0 / +10 V | drops itself (see Algorithm, step 1) | A rising edge lifts the ball to height 1 and lets go. |
| `bb.gcv` G CV | cv | ±5 V | 0 V | Halves the fall time per volt. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `bb.hit` HIT | gate (`g`) | 0 / +10 V | 1 ms trigger at every hit. |
| `bb.height` HEIGHT | cv (`m`) | 0 … +8 V | 8 · h. |
| `bb.vel` VEL | cv (`m`) | 0 … +10 V | 10 · vel: the strength of the last hit, held until the next hit. |
| `bb.rest` REST | gate (`g`) | 0 / +10 V | gate(resting). |

### Algorithm
State: height h (0), speed v (0), resting (true), samples at rest n_rest (0), vel (0), hit count n (0), Schmitt state of DROP, one trigger pulse generator.

"Drop": h ← 1, v ← 0, resting ← false, n ← 0, n_rest ← 0.

0. If g differs from the g of the previous sample and the ball is not resting: v ← v · sqrt(g / g_previous).
1. Drop when: patched(`bb.drop`) and edge(`bb.drop`); or not patched(`bb.drop`) and resting and n_rest ≥ N_trig. (After a reset the ball rests, so an unpatched module drops for the first time after 1 ms.)
2. If resting: n_rest ← n_rest + 1. Otherwise:
   - v ← v − g / fs, then h ← h + v / fs.
   - If h ≤ 0: speed s = −v. vel ← clamp(s / sqrt(2 · g), 0, 1). Fire HIT. n ← n + 1. v ← e · s. h ← 0.
     If v² / (2 · g) < 0.001 (the next bounce would stay under a thousandth of the drop height): resting ← true, v ← 0, n_rest ← 0.
3. Outputs as defined above. trace[0] = h.

### Display
`display()` = [h, n, resting as 0 / 1, vel]. Trace channel 0 is the height, range 0 … 1, window 2 s. Colour slot 2. T1 = "<n> HITS". T2 = "REST" while resting, else empty.

Before audio has run the display draws the first 2 s of a drop computed with the knob values.

### Edge cases
- The number of hits depends almost only on ELAST: 3 at 0, 14 at 70 (the default), about 112 at 100. At the shortest fall times the last hits merge and ELAST 100 gives fewer (100 at GRAV 100).
- A DROP edge while the ball is in the air lifts it back to height 1.
- With DROP unpatched REST is a pulse of N_trig + 1 samples between two drops.
- A gravity change while the ball is in the air rescales its speed (step 0), so the height curve keeps its shape and HEIGHT stays within 0 … +8 V.
- At most one hit can happen per sample; at the highest gravity the last, fastest hits are a few samples apart and their 1 ms triggers merge into one gate.
