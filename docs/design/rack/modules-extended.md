# Bloody Rack: extended module specifications

Status: implementation specification, version 1. Companion files: `rack-system.md` (signal standards, evaluation order, transport, patch format) and `modules-core.md` (shared definitions S1 to S10 and the 14 core modules).
Control and jack ids, labels, ranges, defaults and units are taken unchanged from `rack_catalogue.json`. Every choice the catalogue leaves open is marked "(design decision)".

Modules, in order: CAPILLARY, DILUTE, CHAMBERS, SYNAPSE, FEVER, NERVE, TYPING, SHUNT, PACEMAKER, DRIP, MEMBRANE, IRON, STETHO, TRANSFUSE, SEPTUM, DOSE, PLASMA, SCALPEL, TOURNIQUET, LYMPH, GRAFT, THUMP, SCAR, GAUZE.

---

## Shared definitions (extended set)

The shared definitions S1 to S10 of `modules-core.md` apply unchanged: notation K(), u(), S(), V(), O(), patched(), clamp, frac (S1); Schmitt edge detection and the trigger pulse generator (S2); pitch (S3); polyBLEP oscillators (S4); LP1, HP1, smoothing with time constant τ and the TPT state-variable filter SVF (S5); delay lines with linear and Hermite reads (S6); xorshift32 with rnd(), rnd2() and the seeding rule (S7); sat() (S8); envelope shape (S10). The definitions X1 to X8 below are added for the modules of this file. They are normative.

### X1. Additional notation

| Symbol | Meaning |
|---|---|
| patchedOut(id) | True when at least one cable leaves output jack `id`. |
| N_trig | ceil(0.001 · fs): the number of samples in 1 ms. |
| gate(b) | +10 V if the boolean b is true, else 0 V. |
| H(id) | Schmitt state (S2) of input jack `id` after this sample's update: true = high. |
| edge(id) | True on the sample where H(id) changes from false to true. |
| expT(x, a, b) | a · (b / a)^x: exponential taper from a at x = 0 to b at x = 1. |
| lin(d) | 10^(d / 20): decibels to linear gain. |
| round(x) | Nearest integer; a value exactly halfway rounds away from zero. |
| x mod n | Mathematical modulo: the result is always in 0 … n − 1, also for negative x. |

Kind "stepped knob" has the meaning of `rack-system.md` section 5.1: the catalogue kind is `knob`, the value is used as an unsmoothed integer. Kind "knob (trimmer)" is a knob drawn small; it behaves as a knob.

Signal type codes in the Outputs tables are those of `rack-system.md` section 2: `a` audio, `p` pitch, `g` gate, trigger and clock, `m` modulation CV. The catalogue signal names map as: audio → `a`, pitch → `p`, gate and clock → `g`, cv → `m`.

### X2. Clock period meter

State: timer `ct` = 0 (samples), `edges` = 0, period `P` = P0 (samples; P0 is given by the module).

Per sample, with ck = "a rising edge on the clock jack in this sample":

```
ct = min(ct + 1, 2^30)
if ck:
    if edges ≥ 1:  P = ct
    ct = 0
    edges = min(edges + 1, 2)
```

P is "measured" when `edges` = 2. P is the number of samples between the two most recent rising edges. A clock that stops leaves P unchanged.

### X3. Step counter with reset

State: position `pos` = −1 (integer; −1 means "armed": the next clock lands on step 0), `sc` = 2^30 (samples since the last clock edge). L is the cycle length given by the module. next(pos) = (pos + 1) mod L unless the module defines another rule.

Per sample, with ck = edge(clock jack) and rs = edge(reset jack):

```
sc = min(sc + 1, 2^30)
if rs:
    if ck or sc ≤ N_trig:   pos = 0          # the clock belongs to the reset: step 0 is playing
    else:                   pos = −1         # armed: the next clock starts step 0
    if ck: sc = 0
else if ck:
    pos = next(pos)                          # from −1 this gives 0
    sc = 0
```

The active step is a = max(pos, 0). Consequences: a reset alone selects step 0 at once and the next clock keeps step 0 (it does not skip to step 1); a reset that arrives together with a clock, or up to 1 ms after one, selects step 0 as the step of that clock.

### X4. Equal-power gains

For a position x in 0 … 1: epL(x) = cos(π · x / 2), epR(x) = sin(π · x / 2). epL² + epR² = 1 for every x; both are 0.7071 (−3.01 dB) at x = 0.5.

### X5. Morphing modulation waveform

The same waveform set as TIDE. For a phase q in [0, 1) and a shape value s in 0 … 1:

```
W0 = sin(2π·q)
W1 = 1 − 4·|frac(q + 0.25) − 0.5|        # triangle aligned with the sine
W2 = 1 − 2·q                              # falling sawtooth
W3 = +1 if q < 0.5 else −1                # square
sh = min(3·s, 2.999);  n = floor(sh);  t = sh − n
morph(q, s) = (1 − t)·W_n + t·W_(n+1)
```

The result is in −1 … +1. The waveforms are not band-limited.

### X6. Oversampling by 4 around a memoryless non-linearity

Used by PLASMA. One FIR prototype serves as interpolation and as decimation filter:

```
h[n] = w[n] · 0.25 · sinc((n − 31) / 4),   n = 0 … 62
sinc(x) = sin(πx) / (πx), sinc(0) = 1
w[n] = 0.42 − 0.5·cos(2πn / 62) + 0.08·cos(4πn / 62)
h is then scaled so that Σ h[n] = 1;  h[63] = 0
```

- **Upsampler.** History xi[0 … 15] of input samples (xi[0] = newest), cleared to 0. For each input sample, after pushing it, four subsamples are produced in time order k = 0, 1, 2, 3: s_k = 4 · Σ_{j = 0 … 15} h[4j + k] · xi[j].
- **Non-linearity.** Applied to each subsample separately.
- **Decimator.** History z[0 … 62] of processed subsamples (z[0] = newest), cleared to 0. The four processed subsamples are pushed in time order; after the fourth: out = Σ_{n = 0 … 62} h[n] · z[n].

Total latency: 62 subsamples = 15.5 samples at fs.

### X7. Linear gain ramp

ramp(g, target, T): δ = 1 / (T · fs); g += clamp(target − g, −δ, +δ). A full 0 → 1 change takes T seconds.

### X8. Standard trace display

Unless a module says otherwise, "Trace: O(jack), window W, range R" means: the display draws the most recent W seconds of that output from the module's trace buffer (`rack-system.md` section 11), with the voltage range R mapped to the full trace height (values outside R are clipped to the display edge). T1 is the text slot at the top left, T2 the slot at the top right. Colours: red `#FF2A3C`, gold `#E8C56A`, blue `#9BA6F2`.

---

## CAPILLARY · buffered multiple
Classic name: BUF MULT · HP: 4 · Category: UTILITIES · Mock-up id: `cp`

**Purpose.** CAPILLARY copies a signal to several outputs without loss. It has two sections, A and B, with two outputs each. With nothing patched to IN B, section B copies IN A, so the module becomes a one-to-four multiple.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| (none) | | | | | The module has no controls. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `cp.ina` IN A | cv (any signal) | ±12 V | 0 V | Source of A 1 and A 2. |
| `cp.inb` IN B | cv (any signal) | ±12 V | V(`cp.ina`) (normalled to IN A) | Source of B 1 and B 2. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `cp.a1` A 1 | cv (`m`) | ±12 V | V(`cp.ina`). |
| `cp.a2` A 2 | cv (`m`) | ±12 V | V(`cp.ina`). |
| `cp.b1` B 1 | cv (`m`) | ±12 V | V(`cp.inb`) if patched(`cp.inb`), else V(`cp.ina`). |
| `cp.b2` B 2 | cv (`m`) | ±12 V | Same as B 1. |

### Algorithm
CAPILLARY has no state, no filter, no random generator. Gain is exactly 1; the copy is made in the same sample (no delay).

1. a = V(`cp.ina`).
2. b = V(`cp.inb`) if patched(`cp.inb`), else a.
3. O(`cp.a1`) = a. O(`cp.a2`) = a.
4. O(`cp.b1`) = b. O(`cp.b2`) = b.

### Display
None. The panel has no display and no lamps.

### Edge cases
- Nothing patched: all four outputs are 0 V.
- Only IN B patched: A 1 and A 2 are 0 V; B 1 and B 2 carry IN B.
- Pitch voltages are copied exactly (64-bit arithmetic, unity gain), so no tuning error is introduced.
- Inputs beyond ±12 V cannot occur, because every output in the rack is limited to ±12 V.

---

## DILUTE · attenuverter offset
Classic name: 3X ATTEN · HP: 12 · Category: UTILITIES · Mock-up id: `di`

**Purpose.** DILUTE has three identical channels. Each channel multiplies its input by a gain between −1 and +1 (attenuate, mute at the centre, invert) and then adds a constant voltage. Inputs 2 and 3 are normalled to the input above, so one source can be scaled three ways. With nothing patched a channel is a voltage source set by its OFFS trimmer.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `di.a1` | AMT 1 | knob | −100 … 100 % | 100 | Linear gain g1 = K(`di.a1`) / 100 (−1 … +1; 0 % mutes; negative values invert). |
| `di.a2` | AMT 2 | knob | −100 … 100 % | 50 | Linear gain g2 = K(`di.a2`) / 100. |
| `di.a3` | AMT 3 | knob | −100 … 100 % | −100 | Linear gain g3 = K(`di.a3`) / 100. |
| `di.o1` | OFFS 1 | knob (trimmer) | −100 … 100 % | 0 | Offset voltage c1 = 5 V · K(`di.o1`) / 100 (−5 … +5 V, linear) (design decision). |
| `di.o2` | OFFS 2 | knob (trimmer) | −100 … 100 % | 0 | Offset voltage c2 = 5 V · K(`di.o2`) / 100. |
| `di.o3` | OFFS 3 | knob (trimmer) | −100 … 100 % | 0 | Offset voltage c3 = 5 V · K(`di.o3`) / 100. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `di.in1` IN 1 | cv or audio | ±10 V | 0 V | x1 = V(`di.in1`). |
| `di.in2` IN 2 | cv or audio | ±10 V | x1 (normalled to the signal of IN 1) (design decision) | x2. |
| `di.in3` IN 3 | cv or audio | ±10 V | x2 (normalled to the signal of IN 2) (design decision) | x3. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `di.out1` OUT 1 | cv (`m`) | ±12 V | g1 · x1 + c1. |
| `di.out2` OUT 2 | cv (`m`) | ±12 V | g2 · x2 + c2. |
| `di.out3` OUT 3 | cv (`m`) | ±12 V | g3 · x3 + c3. |

### Algorithm
DILUTE has no state (other than the knob smoothers), no filter, no random generator. It is DC-coupled.

1. x1 = V(`di.in1`).
2. x2 = V(`di.in2`) if patched(`di.in2`), else x1.
3. x3 = V(`di.in3`) if patched(`di.in3`), else x2.
4. O(`di.out1`) = (K(`di.a1`) / 100) · x1 + 0.05 · K(`di.o1`).
5. O(`di.out2`) = (K(`di.a2`) / 100) · x2 + 0.05 · K(`di.o2`).
6. O(`di.out3`) = (K(`di.a3`) / 100) · x3 + 0.05 · K(`di.o3`).

The normalling passes the input signal of the channel above, not its output: AMT and OFFS of one channel never affect another channel.

### Display
Blue. T1: "CH 1". Trace: O(`di.out1`), window 0.5 s, range −10 … +10 V.

### Edge cases
- Nothing patched: each output is its offset voltage (−5 … +5 V), 0 V at the defaults.
- AMT at 0 %: the input is muted and the output is the offset alone.
- A ±10 V input at AMT ±100 % with a ±5 V offset reaches ±15 V before the limit; the output is hard-limited at ±12 V.
- Knob changes are smoothed over 5 ms, so sweeping AMT through 0 produces no step.
- With the defaults and one source in IN 1: OUT 1 is the source, OUT 2 the source at half level, OUT 3 the inverted source.

---

## CHAMBERS · quad vca
Classic name: QUAD VCA · HP: 16 · Category: AMPS & MIXERS · Mock-up id: `qv`

**Purpose.** CHAMBERS contains four independent voltage-controlled amplifiers. An output that has no cable is added to the next channel's output, so the unpatched channels form a mixer chain: with only OUT 4 patched it carries the mix of all four channels. One EXPO switch selects the control law for all four channels.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `qv.lv1` | LEVEL 1 | knob | 0 … 100 % | 80 | Linear channel gain L1 = 1.25 · u(`qv.lv1`) (0 … 1.25; 80 % = unity; 100 % = +1.94 dB). |
| `qv.lv2` | LEVEL 2 | knob | 0 … 100 % | 80 | L2 = 1.25 · u(`qv.lv2`). |
| `qv.lv3` | LEVEL 3 | knob | 0 … 100 % | 80 | L3 = 1.25 · u(`qv.lv3`). |
| `qv.lv4` | LEVEL 4 | knob | 0 … 100 % | 80 | L4 = 1.25 · u(`qv.lv4`). |
| `qv.exp` | EXPO | toggle | OFF / ON | OFF | OFF: amplifier gain = ctl (linear). ON: amplifier gain = (1000^ctl − 1) / 999 (exponential, 60 dB span, exactly 0 at ctl = 0 and 1 at ctl = 1). Applies to all four channels. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `qv.in1` IN 1 | audio or cv | ±5 V | 0 V | Signal of channel 1. |
| `qv.in2` IN 2 | audio or cv | ±5 V | 0 V | Signal of channel 2. |
| `qv.in3` IN 3 | audio or cv | ±5 V | 0 V | Signal of channel 3. |
| `qv.in4` IN 4 | audio or cv | ±5 V | 0 V | Signal of channel 4. |
| `qv.cv1` CV 1 | unipolar cv | 0 … +10 V | +10 V (normalled) | ctl1 = clamp(V(`qv.cv1`) / 10, 0, 1). |
| `qv.cv2` CV 2 | unipolar cv | 0 … +10 V | +10 V (normalled) | ctl2 = clamp(V(`qv.cv2`) / 10, 0, 1). |
| `qv.cv3` CV 3 | unipolar cv | 0 … +10 V | +10 V (normalled) | ctl3 = clamp(V(`qv.cv3`) / 10, 0, 1). |
| `qv.cv4` CV 4 | unipolar cv | 0 … +10 V | +10 V (normalled) | ctl4 = clamp(V(`qv.cv4`) / 10, 0, 1). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `qv.out1` OUT 1 | audio (`a`) | ±12 V | Channel 1. |
| `qv.out2` OUT 2 | audio (`a`) | ±12 V | Channel 2, plus the cascade from OUT 1 when OUT 1 has no cable. |
| `qv.out3` OUT 3 | audio (`a`) | ±12 V | Channel 3, plus the cascade from OUT 2 when OUT 2 has no cable. |
| `qv.out4` OUT 4 | audio (`a`) | ±12 V | Channel 4, plus the cascade from OUT 3 when OUT 3 has no cable. |

### Algorithm
CHAMBERS has no state, no filter, no random generator. It is DC-coupled.

1. Control values (each CV reads +10 V when unpatched): ctl1 = clamp(V(`qv.cv1`) / 10, 0, 1); ctl2 = clamp(V(`qv.cv2`) / 10, 0, 1); ctl3 = clamp(V(`qv.cv3`) / 10, 0, 1); ctl4 = clamp(V(`qv.cv4`) / 10, 0, 1).
2. Law: for n = 1 … 4: ga_n = (1000^ctl_n − 1) / 999 if S(`qv.exp`) is ON, else ctl_n.
3. Channel signals:
   y1 = V(`qv.in1`) · 1.25 · u(`qv.lv1`) · ga_1;
   y2 = V(`qv.in2`) · 1.25 · u(`qv.lv2`) · ga_2;
   y3 = V(`qv.in3`) · 1.25 · u(`qv.lv3`) · ga_3;
   y4 = V(`qv.in4`) · 1.25 · u(`qv.lv4`) · ga_4.
4. Cascade (the cascade carries the unlimited sum, not the ±12 V limited jack value):
   c1 = y1;
   c2 = y2 + (0 if patchedOut(`qv.out1`) else c1);
   c3 = y3 + (0 if patchedOut(`qv.out2`) else c2);
   c4 = y4 + (0 if patchedOut(`qv.out3`) else c3).
5. O(`qv.out1`) = c1. O(`qv.out2`) = c2. O(`qv.out3`) = c3. O(`qv.out4`) = c4.

### Display
Red. T1: "CH 1". Trace: O(`qv.out1`), window 0.1 s, range −5 … +5 V. The toggle lamp shows S(`qv.exp`).

### Edge cases
- CV unpatched: that amplifier is fully open; the channel is a level control.
- CV at or below 0 V: the channel is silent in both laws. CV above +10 V does not raise the gain above the LEVEL setting. Negative CV does not invert.
- Patching a cable into OUT 2 removes channels 1 and 2 from OUT 3 and OUT 4 on the next block boundary; the level step is not faded.
- OUT 4 patched or not makes no difference to any other output: the chain ends there.
- Four full-level inputs sum to more than ±12 V at OUT 4; the sum is hard-limited.
- Toggling EXPO while sounding changes the gain law on the next sample; a level step is audible when a ctl value is between 0 and 1.

---

## SYNAPSE · boolean logic
Classic name: LOGIC · HP: 8 · Category: CLOCK & LOGIC · Mock-up id: `lg`

**Purpose.** SYNAPSE compares two inputs against an adjustable threshold and outputs the four logic combinations AND, OR, XOR and NOT A as gates. Because the threshold is adjustable, the module also works as a comparator for LFOs, envelopes and audio. SMOOTH rounds the output edges for use as control voltages.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `lg.th` | THRESH | knob | 0 … 100 % | 50 | Threshold voltage Vt = 0.5 V + 9.0 V · u(`lg.th`) (0.5 … 9.5 V, linear; default 5.0 V), with a fixed hysteresis of ±0.25 V around Vt (design decision: this module uses its own threshold in place of the system 2.0 V / 1.0 V Schmitt levels). |
| `lg.slew` | SMOOTH | knob (trimmer) | 0 … 100 | 0 | Output smoothing (design decision). K(`lg.slew`) < 0.5: none. Otherwise a one-pole low-pass on each output with time constant τ = expT(u(`lg.slew`), 0.0001 s, 0.1 s) (0.1 ms … 100 ms, exponential taper). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `lg.a` A | gate (any signal) | 0 … +10 V | 0 V (reads as false) | Logic value A: true when V(`lg.a`) rises above Vt + 0.25 V, false when it falls below Vt − 0.25 V, else unchanged. |
| `lg.b` B | gate (any signal) | 0 … +10 V | 0 V (reads as false) | Logic value B, same rule with V(`lg.b`). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `lg.and` AND | gate (`g`) | 0 … +10 V | High when A and B are both true. |
| `lg.or` OR | gate (`g`) | 0 … +10 V | High when A or B or both are true. |
| `lg.xor` XOR | gate (`g`) | 0 … +10 V | High when exactly one of A and B is true. |
| `lg.not` NOT A | gate (`g`) | 0 … +10 V | High when A is false. |

### Algorithm
State: comparator states `ha` = false, `hb` = false; four smoothing states y_and = 0, y_or = 0, y_xor = 0, y_not = 0 (volts). No random generator.

1. Vt = 0.5 + 9.0 · u(`lg.th`).
2. Comparator A: if V(`lg.a`) > Vt + 0.25: `ha` = true; else if V(`lg.a`) < Vt − 0.25: `ha` = false.
3. Comparator B: if V(`lg.b`) > Vt + 0.25: `hb` = true; else if V(`lg.b`) < Vt − 0.25: `hb` = false.
4. Targets: t_and = gate(`ha` and `hb`); t_or = gate(`ha` or `hb`); t_xor = gate(`ha` ≠ `hb`); t_not = gate(not `ha`).
5. Smoothing: if K(`lg.slew`) < 0.5: each y = its target. Otherwise: τ = 0.0001 · 1000^u(`lg.slew`); a = 1 − exp(−1 / (τ · fs)); for each of the four states: y += a · (target − y).
6. O(`lg.and`) = y_and. O(`lg.or`) = y_or. O(`lg.xor`) = y_xor. O(`lg.not`) = y_not.

### Display
Gold. T1: "AND". Trace: O(`lg.and`), window 2.0 s, range 0 … +10 V (0 V at the bottom).

### Edge cases
- Nothing patched: A and B are false; AND, OR and XOR are 0 V; NOT A is +10 V.
- Only A patched: OR and XOR follow A; AND stays low; NOT A is the inverse of A.
- The lowest release level is 0.25 V (THRESH at 0 %), so an unpatched or 0 V input always reads false.
- Moving THRESH while an input sits inside the hysteresis band does not change that input's logic value until the input leaves the band.
- Audio-rate inputs give audio-rate square waves with edges on whole samples (not band-limited).
- With SMOOTH above 0 the outputs take intermediate voltages; a receiving gate input sees the edge when the smoothed voltage crosses its own 2.0 V (rising) and 1.0 V (falling) levels, which delays rising edges less than falling edges.
- A and B changing in the same sample produce no glitch pulse on XOR: the outputs are computed from the updated values of both.

---

## FEVER · noise sample hold
Classic name: NOISE S&H · HP: 8 · Category: UTILITIES · Mock-up id: `ns`

**Purpose.** FEVER is a noise generator with a colour control from white to dark, combined with a sample and hold. The sample and hold captures the IN signal, or the module's own noise when IN is unpatched, on every clock; without a clock it runs from its own rate control. SLEW turns the steps into glides.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ns.col` | COLOUR | knob | 0 … 100 | 0 | K(`ns.col`) < 0.5: white noise. Otherwise the white noise passes a one-pole low-pass with corner fc = expT(u(`ns.col`), 20000 Hz, 20 Hz) (exponential taper; limited to 0.45 · fs) followed by a gain that restores the white-noise RMS level (design decision). At 100 the spectrum falls 6 dB/octave above 20 Hz. |
| `ns.rate` | RATE | knob | 0 … 100 | 40 | Internal sampling rate f = expT(u(`ns.rate`), 0.5 Hz, 200 Hz) (exponential taper; default 5.5 Hz). Used only while CLOCK is unpatched. |
| `ns.slew` | SLEW | knob | 0 … 100 | 0 | K(`ns.slew`) < 0.5: none. Otherwise a one-pole low-pass on the held value with τ = expT(u(`ns.slew`), 0.001 s, 1 s) (1 ms … 1 s, exponential taper). |
| `ns.level` | LEVEL | knob | 0 … 100 % | 80 | Linear noise amplitude lv = u(`ns.level`): the white noise spans ±5 V · lv. LEVEL scales the noise only; an external signal at IN is sampled at unity gain (design decision). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ns.in` IN | cv or audio | ±10 V | the NOISE output signal (normalled) | The value captured by the sample and hold. |
| `ns.clk` CLOCK | clock | 0 … +10 V | internal clock at the RATE frequency | Each rising edge captures a new value. While patched, RATE is ignored. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ns.noise` NOISE | audio (`a`) | ±5 V at COLOUR 0, up to ±10 V when coloured | Coloured noise, a new value every sample. |
| `ns.sh` S&H | cv (`m`) | ±10 V | The captured value, optionally slewed. |

### Algorithm
State: one xorshift32 generator (stream 0); colour filter state `nl` = 0; internal clock phase φ = 0; held value `h` = 0 V; slewed value `hs` = 0 V; Schmitt state of CLOCK.

1. White noise: w = rnd2().
2. Colour:
   - If K(`ns.col`) < 0.5: nc = w; `nl` = w.
   - Otherwise: fc = min(20000 · 0.001^u(`ns.col`), 0.45 · fs); a = 1 − exp(−2π · fc / fs); `nl` += a · (w − `nl`); nc = clamp(`nl` · sqrt((2 − a) / a), −2, +2). The factor sqrt((2 − a) / a) is the reciprocal of the RMS gain of the one-pole filter for white noise.
3. nz = 5 · u(`ns.level`) · nc. O(`ns.noise`) = nz.
4. Sample event ev:
   - If patched(`ns.clk`): ev = edge(`ns.clk`).
   - Otherwise: φ += 0.5 · 400^u(`ns.rate`) / fs; ev = (φ ≥ 1); if ev: φ −= 1.
5. If ev: `h` = V(`ns.in`) if patched(`ns.in`), else nz.
6. Slew: if K(`ns.slew`) < 0.5: `hs` = `h`. Otherwise: τ = 0.001 · 1000^u(`ns.slew`); `hs` += (1 − exp(−1 / (τ · fs))) · (`h` − `hs`).
7. O(`ns.sh`) = `hs`.

### Display
Blue. T1: "S&H". Trace: O(`ns.sh`), window 2.0 s, range −5 … +5 V.

### Edge cases
- Nothing patched: NOISE runs; S&H steps to a new random voltage at the RATE frequency. With LEVEL at 0 % both outputs are 0 V.
- IN patched, CLOCK unpatched: the input is sampled at the RATE frequency.
- The first value is captured on the first sample event; until then S&H is 0 V.
- Patching or unpatching CLOCK keeps the held value; the internal phase φ is not reset.
- A clock faster than fs / 2 cannot be detected (a rising edge needs at least one low and one high sample); the fastest capture rate is fs / 2.
- Dark noise (COLOUR near 100) has slow excursions up to ±10 V at LEVEL 100 %; the clamp of step 2 bounds them.
- Each instance has its own seed (S7), so two FEVER modules produce different noise.

---

## NERVE · clock divider
Classic name: CLOCK DIV · HP: 8 · Category: CLOCK & LOGIC · Mock-up id: `cd`

**Purpose.** NERVE derives slower and faster clocks from one incoming clock. Three outputs divide it (by 2, by 4 and by an adjustable N); one output multiplies it by an adjustable N by measuring the incoming period and placing evenly spaced pulses inside it. RESET realigns all dividers.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `cd.div` | DIV N | stepped knob | 2 … 16 | 3 | Division factor of the /N output: Nd = K(`cd.div`) (integer). |
| `cd.mul` | MULT N | stepped knob | 2 … 8 | 3 | Multiplication factor of the xN output: Nm = K(`cd.mul`) (integer). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `cd.clk` CLOCK | clock | 0 … +10 V | 0 V | Rising edges advance the divider counter and are timed for the multiplier. |
| `cd.rst` RESET | gate | 0 … +10 V | 0 V | Rising edge realigns the dividers so that the next clock edge starts every divided cycle (X3) and silences the multiplier until that clock edge. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `cd.d2` /2 | clock (`g`) | 0 or +10 V | High during 1 input period out of every 2. |
| `cd.d4` /4 | clock (`g`) | 0 or +10 V | High during 2 input periods out of every 4. |
| `cd.dn` /N | clock (`g`) | 0 or +10 V | High during floor(Nd / 2) input periods out of every Nd. |
| `cd.mn` xN | clock (`g`) | 0 or +10 V | Nm evenly spaced pulses of 50 % duty per input period. |

### Algorithm
State: step counter X3 (`pos` = −1, `sc` = 2^30) with L = 720720 (the least common multiple of 1 … 16, so the counter wraps without a glitch for every division); period meter X2 (`ct` = 0, `edges` = 0, `P` = 0); multiplier phase `pm` = 1 (in input periods; 1 means "finished"); Schmitt states of CLOCK and RESET. No random generator.

1. Edges: ck = edge(`cd.clk`); rs = edge(`cd.rst`).
2. Period meter (X2) with ck. Every clock edge is timed, including one that coincides with a reset.
3. Step counter (X3) with ck and rs.
4. Multiplier phase: if ck: `pm` = 0. Else if rs: `pm` = 1.
5. Dividers. D(d) = gate(`pos` ≥ 0 and (`pos` mod d) < floor(d / 2)).
   O(`cd.d2`) = D(2). O(`cd.d4`) = D(4). O(`cd.dn`) = D(K(`cd.div`)).
6. Multiplier, with Nm = K(`cd.mul`):
   - If `edges` < 2 or `P` < 2 · Nm (no measured period, or a sub-pulse would be shorter than 2 samples): O(`cd.mn`) = gate(H(`cd.clk`)) (the input clock is passed through).
   - Otherwise: O(`cd.mn`) = gate(`pm` < 1 and frac(`pm` · Nm) < 0.5). Then `pm` = min(`pm` + 1 / `P`, 1).

How the multiplier follows the clock: the Nm pulses of one input period are placed at multiples of P / Nm after the clock edge, using the period P measured between the two previous edges. Every clock edge restarts the pulse train (hard re-synchronisation). If the next edge is late, the output stays low after the Nm-th pulse until the edge arrives. If the next edge is early, the remaining pulses of the old train are dropped.

Duty cycles of the dividers: /2 and /4 are 50 %. /N is 50 % for even N and floor(N / 2) / N for odd N (N = 3: one period high, two low) (design decision: the dividers count whole input periods and never depend on the measured period).

### Display
Gold. T1: "/N". T2: "/<K(cd.div)> x<K(cd.mul)>" (the defaults show "/3 x3") (design decision; the mock-up shows only T1). Trace: O(`cd.dn`), window 4.0 s, range 0 … +10 V (0 V at the bottom).

### Edge cases
- No clock patched: all outputs are 0 V.
- Before the first clock edge and after a reset (until the next clock edge): the divider outputs are low.
- Every divided output goes high on the first clock edge after a reset, so all divisions start their cycles together.
- RESET and CLOCK in the same sample, or RESET up to 1 ms after a clock edge: that clock edge is the first of the new cycle (X3).
- The first input period after power-up has no measured period: xN passes the input clock through until the second clock edge.
- Clock period shorter than 2 · Nm samples: xN passes the input clock through.
- Changing DIV N while running takes effect on the next sample; the /N output can change level between clock edges. The counter is not reset.
- Changing MULT N while running takes effect on the next sample and can shorten or lengthen one pulse.
- A tempo change is followed with a delay of one input period, because P is the previous period.
- The input clock's pulse width has no effect; only rising edges are used.

---

## TYPING · quantizer
Classic name: QUANTIZER · HP: 8 · Category: UTILITIES · Mock-up id: `qz`

**Purpose.** TYPING moves a pitch voltage to the nearest note of a selected scale. It works continuously, or only at the moment of a trigger when TRIG is patched. A small hysteresis prevents flutter between two notes, and the CHANGE output fires a trigger whenever the output note changes.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `qz.root` | ROOT | stepped knob | 0 … 11 | 0 | Root note of the scale in semitones above C: rt = K(`qz.root`). The readout shows the note name: 0 C, 1 C#, 2 D, 3 D#, 4 E, 5 F, 6 F#, 7 G, 8 G#, 9 A, 10 A#, 11 B. |
| `qz.tr` | TRANSP | stepped knob | −12 … 12 st | 0 | Transposition in semitones added after quantisation: tr = K(`qz.tr`); the output shifts by tr / 12 V. The transposed note is not forced back into the scale (design decision). |
| `qz.scale` | SCALE | stepper | index 0 … 5: CHROMA, MAJOR, MINOR, PENTA, WHOLE, FIFTH | 1 (MAJOR) | Selects the semitone set T (Algorithm step 3). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `qz.in` IN | pitch | −5 … +5 V | 0 V | The voltage to quantise, 1 V/octave. Limited to ±10 V inside the module. |
| `qz.trig` TRIG | gate | 0 … +10 V | 0 V | While patched: IN is sampled on each rising edge and held between edges. While unpatched: IN is followed continuously. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `qz.chg` CHANGE | gate (`g`) | 0 or +10 V | 1 ms trigger each time the quantised note changes. |
| `qz.out` OUT | pitch (`p`) | −11 … +11 V | (quantised note + tr) / 12 V. |

### Algorithm
State: held input `xh` = 0 V; current note `qa` (integer, semitones relative to 0 V = C4), with flag `has` = false; trigger pulse generator (S2); Schmitt state of TRIG. No random generator.

1. Source: if patched(`qz.trig`): on edge(`qz.trig`): `xh` = V(`qz.in`); x = `xh`. Otherwise: x = V(`qz.in`); `xh` = x.
2. Semitones relative to the root: rt = K(`qz.root`); s = 12 · clamp(x, −10, +10) − rt.
3. Scale table T = TABLE[S(`qz.scale`)]:

   | Index | Name | T (semitones above the root) |
   |---|---|---|
   | 0 | CHROMA | 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 |
   | 1 | MAJOR | 0, 2, 4, 5, 7, 9, 11 |
   | 2 | MINOR | 0, 2, 3, 5, 7, 8, 10 (natural minor) |
   | 3 | PENTA | 0, 2, 4, 7, 9 (major pentatonic) |
   | 4 | WHOLE | 0, 2, 4, 6, 8, 10 |
   | 5 | FIFTH | 0, 7 |

4. Nearest note: o = floor(s / 12). The candidates are all values 12 · k + t with k in {o − 1, o, o + 1} and t in T. n = the candidate with the smallest |s − candidate|; on an exact tie, the lower candidate.
5. Hysteresis. Let cur = `qa` − rt (the current note relative to the root). The current note is valid when `has` is true and (cur mod 12) is in T.
   - If the current note is not valid: accept n.
   - Else if n ≠ cur and |s − cur| − |s − n| > 0.2: accept n. (The input has to pass the midpoint between the two notes by more than 0.1 semitone.)
   - Else: keep the current note.
6. Accepting n: new = n + rt. If `has` is true and new ≠ `qa`: fire the trigger pulse generator. `qa` = new; `has` = true. (The very first assignment after initialisation does not fire.)
7. O(`qz.out`) = (`qa` + K(`qz.tr`)) / 12.
8. O(`qz.chg`) = trigger pulse generator output.

Steps 2 to 7 run every sample in both modes, so ROOT, SCALE and TRANSP changes are heard at once, also between triggers.

### Display
Gold. T1: the selected scale name ("CHROMA", "MAJOR", "MINOR", "PENTA", "WHOLE" or "FIFTH"). Trace: O(`qz.out`), window 2.0 s, range −2 … +2 V.

### Edge cases
- Nothing patched: IN reads 0 V; OUT is the scale note nearest to C4 plus TRANSP.
- An input exactly halfway between two scale notes: the lower note is chosen when there is no valid current note; otherwise the current note is kept.
- A slow glide produces a staircase; each step happens 0.1 semitone after the midpoint, in both directions.
- ROOT or SCALE changed so that the current note is no longer in the scale: the note is re-quantised on the next sample and CHANGE fires if the note differs.
- TRANSP changes the output voltage but never fires CHANGE.
- TRIG patched but no trigger received yet: the held input is the last value followed before TRIG was patched (0 V after initialisation).
- Triggers faster than 1 kHz merge the 1 ms CHANGE pulses into one longer pulse.
- FIFTH contains only the root and the fifth; the largest quantisation error is 3.5 semitones.

---

## SHUNT · sequential switch
Classic name: SEQ SWITCH · HP: 16 · Category: CLOCK & LOGIC · Mock-up id: `sw`

**Purpose.** SHUNT is a clocked switch with two sections that share one step position. The 4-to-1 section sends one of four inputs to a common output; the 1-to-4 section sends a common input to one of four outputs. Each clock moves to the next step, or to a random other step when RANDOM is on.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `sw.steps` | STEPS | stepped knob | 2 … 4 | 4 | Number of steps in the cycle: n = K(`sw.steps`). Steps above n are never selected. |
| `sw.rnd` | RANDOM | toggle | OFF / ON | OFF | OFF: each clock selects the next step in order. ON: each clock selects one of the other n − 1 steps with equal probability; the same step is never chosen twice in a row (design decision). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `sw.clk` CLOCK | clock | 0 … +10 V | 0 V | Rising edge selects a new step. |
| `sw.rst` RESET | gate | 0 … +10 V | 0 V | Rising edge selects step 1 (X3). |
| `sw.in` IN | audio or cv | ±10 V | 0 V | Common input of the 1-to-4 section. |
| `sw.in1` IN 1 | audio or cv | ±10 V | 0 V | Input of the 4-to-1 section selected on step 1. |
| `sw.in2` IN 2 | audio or cv | ±10 V | 0 V | Selected on step 2. |
| `sw.in3` IN 3 | audio or cv | ±10 V | 0 V | Selected on step 3. |
| `sw.in4` IN 4 | audio or cv | ±10 V | 0 V | Selected on step 4. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `sw.out` OUT | audio (`a`) | ±12 V | The input IN 1 … IN 4 of the active step. |
| `sw.out1` OUT 1 | audio (`a`) | ±12 V | V(`sw.in`) while step 1 is active, else 0 V. |
| `sw.out2` OUT 2 | audio (`a`) | ±12 V | V(`sw.in`) while step 2 is active, else 0 V. |
| `sw.out3` OUT 3 | audio (`a`) | ±12 V | V(`sw.in`) while step 3 is active, else 0 V. |
| `sw.out4` OUT 4 | audio (`a`) | ±12 V | V(`sw.in`) while step 4 is active, else 0 V. |

### Algorithm
State: step counter X3 (`pos` = −1, `sc` = 2^30); one xorshift32 generator (stream 0); Schmitt states of CLOCK and RESET.

1. n = K(`sw.steps`). Edges: ck = edge(`sw.clk`); rs = edge(`sw.rst`).
2. Step counter (X3) with ck and rs, L = n, and this next() rule:
   - c = max(`pos`, 0) mod n.
   - If `pos` = −1: next = 0.
   - Else if S(`sw.rnd`) is OFF: next = (c + 1) mod n.
   - Else: next = (c + 1 + floor(rnd() · (n − 1))) mod n. (One random number is drawn per clock edge, only while RANDOM is ON.)
3. Active step: a = max(`pos`, 0) mod n (0-based; the panel numbers steps from 1).
4. 4-to-1 section: IN4 = [V(`sw.in1`), V(`sw.in2`), V(`sw.in3`), V(`sw.in4`)]. O(`sw.out`) = IN4[a].
5. 1-to-4 section: x = V(`sw.in`).
   O(`sw.out1`) = x if a = 0 else 0.
   O(`sw.out2`) = x if a = 1 else 0.
   O(`sw.out3`) = x if a = 2 else 0.
   O(`sw.out4`) = x if a = 3 else 0.

Switching is instantaneous: the new routing applies from the sample of the clock edge, with no cross-fade (design decision: control voltages and pitch must switch without a transition).

### Display
Red. T1: "4 > 1". T2: "STEP <a + 1>" (design decision; the mock-up shows only T1). Trace: O(`sw.out`), window 0.5 s, range −5 … +5 V. The toggle lamp shows S(`sw.rnd`).

### Edge cases
- No clock patched: step 1 stays active; OUT carries IN 1 and OUT 1 carries IN.
- After initialisation or a reset, step 1 is active at once, and the first clock edge keeps step 1 (the counter moves from "armed" to step 1). The second clock edge selects step 2.
- STEPS lowered below the active step: the active step becomes (`pos` mod n) on the next sample.
- STEPS = 2 with RANDOM ON: the two steps alternate, because a step is never repeated.
- An unpatched selected input gives 0 V at OUT.
- Switching audio produces a step in the waveform at each clock; patch a slew or envelope after the switch if the click is not wanted.
- Outputs of inactive steps are exactly 0 V; they do not hold the last value.
- A clock faster than fs / 2 cannot be detected.

---

## PACEMAKER · clocked modulation
Classic name: MOD HUB · HP: 16 · Category: ENVELOPES & LFOS · Mock-up id: `mh`

**Purpose.** PACEMAKER produces four low-frequency waveforms that are locked in phase to one clock. Each output has its own ratio to the clock (from one cycle per eight clocks to eight cycles per clock) and its own waveform. RESET restarts all cycles together, HOLD freezes the outputs, and the RATE input doubles or halves all four rates in synchrony.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `mh.r1` | RATIO 1 | stepped knob | 0 … 7 | 1 | Cycles per clock period of output 1: R1 = RAT[K(`mh.r1`)], RAT = [1/8, 1/4, 1/2, 1, 2, 3, 4, 8]. The readout shows "/8", "/4", "/2", "x1", "x2", "x3", "x4", "x8". |
| `mh.r2` | RATIO 2 | stepped knob | 0 … 7 | 2 | R2 = RAT[K(`mh.r2`)]. |
| `mh.r3` | RATIO 3 | stepped knob | 0 … 7 | 3 | R3 = RAT[K(`mh.r3`)]. |
| `mh.r4` | RATIO 4 | stepped knob | 0 … 7 | 5 | R4 = RAT[K(`mh.r4`)]. |
| `mh.s1` | SHAPE 1 | knob (trimmer) | 0 … 100 | 0 | Waveform of output 1: morph(q, u(`mh.s1`)) (X5): 0 sine, 33.3 triangle, 66.7 falling sawtooth, 100 square, linear cross-fade between neighbours. |
| `mh.s2` | SHAPE 2 | knob (trimmer) | 0 … 100 | 33 | morph(q, u(`mh.s2`)). |
| `mh.s3` | SHAPE 3 | knob (trimmer) | 0 … 100 | 66 | morph(q, u(`mh.s3`)). |
| `mh.s4` | SHAPE 4 | knob (trimmer) | 0 … 100 | 100 | morph(q, u(`mh.s4`)). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `mh.clk` CLOCK | clock | 0 … +10 V | internal clock: one period per quarter note of the transport tempo, 60 / bpm seconds (design decision) | Rising edges define the clock period and the phase reference. |
| `mh.rst` RESET | gate | 0 … +10 V | 0 V | Rising edge sets the phase of all four outputs to 0. |
| `mh.hold` HOLD | gate | 0 … +10 V | 0 V | While high, the four outputs keep their voltages. The phases keep running, so the outputs rejoin the clock position on release (design decision). |
| `mh.rate` RATE | cv | −5 … +5 V | 0 V | Multiplies all four ratios by a power of two: m = 2^k, k = round(V(`mh.rate`) / 2.5) limited to −2 … +2 (−5 V: ×1/4, −2.5 V: ×1/2, 0 V: ×1, +2.5 V: ×2, +5 V: ×4), with 0.05 · 2.5 V = 0.125 V of hysteresis (design decision: quantised so that the outputs stay synchronous with the clock). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `mh.o1` OUT 1 | cv (`m`) | −5 … +5 V | 5 V · morph(frac(M · R1 · m), u(`mh.s1`)). |
| `mh.o2` OUT 2 | cv (`m`) | −5 … +5 V | 5 V · morph(frac(M · R2 · m), u(`mh.s2`)). |
| `mh.o3` OUT 3 | cv (`m`) | −5 … +5 V | 5 V · morph(frac(M · R3 · m), u(`mh.s3`)). |
| `mh.o4` OUT 4 | cv (`m`) | −5 … +5 V | 5 V · morph(frac(M · R4 · m), u(`mh.s4`)). |

### Algorithm
State: clock count `n` = 0 (integer, 0 … 31); phase inside the clock period ψ = 0 (0 … 1); period meter X2 (`ct` = 0, `edges` = 0, `P` = round(0.5 · fs) as P0); reset guard `rg` = 0 (samples); rate exponent `k` = 0 (integer); output memories y1 = y2 = y3 = y4 = 0 V; Schmitt states of CLOCK, RESET and HOLD. No random generator. bpm is the smoothed TEMPO value of the transport (`rack-system.md` section 8); it is read whether or not the transport runs.

The master position is M = `n` + ψ, measured in clock periods. `n` counts modulo 32 because every product RAT · m is a multiple of 1/32, so every output phase is continuous when `n` wraps.

1. Rate exponent: e = clamp(V(`mh.rate`), −5, +5) / 2.5. If |e − `k`| > 0.55: `k` = round(e). m = 2^`k`.
2. Clock:
   - If patched(`mh.clk`): ck = edge(`mh.clk`). Period meter (X2) with ck. If ck and `rg` = 0: `n` = (`n` + 1) mod 32; ψ = 0. Otherwise: ψ = min(ψ + 1 / `P`, 1).
   - Otherwise: ψ += bpm / (60 · fs). If ψ ≥ 1: ψ −= 1; `n` = (`n` + 1) mod 32.
3. Reset: on edge(`mh.rst`): `n` = 0; ψ = 0; `rg` = N_trig. (A clock edge in the same sample or within the next 1 ms does not advance `n`: it is the clock of the reset.)
4. M = `n` + ψ.
5. Candidate outputs:
   c1 = 5 · morph(frac(M · RAT[K(`mh.r1`)] · m), u(`mh.s1`));
   c2 = 5 · morph(frac(M · RAT[K(`mh.r2`)] · m), u(`mh.s2`));
   c3 = 5 · morph(frac(M · RAT[K(`mh.r3`)] · m), u(`mh.s3`));
   c4 = 5 · morph(frac(M · RAT[K(`mh.r4`)] · m), u(`mh.s4`)).
6. Hold: if H(`mh.hold`) is false: y1 = c1; y2 = c2; y3 = c3; y4 = c4.
7. O(`mh.o1`) = y1. O(`mh.o2`) = y2. O(`mh.o3`) = y3. O(`mh.o4`) = y4.
8. If `rg` > 0: `rg` −= 1.

How the phase follows the clock: between clock edges ψ rises linearly at the rate of the last measured period P. Each clock edge sets ψ to 0 and adds 1 to `n`, so M is exactly an integer at every edge (hard phase lock, no drift). If an edge is late, ψ waits at 1, which is the same master position as the start of the next period, so the outputs pause without a jump. If an edge is early, M jumps forward to the next integer and the outputs step by the phase that was skipped.

### Display
Blue. T1: "x4 SYNC". Four traces stacked from top to bottom, one per output in the order OUT 1 … OUT 4, each drawn in its own band of 7 px height: O(`mh.o1`), O(`mh.o2`), O(`mh.o3`), O(`mh.o4`), window 4.0 s, range −5 … +5 V per band.

### Edge cases
- CLOCK unpatched: the module free-runs at the transport tempo (one period per quarter note). It is not phase-locked to the transport's ticks; RESET sets the phase.
- CLOCK patched but not yet running: P is the initial 0.5 s; ψ rises to 1 and waits, so each output completes R · m cycles of motion and stops until the first edge.
- The first clock period after patching uses the initial period of 0.5 s; from the second edge on the measured period is used.
- Clock stops: the outputs finish the current clock period and hold the value of the next period's start.
- Tempo change: the first period after the change is played at the old rate (the outputs pause at its end or step at the early edge); from then on the new rate is used.
- Ratio or RATE change while running: the output phase is recomputed from M on the next sample, so the output jumps to its position in the new cycle and stays aligned with the clock.
- RESET and HOLD together: the phases are reset but the outputs keep their held voltages until HOLD goes low.
- Sawtooth and square edges are single-sample steps (not band-limited). The highest output frequency is 32 cycles per clock period (x8 with RATE at +5 V).
- RATE voltages between two steps: the exponent changes only when the voltage is more than 0.55 steps (1.375 V) away from the current step, which prevents flutter at the boundary.

---

## DRIP · step sequencer
Classic name: 8 STEP · HP: 16 · Category: SEQUENCE & RANDOM · Mock-up id: `sq`

**Purpose.** DRIP is an eight-step sequencer. Each step has a pitch knob in semitones and a gate switch. A clock moves through the steps in order; the CV output carries the pitch of the active step and the GATE output repeats the clock pulse on steps whose gate switch is on.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `sq.p1` | STEP 1 | stepped knob | 0 … 24 st | 0 | Pitch of step 1: K(`sq.p1`) / 12 V (0 … +2 V in semitone steps; 0 st = 0 V = C4). |
| `sq.p2` | STEP 2 | stepped knob | 0 … 24 st | 12 | Pitch of step 2: K(`sq.p2`) / 12 V. |
| `sq.p3` | STEP 3 | stepped knob | 0 … 24 st | 7 | Pitch of step 3: K(`sq.p3`) / 12 V. |
| `sq.p4` | STEP 4 | stepped knob | 0 … 24 st | 3 | Pitch of step 4: K(`sq.p4`) / 12 V. |
| `sq.p5` | STEP 5 | stepped knob | 0 … 24 st | 0 | Pitch of step 5: K(`sq.p5`) / 12 V. |
| `sq.p6` | STEP 6 | stepped knob | 0 … 24 st | 10 | Pitch of step 6: K(`sq.p6`) / 12 V. |
| `sq.p7` | STEP 7 | stepped knob | 0 … 24 st | 7 | Pitch of step 7: K(`sq.p7`) / 12 V. |
| `sq.p8` | STEP 8 | stepped knob | 0 … 24 st | 5 | Pitch of step 8: K(`sq.p8`) / 12 V. |
| `sq.g0` | GATE 1 | toggle | OFF / ON | ON | ON: step 1 outputs a gate. OFF: step 1 is silent (a rest). |
| `sq.g1` | GATE 2 | toggle | OFF / ON | ON | Gate switch of step 2. |
| `sq.g2` | GATE 3 | toggle | OFF / ON | ON | Gate switch of step 3. |
| `sq.g3` | GATE 4 | toggle | OFF / ON | OFF | Gate switch of step 4. |
| `sq.g4` | GATE 5 | toggle | OFF / ON | ON | Gate switch of step 5. |
| `sq.g5` | GATE 6 | toggle | OFF / ON | ON | Gate switch of step 6. |
| `sq.g6` | GATE 7 | toggle | OFF / ON | OFF | Gate switch of step 7. |
| `sq.g7` | GATE 8 | toggle | OFF / ON | ON | Gate switch of step 8. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `sq.clk` CLOCK | clock | 0 … +10 V | 0 V | Rising edge moves to the next step. The high time of the clock sets the gate length. |
| `sq.rst` RESET | gate | 0 … +10 V | 0 V | Rising edge returns to step 1 (X3). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `sq.gate` GATE | gate (`g`) | 0 or +10 V | High while the clock input is high, a step has been started by a clock, and the active step's gate switch is ON. |
| `sq.cv` CV | pitch (`p`) | 0 … +2 V | Pitch of the active step. |

### Algorithm
State: step counter X3 (`pos` = −1, `sc` = 2^30) with L = 8; Schmitt states of CLOCK and RESET. No random generator, no filter.

1. Edges: ck = edge(`sq.clk`); rs = edge(`sq.rst`).
2. Step counter (X3) with ck and rs, L = 8, next(pos) = (pos + 1) mod 8.
3. Active step: a = max(`pos`, 0) (0 … 7).
4. Tables, read every sample:
   PIT = [K(`sq.p1`), K(`sq.p2`), K(`sq.p3`), K(`sq.p4`), K(`sq.p5`), K(`sq.p6`), K(`sq.p7`), K(`sq.p8`)];
   GAT = [S(`sq.g0`), S(`sq.g1`), S(`sq.g2`), S(`sq.g3`), S(`sq.g4`), S(`sq.g5`), S(`sq.g6`), S(`sq.g7`)].
5. O(`sq.cv`) = PIT[a] / 12. The CV changes on every step, also on steps whose gate switch is OFF (design decision).
6. O(`sq.gate`) = gate(`pos` ≥ 0 and GAT[a] is ON and H(`sq.clk`)).

The gate has the pulse width of the incoming clock: a 50 % clock gives gates of half a step, and two consecutive active steps give two separate gates.

### Display
Gold. T1: "8 STEPS". Graph: eight bars of equal width; bar i (0 … 7) has height 3 + 30 · PIT[i] / 24 pixels and is filled at 30 % opacity; the bars of steps whose gate switch is ON are outlined; the bar of the active step a is filled at 100 % opacity (design decision; the mock-up has no step marker). The eight toggle lamps show S(`sq.g0`) … S(`sq.g7`).

### Edge cases
- No clock patched: the sequencer rests on step 1; CV is the pitch of step 1; GATE is low.
- After initialisation or a reset: CV shows step 1 at once; GATE stays low until the next clock edge, which plays step 1.
- RESET together with a clock edge, or up to 1 ms after one: step 1 is played by that clock (X3).
- A pitch knob or gate switch changed on the active step is heard on the next sample.
- All gate switches OFF: GATE stays low; CV still steps.
- A clock that stays high (no falling edge) holds GATE high on an active step and never advances.
- The step count is fixed at eight. Shorter cycles are made by sending a divided clock or a logic pulse to RESET.
- A clock faster than fs / 2 cannot be detected.

---

## MEMBRANE · low pass gate
Classic name: LPG · HP: 8 · Category: AMPS & MIXERS · Mock-up id: `pg`

**Purpose.** MEMBRANE is an amplifier and a low-pass filter driven by one control signal, so a sound becomes quieter and duller together as the gate closes. The control signal passes a model of a light-dependent resistor cell (vactrol): it opens within a millisecond and closes slowly with a long tail, which turns a short trigger at STRIKE into a plucked, naturally decaying note.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `pg.level` | OPEN | knob | 0 … 100 | 70 | op = u(`pg.level`), linear, 0 = closed, 1 = fully open. With STRIKE unpatched: the resting openness, added to the CV. With STRIKE patched: the peak openness of each strike, and the resting openness is set by the CV alone (design decision). |
| `pg.decay` | DECAY | knob | 0 … 100 | 50 | Closing time base Td = expT(u(`pg.decay`), 0.010 s, 1.0 s) (10 ms … 1 s, exponential taper; default 100 ms). The closing time constant is Td · (1.5 − v), v = current openness. |
| `pg.mode` | COLOUR | knob | 0 … 100 | 60 | Blend col = u(`pg.mode`) between the amplifier output (0: level changes only, full bandwidth) and the low-pass filtered amplifier output (100: level and brightness change together), linear cross-fade. |
| `pg.cv` | CV AMT | knob (trimmer) | 0 … 100 % | 100 | Attenuator of the CV input: am = u(`pg.cv`), linear. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `pg.in` IN | audio | ±5 V | 0 V | Signal to be gated. |
| `pg.cv` CV | unipolar cv | 0 … +10 V | 0 V | cvn = am · V(`pg.cv`) / 10. STRIKE unpatched: target openness x = clamp(op + cvn, 0, 1). STRIKE patched: x = clamp(cvn, 0, 1) outside a strike pulse. |
| `pg.strike` STRIKE | gate | 0 … +10 V | 0 V | Rising edge starts a 2 ms strike pulse that drives the target openness to at least op. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `pg.out` OUT | audio (`a`) | ±12 V | (1 − col) · amplifier output + col · low-pass output. |

### Algorithm
State: openness `v` = 0 (0 … 1); strike counter `sk` = 0 (samples); one SVF (S5) with states ic1 = 0, ic2 = 0; Schmitt state of STRIKE. No random generator. No oversampling: the signal path is linear for a fixed `v`.

1. op = u(`pg.level`); cvn = u(`pg.cv`) · V(`pg.cv`) / 10.
2. Target openness x:
   - If patched(`pg.strike`): on edge(`pg.strike`): `sk` = ceil(0.002 · fs). x = clamp(cvn, 0, 1). If `sk` > 0: x = max(x, op); `sk` −= 1.
   - Otherwise: x = clamp(op + cvn, 0, 1).
3. Vactrol model (asymmetric one-pole with a level-dependent closing time):
   - If x > `v`: τ = 0.0005 s (opening).
   - Else: τ = Td · (1.5 − `v`), Td = 0.010 · 100^u(`pg.decay`) (closing: 0.5 · Td when fully open, 1.5 · Td near closed).
   - `v` += (1 − exp(−1 / (τ · fs))) · (x − `v`).
4. Amplifier: ga = `v`²; a = ga · V(`pg.in`).
5. Filter: fc = min(30 Hz · 600^`v`, 0.45 · fs) (30 Hz closed … 18 kHz open); lp = LOW output of SVF(fc, Q = 0.7071) with input a. The filter runs every sample, also when COLOUR is 0.
6. col = u(`pg.mode`). O(`pg.out`) = (1 − col) · a + col · lp.

A 2 ms strike pulse with the 0.5 ms opening time constant raises `v` to 98 % of op; after the pulse `v` falls back to the CV level with the closing time constant.

### Display
Red. T1: "GATE". Trace: O(`pg.out`), window 0.5 s, range −5 … +5 V.

### Edge cases
- Nothing patched to CV or STRIKE: the gate rests at OPEN (default 70 %: gain 0.49, cutoff 2.6 kHz in the low-pass path).
- STRIKE patched, CV unpatched: the gate is closed at rest and each trigger produces a pluck whose peak is set by OPEN and whose length is set by DECAY.
- STRIKE patched and CV patched: the CV sets the resting openness; strikes add peaks on top.
- A gate held high at STRIKE has the same effect as a trigger: only the rising edge is used.
- Strikes faster than the decay accumulate: the openness starts each pulse from its current value.
- OPEN at 0 with STRIKE patched: strikes have no effect.
- `v` = 0 gives exact silence (ga = 0). The filter state is kept, so reopening does not click.
- Negative CV closes the gate; the target is clamped at 0. CV above +10 V is clamped at fully open.
- The filter cutoff moves at audio rate when the CV is an audio signal; the TPT filter stays stable for any modulation.

---

## IRON · ring modulator
Classic name: RING MOD · HP: 4 · Category: UTILITIES · Mock-up id: `rm`

**Purpose.** IRON multiplies two signals. The output contains the sum and difference frequencies of the inputs and neither input alone, which gives bell-like and metallic tones from simple waveforms. DRIVE bends the product through a saturating curve; with nothing patched to Y the module is a saturator for X.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `rm.drive` | DRIVE | knob | 0 … 100 | 20 | Saturation factor k = expT(u(`rm.drive`), 0.1, 4.0) (exponential taper; default 0.209). Wet signal = 5 V · tanh(k · p) / tanh(k), p = normalised product. The curve is peak-normalised: a full-scale product gives ±5 V at every DRIVE setting; at DRIVE 0 the deviation from a straight line is below 0.3 %. |
| `rm.mix` | MIX | knob | 0 … 100 % | 100 | Linear dry/wet cross-fade mx = u(`rm.mix`): 0 % = X unchanged, 100 % = ring-modulated signal only. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `rm.x` X | audio | ±5 V | 0 V | First factor and dry signal. |
| `rm.y` Y | audio or cv | ±5 V | +5 V (normalled) (design decision) | Second factor. With the normalled +5 V the product equals X. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `rm.out` OUT | audio (`a`) | ±12 V | (1 − mx) · X + mx · wet. |

### Algorithm
IRON has no state, no filter, no random generator. Four-quadrant multiplication: both inputs are used with their sign. No oversampling (design decision): the product of two signals contains frequencies up to the sum of their highest frequencies, and components above fs / 2 alias.

1. x = V(`rm.x`). y = V(`rm.y`) (+5 V when unpatched).
2. Normalised product: p = (x / 5) · (y / 5). Two ±5 V signals give p in −1 … +1.
3. Saturation: k = 0.1 · 40^u(`rm.drive`). wet = 5 · tanh(k · p) / tanh(k).
4. O(`rm.out`) = (1 − u(`rm.mix`)) · x + u(`rm.mix`) · wet.

Level scaling: two full-scale sine waves of 5 V amplitude give a product of 5 V peak (2.5 V peak for each of the sum and difference components).

### Display
None. The panel has no display and no lamps.

### Edge cases
- Nothing patched: X is 0 V, so the output is 0 V.
- Only X patched: Y reads +5 V; the output is X through the DRIVE curve (a soft saturator, unity gain for small signals at DRIVE 0).
- Only Y patched: the product is 0; the output is 0 V.
- Y is a slow CV: the module is a linear amplifier that inverts X for negative Y (amplitude modulation without a carrier offset).
- X and Y carry the same signal: the output is the squared signal, which has a DC offset and twice the frequency.
- Inputs above ±5 V give |p| above 1; the saturator limits the wet signal to ±5 V / tanh(k) (±50 V mathematically at DRIVE 0, so the ±12 V output limit applies; ±5.003 V at DRIVE 100).
- DC at either input passes: the module is DC-coupled.

---

## STETHO · envelope follower
Classic name: ENV FOLLOW · HP: 8 · Category: ENVELOPES & LFOS · Mock-up id: `ef`

**Purpose.** STETHO measures the loudness of an audio signal and outputs it as a control voltage, as an inverted control voltage for ducking, and as a gate that is high while the level is above a threshold. Separate rise and fall times set how quickly the voltage follows attacks and decays.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ef.gain` | GAIN | knob | 0 … 100 | 50 | Input gain in decibels: gdB = −12 dB + 36 dB · u(`ef.gain`) (−12 … +24 dB, linear in dB; default +6 dB, at which a 5 V peak gives a 10 V envelope). g = lin(gdB). |
| `ef.th` | THRESH | knob | 0 … 100 % | 30 | Gate threshold Vth = max(10 V · u(`ef.th`), 0.05 V) (linear; default 3.0 V). The gate turns off below 0.7 · Vth (3 dB of hysteresis). |
| `ef.rise` | RISE | knob | 0 … 100 | 10 | Rise time constant τr = expT(u(`ef.rise`), 0.0005 s, 0.2 s) (0.5 ms … 200 ms, exponential taper; default 0.91 ms). |
| `ef.fall` | FALL | knob | 0 … 100 | 50 | Fall time constant τf = expT(u(`ef.fall`), 0.005 s, 2.0 s) (5 ms … 2 s, exponential taper; default 100 ms). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ef.in` IN | audio | ±5 V | 0 V | The signal whose level is measured. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ef.inv` INV | cv (`m`) | −10 … 0 V | −1 × ENV (the same convention as the INV output of OXYGEN). |
| `ef.gate` GATE | gate (`g`) | 0 or +10 V | High while the envelope is above the threshold. |
| `ef.env` ENV | cv (`m`) | 0 … +10 V | The followed level. |

### Algorithm
State: envelope `e` = 0 V; gate state `gt` = false. No random generator. The detector is a full-wave peak detector with separate one-pole rise and fall.

1. Rectifier: r = min(lin(−12 + 36 · u(`ef.gain`)) · |V(`ef.in`)|, 10).
2. Coefficients: ar = 1 − exp(−1 / (τr · fs)), τr = 0.0005 · 400^u(`ef.rise`); af = 1 − exp(−1 / (τf · fs)), τf = 0.005 · 400^u(`ef.fall`).
3. Follower: if r > `e`: `e` += ar · (r − `e`); else: `e` += af · (r − `e`).
4. Gate: Vth = max(10 · u(`ef.th`), 0.05). If `e` > Vth: `gt` = true; else if `e` < 0.7 · Vth: `gt` = false.
5. O(`ef.env`) = `e`. O(`ef.inv`) = −`e`. O(`ef.gate`) = gate(`gt`).

### Display
Gold. T1: "ENV". Trace: O(`ef.env`), window 2.0 s, range 0 … +10 V (0 V at the bottom).

### Edge cases
- Nothing patched: ENV and INV are 0 V; GATE is low.
- A steady sine wave gives an envelope with ripple at twice its frequency; the ripple shrinks as FALL is raised. With FALL at its minimum and a 50 Hz input the ripple is large enough to toggle the gate; raise FALL or THRESH.
- The envelope is limited to +10 V by the clamp in step 1; raising GAIN beyond that point flattens the top.
- THRESH at 0 %: the threshold is 0.05 V, so the gate is high for any audible input and low in silence.
- DC at the input is measured as a level (the module is DC-coupled): a +5 V constant gives 10 V at GAIN 50.
- RISE longer than the sound's attack lowers the peak the envelope reaches.

---

## TRANSFUSE · stereo mixer
Classic name: MIXER 4 · HP: 16 · Category: AMPS & MIXERS · Mock-up id: `mx`

**Purpose.** TRANSFUSE mixes four mono inputs to a stereo pair. Each channel has a level knob and a pan trimmer with an equal-power law, so a sound keeps its loudness as it moves across the stereo field. One MUTE switch silences both outputs without a click.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `mx.l1` | LEVEL 1 | knob | 0 … 100 % | 80 | Linear channel gain G1 = 1.25 · u(`mx.l1`) (0 … 1.25; 80 % = unity; 100 % = +1.94 dB) (design decision: the same law as BODY and CHAMBERS). |
| `mx.l2` | LEVEL 2 | knob | 0 … 100 % | 80 | G2 = 1.25 · u(`mx.l2`). |
| `mx.l3` | LEVEL 3 | knob | 0 … 100 % | 0 | G3 = 1.25 · u(`mx.l3`). |
| `mx.l4` | LEVEL 4 | knob | 0 … 100 % | 0 | G4 = 1.25 · u(`mx.l4`). |
| `mx.p1` | PAN 1 | knob (trimmer) | −50 … 50 | −20 | Pan position x1 = u(`mx.p1`) = (K + 50) / 100 (0 = left, 0.5 = centre, 1 = right). Left gain epL(x1), right gain epR(x1) (X4). |
| `mx.p2` | PAN 2 | knob (trimmer) | −50 … 50 | 20 | x2 = u(`mx.p2`); gains epL(x2), epR(x2). |
| `mx.p3` | PAN 3 | knob (trimmer) | −50 … 50 | 0 | x3 = u(`mx.p3`); gains epL(x3), epR(x3). |
| `mx.p4` | PAN 4 | knob (trimmer) | −50 … 50 | 0 | x4 = u(`mx.p4`); gains epL(x4), epR(x4). |
| `mx.mute` | MUTE | toggle | OFF / ON | OFF | ON: both outputs fade to 0 V. OFF: both outputs fade to full level. The fade is a 5 ms one-pole (design decision). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `mx.in1` IN 1 | audio | ±5 V | 0 V | Channel 1: added to the left sum at G1 · epL(x1) and to the right sum at G1 · epR(x1). |
| `mx.in2` IN 2 | audio | ±5 V | 0 V | Channel 2, with G2 and x2. |
| `mx.in3` IN 3 | audio | ±5 V | 0 V | Channel 3, with G3 and x3. |
| `mx.in4` IN 4 | audio | ±5 V | 0 V | Channel 4, with G4 and x4. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `mx.outl` OUT L | audio (`a`) | ±12 V | Left sum times the mute gain. |
| `mx.outr` OUT R | audio (`a`) | ±12 V | Right sum times the mute gain. |

### Algorithm
State: mute gain `gm` = 1 (0 if the module is created with MUTE ON). No filter in the signal path, no random generator. The module is DC-coupled.

1. Channel signals:
   c1 = 1.25 · u(`mx.l1`) · V(`mx.in1`);
   c2 = 1.25 · u(`mx.l2`) · V(`mx.in2`);
   c3 = 1.25 · u(`mx.l3`) · V(`mx.in3`);
   c4 = 1.25 · u(`mx.l4`) · V(`mx.in4`).
2. Pan positions: x1 = u(`mx.p1`); x2 = u(`mx.p2`); x3 = u(`mx.p3`); x4 = u(`mx.p4`).
3. Sums:
   L = c1 · cos(π · x1 / 2) + c2 · cos(π · x2 / 2) + c3 · cos(π · x3 / 2) + c4 · cos(π · x4 / 2);
   R = c1 · sin(π · x1 / 2) + c2 · sin(π · x2 / 2) + c3 · sin(π · x3 / 2) + c4 · sin(π · x4 / 2).
4. Mute: target = 0 if S(`mx.mute`) is ON, else 1. `gm` += (1 − exp(−1 / (0.005 · fs))) · (target − `gm`).
5. O(`mx.outl`) = `gm` · L. O(`mx.outr`) = `gm` · R.

Pan law: a centred channel is 3.01 dB lower in each output than the same channel panned fully to one side; the summed power of L and R is the same at every pan position.

### Display
Red. T1: "LEFT". Trace: O(`mx.outl`), window 0.1 s, range −5 … +5 V. The toggle lamp shows S(`mx.mute`).

### Edge cases
- Nothing patched: both outputs are 0 V.
- Only OUT L patched: it carries the left sum only; channels panned right are quieter or absent. For a mono mix set every PAN to 0 and use either output (each then carries every channel at −3 dB).
- PAN at −50: the channel is in OUT L only (right gain exactly 0). PAN at +50: OUT R only.
- Four full-level, same-side inputs sum to 25 V before the limit; the outputs are hard-limited at ±12 V.
- MUTE ON: the outputs reach −60 dB after 35 ms. Displays that read the outputs show the muted signal.
- The module has no CV inputs; levels are automated by placing CHAMBERS before it.

---

## SEPTUM · crossfader panner
Classic name: XFADE · HP: 8 · Category: AMPS & MIXERS · Mock-up id: `xf`

**Purpose.** SEPTUM does two jobs with one control. The MIX output cross-fades between inputs A and B; the PAN L and PAN R outputs place one input between left and right. Both use an equal-power law, and the position is set by the FADE knob plus an attenuated CV.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `xf.fade` | FADE | knob | 0 … 100 % | 50 | Position x = clamp(u(`xf.fade`) + am · V(`xf.cv`) / 10, 0, 1). 0 % = A only / hard left; 100 % = B only / hard right. |
| `xf.cv` | CV AMT | knob (trimmer) | 0 … 100 % | 0 | Attenuator of the CV input: am = u(`xf.cv`), linear. At 100 % a ±5 V CV sweeps the full range from the centre. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `xf.cv` CV | cv | −5 … +5 V | 0 V | Adds am · V(`xf.cv`) / 10 to the position. |
| `xf.ina` IN A | audio | ±5 V | 0 V | Cross-fade source A, heard at position 0. Pan source when patched. |
| `xf.inb` IN B | audio | ±5 V | 0 V | Cross-fade source B, heard at position 1. Pan source when IN A is unpatched. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `xf.out` MIX | audio (`a`) | ±12 V | epL(x) · A + epR(x) · B. |
| `xf.panl` PAN L | audio (`a`) | ±12 V | epL(x) · s, s = pan source. |
| `xf.panr` PAN R | audio (`a`) | ±12 V | epR(x) · s. |

### Algorithm
SEPTUM has no state, no filter, no random generator. It is DC-coupled.

1. Position: x = clamp(u(`xf.fade`) + u(`xf.cv`) · V(`xf.cv`) / 10, 0, 1).
2. Gains: gl = cos(π · x / 2); gr = sin(π · x / 2).
3. A = V(`xf.ina`); B = V(`xf.inb`).
4. O(`xf.out`) = gl · A + gr · B.
5. Pan source: s = A if patched(`xf.ina`), else B (design decision).
6. O(`xf.panl`) = gl · s. O(`xf.panr`) = gr · s.

### Display
Red. T1: "A / B". Trace: O(`xf.out`), window 0.1 s, range −5 … +5 V.

### Edge cases
- Nothing patched: all outputs are 0 V.
- Only IN A patched: MIX fades A out as FADE rises (a manual or CV-controlled fade-out); PAN L and PAN R pan A.
- Only IN B patched: MIX fades B in as FADE rises; PAN L and PAN R pan B.
- Both patched: the pan outputs carry A only.
- At the centre each source is at 0.7071. Two uncorrelated sources keep constant power through the fade; two identical sources are 3 dB louder at the centre than at the ends.
- CV AMT at 0 %: the CV input has no effect.
- An audio-rate CV modulates both gains at audio rate (amplitude modulation between A and B).
- The position is clamped: CV beyond the ends does not invert or overshoot.

---

## DOSE · adder octave
Classic name: ADDER · HP: 4 · Category: UTILITIES · Mock-up id: `ad`

**Purpose.** DOSE adds two pitch voltages exactly and shifts the sum by whole octaves and by a fine amount in cents. It is used to transpose a sequence with a keyboard, to add vibrato or a second sequence to a pitch, and to place oscillators in different octaves from one pitch source.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ad.fine` | FINE | knob (trimmer) | −50 … 50 ct | 0 | Fine offset K(`ad.fine`) / 1200 V (1 cent = 1/1200 V; −41.7 … +41.7 mV, linear). |
| `ad.oct` | OCT | stepper | index 0 … 4: −2, −1, 0, +1, +2 | 2 (0) | Octave offset (S(`ad.oct`) − 2) V: −2, −1, 0, +1 or +2 V. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ad.ina` IN A | pitch | −5 … +5 V | 0 V | Added at unity gain. |
| `ad.inb` IN B | pitch | −5 … +5 V | 0 V | Added at unity gain. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ad.out` OUT | pitch (`p`) | ±12 V | V(`ad.ina`) + V(`ad.inb`) + octave offset + fine offset. |

### Algorithm
DOSE has no state (other than the FINE smoother), no filter, no random generator. All arithmetic is 64-bit; both gains are exactly 1.

1. off = (S(`ad.oct`) − 2) + K(`ad.fine`) / 1200.
2. O(`ad.out`) = V(`ad.ina`) + V(`ad.inb`) + off.

### Display
None. The panel has no display and no lamps. The OCT stepper shows its current option as text.

### Edge cases
- Nothing patched: the output is a constant voltage of −2.042 … +2.042 V set by OCT and FINE (a transposition source).
- OCT changes take effect on the next sample as a step of exactly 1 V per octave. FINE changes are smoothed over 5 ms.
- The stepper wraps: "+" on +2 selects −2, which is a 4 V step.
- The module adds any signals, not only pitch: it is a unity-gain two-input mixer for control voltages and audio.
- Sums beyond ±12 V are hard-limited.

---

## PLASMA · wavefolder
Classic name: FOLDER · HP: 8 · Category: EFFECTS · Mock-up id: `wf`

**Purpose.** PLASMA adds harmonics by folding the waveform back each time it passes a limit, in place of clipping it. FOLD sets the gain into a sine-shaped folding curve and therefore the number of folds; SYMM shifts the signal on the curve, which adds even harmonics. The folding runs at four times the sample rate to reduce aliasing.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `wf.fold` | FOLD | knob | 0 … 100 | 40 | Fold amount fo = clamp(u(`wf.fold`) + am · V(`wf.fold`) / 10, 0, 1). Input gain into the folder g = 1 + 7 · fo (1 … 8, linear). A ±5 V input is folded floor((g − 1) / 2) + 1 times per half-wave for g > 1 and not at all at g = 1. |
| `wf.sym` | SYMM | knob | −100 … 100 | 0 | Symmetry sy = clamp(K(`wf.sym`) / 100 + V(`wf.sym`) / 5, −1, +1): a phase offset of sy · π / 2 on the folding curve. 0 = odd-symmetric curve (odd harmonics); ±100 = even-symmetric curve (even harmonics). |
| `wf.level` | LEVEL | knob | 0 … 100 % | 80 | Linear output gain 1.25 · u(`wf.level`): the folder's ±1 output becomes ±5 V at 80 % and ±6.25 V at 100 %. |
| `wf.cv` | CV AMT | knob (trimmer) | 0 … 100 % | 0 | Attenuator of the FOLD input: am = u(`wf.cv`), linear. It does not affect the SYMM input (design decision). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `wf.in` IN | audio | ±5 V | 0 V | Signal to be folded; normalised as V(`wf.in`) / 5. |
| `wf.fold` FOLD | cv | −5 … +10 V | 0 V | Added to FOLD after the CV AMT attenuator: am · V(`wf.fold`) / 10. |
| `wf.sym` SYMM | cv | −5 … +5 V | 0 V | Added to SYMM at a fixed scale: V(`wf.sym`) / 5 (±5 V sweeps the full range from the centre). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `wf.out` OUT | audio (`a`) | ±6.25 V | Folded signal, DC-blocked, times the output gain. |

### Algorithm
State: 4× oversampler X6 (upsampler history of 16 samples and decimator history of 63 subsamples, all 0); DC-blocker state (the LP1 inside HP1, S5) = 0. No random generator. Anti-aliasing method: 4× oversampling with the 63-tap FIR of X6 before and after the folding curve. Latency: 15.5 samples.

Transfer function of the folder for a normalised input s: F(s) = sin((π / 2) · (g · s + sy)).

1. Controls, once per sample: fo = clamp(u(`wf.fold`) + u(`wf.cv`) · V(`wf.fold`) / 10, 0, 1); g = 1 + 7 · fo; sy = clamp(K(`wf.sym`) / 100 + V(`wf.sym`) / 5, −1, +1).
2. Normalise: xn = V(`wf.in`) / 5.
3. Upsample xn with X6 to four subsamples s_0 … s_3.
4. Fold each subsample: f_k = sin((π / 2) · (g · s_k + sy)), k = 0 … 3. g and sy are constant during the four subsamples.
5. Decimate f_0 … f_3 with X6 to one sample y.
6. DC blocker: yd = HP1(10 Hz) applied to y (removes the offset that SYMM produces).
7. O(`wf.out`) = 5 · 1.25 · u(`wf.level`) · yd.

### Display
Red. T1: "FOLD". Trace: O(`wf.out`), window 0.02 s, range −5 … +5 V.

### Edge cases
- Nothing patched: the folder input is 0; F(0) = sin(sy · π / 2) is a constant, which the DC blocker removes; the output settles to 0 V. On the first sample after a reset the decimator memory and the DC blocker state are set to sin(sy · π / 2), so mounting the module or loading a patch with SYMM off centre is silent. Moving SYMM produces a short thump that decays with the 16 ms time constant of the DC blocker.
- FOLD at 0 with a ±5 V input: no folding; the curve is a quarter sine (soft shaping, a 5 V sine keeps its peak and gains a small third harmonic).
- Inputs above ±5 V fold more times than the count given in the Controls table; there is no input clamp.
- A quiet input is folded less: the number of folds depends on input level times g, so the timbre follows the dynamics of the input.
- The folder's output never exceeds ±1 before LEVEL, so OUT cannot exceed ±6.25 V plus the DC-blocker transient.
- FOLD CV with CV AMT at 0 % has no effect. Audio-rate FOLD or SYMM modulation is applied once per sample (not per subsample).
- Folding of signals with strong content above 5 kHz at FOLD 100 still produces components above 2 · fs, which alias; this is inaudible for the usual oscillator sources.

---

## SCALPEL · bit crusher
Classic name: CRUSH · HP: 8 · Category: EFFECTS · Mock-up id: `cr`

**Purpose.** SCALPEL degrades a signal in two independent ways: it reduces the number of amplitude steps (bit depth) and it lowers the sampling rate with a sample and hold. Neither stage is filtered, so the quantisation noise and the aliasing are part of the sound. JITTER makes the reduced sampling clock irregular.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `cr.bits` | BITS | knob | 1 … 16 | 4 | Bit depth b = 1 + 15 · clamp(u(`cr.bits`) + V(`cr.bits`) / 10, 0, 1) (1 … 16, continuous: fractional values are used as they are). Quantiser step = 5 V / 2^(b − 1). |
| `cr.rate` | RATE | knob | 0 … 100 | 40 | Rate reduction r = clamp(u(`cr.rate`) + V(`cr.rate`) / 10, 0, 1). Sampling frequency fr = min(fs, 48000 Hz · 480^(−r)) (48 kHz at 0 … 100 Hz at 100, exponential taper; default 4.06 kHz); for r ≤ 0.001: fr = fs (no reduction). Higher values crush more (design decision). |
| `cr.jit` | JITTER | knob | 0 … 100 | 0 | Timing randomness ju = u(`cr.jit`): each sampling interval is 1 + 0.9 · ju · rnd2() nominal intervals (uniform, 0.1 … 1.9 at 100). |
| `cr.mix` | MIX | knob | 0 … 100 % | 100 | Linear dry/wet cross-fade mx = u(`cr.mix`). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `cr.in` IN | audio | ±5 V | 0 V | Signal to be crushed. |
| `cr.rate` RATE | cv | −5 … +10 V | 0 V | Added to RATE: V(`cr.rate`) / 10. |
| `cr.bits` BITS | cv | −5 … +10 V | 0 V | Added to BITS: V(`cr.bits`) / 10 of the full range (10 V = 15 bits). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `cr.out` OUT | audio (`a`) | ±12 V | (1 − mx) · input + mx · crushed signal. |

### Algorithm
State: sampling phase φ = 0; current interval `thr` = 1; held value `hq` = 0 (normalised); one xorshift32 generator (stream 0). No filter, no interpolation (zero-order hold), no anti-aliasing (design decision: aliasing is the purpose of the effect).

1. Controls: b = 1 + 15 · clamp(u(`cr.bits`) + V(`cr.bits`) / 10, 0, 1); r = clamp(u(`cr.rate`) + V(`cr.rate`) / 10, 0, 1); fr = fs if r ≤ 0.001, else min(fs, 48000 · 480^(−r)).
2. Sampling clock: φ += fr / fs.
3. If φ ≥ `thr`:
   1. φ = min(φ − `thr`, 1).
   2. `thr` = 1 + 0.9 · u(`cr.jit`) · rnd2(). (One random number is drawn per sampling event, also at JITTER 0.)
   3. Quantise: Q = 2^(b − 1); `hq` = round(V(`cr.in`) / 5 · Q) / Q. (Mid-tread quantiser: 0 V stays exactly 0 V; round() rounds halves away from zero.)
4. O(`cr.out`) = (1 − u(`cr.mix`)) · V(`cr.in`) + u(`cr.mix`) · 5 · `hq`.

At fr = fs and JITTER 0 a sampling event happens on every sample, so only the bit-depth stage acts.

### Display
Red. T1: "<round(K(cr.bits))> BIT" (the default shows "4 BIT"; CV is not included). Trace: O(`cr.out`), window 0.02 s, range −5 … +5 V.

### Edge cases
- Nothing patched: the output is 0 V (the quantiser maps 0 to 0).
- BITS at 1: Q = 1; the output takes the three values −5 V, 0 V and +5 V; inputs below ±2.5 V give silence.
- BITS at 16 and RATE at 0: the step is 0.15 mV; the effect is inaudible.
- Host sample rates below 48 kHz: fr is limited to fs, so the lowest part of the RATE range has no effect (up to RATE 1.4 at 44.1 kHz).
- Host sample rates above 48 kHz: every RATE setting above 0.1 samples at 48 kHz or lower, so the first step of the knob is audible as a rate reduction; RATE 0 bypasses the stage.
- JITTER at 100 with a low rate produces intervals between 0.1 and 1.9 nominal periods; the average rate stays fr.
- Inputs above ±5 V are quantised on the same grid (no clamp), so the output can exceed ±5 V up to the ±12 V limit.
- MIX at 50 %: the dry and crushed signals are in phase (the effect has no latency), so the mix is a partial reduction of the error signal.

---

## TOURNIQUET · compressor
Classic name: COMP · HP: 12 · Category: EFFECTS · Mock-up id: `co`

**Purpose.** TOURNIQUET reduces the level of a signal when it exceeds a threshold. The level can be measured on the signal itself or on a separate sidechain input, which allows ducking of one sound by another. The amount of gain reduction is available as a control voltage.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `co.th` | THRESH | knob | 0 … 100 | 50 | Threshold T = −40 dB · u(`co.th`) relative to 5 V peak (0 dB at 0 … −40 dB at 100, linear in dB; default −20 dB = 0.5 V peak). Turning the knob up lowers the threshold and compresses more (design decision: the direction of the mock-up). |
| `co.ratio` | RATIO | knob | 1 … 20 :1 | 4 | Compression ratio R = K(`co.ratio`) (linear; 1 = no compression). |
| `co.atk` | ATTACK | knob | 0 … 100 | 20 | Attack time constant τa = expT(u(`co.atk`), 0.0005 s, 0.2 s) (0.5 ms … 200 ms, exponential taper; default 1.66 ms). |
| `co.rel` | RELEASE | knob | 0 … 100 | 40 | Release time constant τrl = expT(u(`co.rel`), 0.020 s, 2.0 s) (20 ms … 2 s, exponential taper; default 126 ms). |
| `co.mk` | MAKEUP | knob | 0 … 100 | 30 | Make-up gain Mk = 24 dB · u(`co.mk`) (0 … +24 dB, linear in dB; default +7.2 dB), applied to the compressed signal only. |
| `co.mix` | MIX | knob | 0 … 100 % | 100 | Linear dry/wet cross-fade mx = u(`co.mix`) (parallel compression below 100 %). |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `co.in` IN | audio | ±5 V | 0 V | Signal to be compressed. |
| `co.side` SIDE | audio | ±5 V | V(`co.in`) (normalled to IN) | Signal whose level controls the gain reduction. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `co.gr` GR | cv (`m`) | 0 … +10 V | Gain reduction: 0.25 V per dB of reduction (10 V = 40 dB). 0 V when the compressor is idle (design decision). |
| `co.out` OUT | audio (`a`) | ±12 V | (1 − mx) · input + mx · input · gain. |

### Algorithm
State: smoothed gain reduction `gs` = 0 dB (≤ 0). No random generator, no look-ahead, no oversampling. Structure: feed-forward; peak detector on the instantaneous absolute value; gain computer in decibels with a soft knee; attack and release smoothing applied to the gain in decibels.

Constants: reference level 0 dB = 5 V; knee width W = 6 dB; level floor −120 dB.

1. Detector signal: sd = V(`co.side`) if patched(`co.side`), else V(`co.in`).
2. Level in dB: Lv = 20 · log10(max(|sd| / 5, 1e−6)).
3. Gain computer: T = −40 · u(`co.th`); R = K(`co.ratio`); d = Lv − T.
   - If 2 · d < −W: yG = Lv.
   - Else if 2 · |d| ≤ W: yG = Lv + (1 / R − 1) · (d + W / 2)² / (2 · W).
   - Else: yG = T + d / R.
   gc = yG − Lv (the wanted gain in dB, ≤ 0).
4. Ballistics: aa = 1 − exp(−1 / (τa · fs)), τa = 0.0005 · 400^u(`co.atk`); ar = 1 − exp(−1 / (τrl · fs)), τrl = 0.020 · 100^u(`co.rel`).
   If gc < `gs` (more reduction wanted): `gs` += aa · (gc − `gs`); else: `gs` += ar · (gc − `gs`).
5. Gain: gl = lin(`gs` + 24 · u(`co.mk`)).
6. O(`co.out`) = (1 − u(`co.mix`)) · V(`co.in`) + u(`co.mix`) · V(`co.in`) · gl.
7. O(`co.gr`) = clamp(−0.25 · `gs`, 0, 10).

### Display
Gold. T1: "<K(co.ratio)>:1" with the knob value as an integer (the default shows "4:1"). Trace: O(`co.out`), window 0.5 s, range −5 … +5 V.

### Edge cases
- Nothing patched: the outputs are 0 V.
- SIDE unpatched: the compressor measures its own input.
- SIDE patched, IN unpatched: OUT is 0 V; GR still shows the reduction caused by the sidechain signal, so the module works as an inverted envelope source for ducking with an external amplifier.
- RATIO at 1: gc = 0 for every level; the module is a make-up gain stage.
- THRESH at 0: the threshold is 5 V peak; reduction starts at the lower edge of the knee, 3 dB below it (3.54 V).
- The detector follows the waveform, not its envelope: with ATTACK and RELEASE both at minimum and a low-frequency input, the gain changes inside each cycle and distorts the waveform. Raise RELEASE to remove this.
- The largest possible reduction is 45.2 dB (a 12 V detector signal, THRESH 100, RATIO 20); GR is clamped at 10 V (40 dB).
- MAKEUP raises the output by up to 24 dB; loud inputs with little reduction reach the ±12 V limit.
- The dry and wet paths have no latency, so MIX below 100 % causes no comb filtering.

---

## LYMPH · stereo chorus
Classic name: CHORUS · HP: 8 · Category: EFFECTS · Mock-up id: `ch`

**Purpose.** LYMPH thickens a mono signal by adding up to four copies whose delay times are slowly modulated. The left and right outputs use the same delay line with modulation phases a quarter cycle apart, which spreads the sound across the stereo field.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `ch.rate` | RATE | knob | 0 … 100 | 30 | Modulation frequency f = expT(r, 0.05 Hz, 10 Hz) (exponential taper; default 0.245 Hz), r = clamp(u(`ch.rate`) + V(`ch.rate`) / 10, 0, 1). |
| `ch.depth` | DEPTH | knob | 0 … 100 | 50 | Modulation amplitude A = 0.004 s · u(`ch.depth`) (0 … ±4 ms, linear). |
| `ch.voices` | VOICES | stepped knob | 1 … 4 | 2 | Number of active voices nv = K(`ch.voices`). Voice j (0 … 3) is active when j < nv; each active voice has the gain 1 / sqrt(nv). |
| `ch.mix` | MIX | knob | 0 … 100 % | 50 | Linear dry/wet cross-fade mx = u(`ch.mix`), the same for both outputs. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `ch.in` IN | audio | ±5 V | 0 V | Signal written to the delay line; dry signal of both outputs. |
| `ch.rate` RATE | cv | −5 … +10 V | 0 V | Added to RATE: V(`ch.rate`) / 10. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `ch.outl` OUT L | audio (`a`) | ±12 V | (1 − mx) · input + mx · left voice sum. |
| `ch.outr` OUT R | audio (`a`) | ±12 V | (1 − mx) · input + mx · right voice sum. |

### Algorithm
State: one delay line of 0.050 s (S6); modulation phase φ = 0; four voice gains `vg`[0 … 3] = their targets at initialisation. No random generator, no feedback path, no filter.

Voice constants (design decision):

| Voice j | Centre delay D_j | Phase offset θ_j (cycles) |
|---|---|---|
| 0 | 0.010 s | 0.00 |
| 1 | 0.014 s | 0.50 |
| 2 | 0.018 s | 0.25 |
| 3 | 0.022 s | 0.75 |

The right channel adds 0.25 cycle to every phase offset. The shortest delay read is 10 − 4 = 6 ms and the longest 22 + 4 = 26 ms.

1. Rate: r = clamp(u(`ch.rate`) + V(`ch.rate`) / 10, 0, 1); f = 0.05 · 200^r.
2. Voice gains: nv = K(`ch.voices`). For j = 0 … 3: target = 1 / sqrt(nv) if j < nv, else 0; `vg`[j] += (1 − exp(−1 / (0.020 · fs))) · (target − `vg`[j]) (20 ms smoothing, so changing VOICES does not click).
3. Depth: A = 0.004 · u(`ch.depth`).
4. Voice reads, for j = 0 … 3 (a voice whose `vg`[j] is below 1e−4 and whose target is 0 is skipped):
   dL = (D_j + A · sin(2π · (φ + θ_j))) · fs; l_j = Hermite read (S6) at delay dL.
   dR = (D_j + A · sin(2π · (φ + θ_j + 0.25))) · fs; r_j = Hermite read at delay dR.
5. Sums: wl = Σ_j `vg`[j] · l_j; wr = Σ_j `vg`[j] · r_j.
6. Write V(`ch.in`) to the delay line.
7. O(`ch.outl`) = (1 − u(`ch.mix`)) · V(`ch.in`) + u(`ch.mix`) · wl.
   O(`ch.outr`) = (1 − u(`ch.mix`)) · V(`ch.in`) + u(`ch.mix`) · wr.
8. Advance: φ = frac(φ + f / fs).

Pitch deviation of a voice: the delay changes at a rate of up to 2π · f · A seconds per second, which is a pitch shift of up to ±1200 · log2(1 + 2π · f · A) cents (±5.3 cents at the defaults; ±388 cents at RATE and DEPTH 100).

### Display
Blue. T1: "WIDE". Trace: O(`ch.outl`), window 0.1 s, range −5 … +5 V.

### Edge cases
- Nothing patched: the outputs are 0 V.
- Only OUT L patched: a mono chorus. The two outputs differ only in modulation phase.
- DEPTH at 0: the voices are fixed delays of 10 … 22 ms; mixed with the dry signal they form a static comb filter.
- MIX at 0 %: both outputs are the dry input. MIX at 100 %: no dry signal; with VOICES 1 the result is a pitch vibrato.
- VOICES at 4 with a 5 V input: the wet sum can reach 2 × 5 V = 10 V when all four voices are in phase (gain 1 / sqrt(4) each).
- The effect has no feedback, so it always decays to silence within 26 ms after the input stops.
- RATE CV at audio rate is accepted; the frequency is clamped to the 0.05 … 10 Hz range.

---

## GRAFT · sample looper
Classic name: LOOPER · HP: 12 · Category: EFFECTS · Mock-up id: `lo`

**Purpose.** GRAFT records up to ten seconds of audio and plays back a slice of the recording as a loop. START and LENGTH choose the slice, SPEED and REVERSE change playback rate and direction, FADE cross-fades the loop point, and DUB allows new audio to be layered onto the existing recording.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `lo.start` | START | knob | 0 … 100 | 10 | Slice start as a fraction of the recording: a = u(`lo.start`) · Lr samples (linear), Lr = recorded length. |
| `lo.len` | LENGTH | knob | 5 … 100 | 40 | Slice length as a percentage of the recording: Ls = max(K(`lo.len`) / 100 · Lr, 64) samples (linear). The slice wraps around the end of the recording when start + length exceeds 100 %. |
| `lo.speed` | SPEED | knob | 25 … 400 % | 100 | Playback rate sp = clamp(K(`lo.speed`) / 100 · 2^V(`lo.speed`), 0.0625, 8) (knob linear in percent; 100 % = original pitch; 25 % = two octaves down; 400 % = two octaves up). |
| `lo.fade` | FADE | knob | 0 … 100 | 10 | Cross-fade length at the loop point: F = 0.5 · u(`lo.fade`) · Ls samples of the slice (0 … half the slice, linear). |
| `lo.dub` | DUB | knob | 0 … 100 | 0 | K(`lo.dub`) < 0.5: recording starts a new take that replaces the old one. Otherwise recording overdubs, and kd = u(`lo.dub`) is the gain applied to the existing audio where new audio is written (100 = keep everything) (design decision). |
| `lo.mix` | MIX | knob | 0 … 100 % | 100 | Linear dry/wet cross-fade mx = u(`lo.mix`): 0 % = input only, 100 % = loop only. |
| `lo.rec` | RECORD | toggle | OFF / ON | OFF | Record request. The effective request is recOn = S(`lo.rec`) is ON or H(`lo.rec`) is high (logical OR with the REC jack). |
| `lo.rev` | REVERSE | toggle | OFF / ON | OFF | ON: the slice is read backwards. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `lo.in` IN | audio | ±5 V | 0 V | Signal to record; dry signal at OUT. |
| `lo.rec` REC | gate | 0 … +10 V | 0 V | Recording runs while the gate is high (OR with the RECORD toggle). |
| `lo.play` PLAY | gate | 0 … +10 V | playback always on | While patched: a rising edge restarts the slice from its beginning; the loop plays while the gate is high and stops (with a 5 ms fade) while it is low (design decision). |
| `lo.speed` SPEED | cv | −4 … +4 V | 0 V | Multiplies the playback rate by 2^V(`lo.speed`) (1 V/octave) (design decision). |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `lo.end` END | gate (`g`) | 0 or +10 V | 1 ms trigger each time playback passes the end of the slice and wraps. |
| `lo.out` OUT | audio (`a`) | ±12 V | (1 − mx) · input + mx · loop playback. |

### Algorithm
State: buffer B of 10.0 s (mono; usable length Nmax = floor(10 · fs) samples, cleared to 0); recorded length `Lr` = 0 (samples); mode `st` = EMPTY (one of EMPTY, RECORD, PLAY, OVERDUB); write index `w` = 0 (integer); slice position `p` = 0 (samples, fractional, 0 ≤ p < Ls); last read index `ri` = 0; play gain `gp` = 0; overdub gain `gd` = 0; previous record request `rp` = false; trigger pulse generator (S2); Schmitt states of REC and PLAY. No random generator. Interpolation: 4-point Hermite (S6 formula). The buffer content is not stored in patches.

Circular read R(i) for a fractional index i: j = floor(i); t = i − j; ym = B[(j − 1) mod `Lr`], y0 = B[j mod `Lr`], y1 = B[(j + 1) mod `Lr`], y2 = B[(j + 2) mod `Lr`]; result = the Hermite formula of S6 with these four values and t. The recording is treated as a ring of length `Lr`.

Seam window: sg(i) = min(min(i, `Lr` − i) / nf, 1) for a ring index 0 ≤ i < `Lr`, with nf = min(0.005 · fs, `Lr` / 4) samples. The last and the first recorded sample do not belong together, so every read head is multiplied by sg of its ring index: it is silent on the seam and at full level nf samples away from it.

Mode transitions:

| Event | Condition | Action |
|---|---|---|
| recOn changes false → true | `st` = EMPTY, or K(`lo.dub`) < 0.5 | `st` = RECORD; `Lr` = 0; `w` = 0; `gp` = 0; `gd` = 0. |
| recOn changes false → true | `st` = PLAY and K(`lo.dub`) ≥ 0.5 | `st` = OVERDUB; `w` = floor(`ri`). |
| recOn changes true → false | `st` = RECORD | `Lr` = `w`. If `Lr` < 64: `st` = EMPTY; `Lr` = 0. Else: `st` = PLAY; `p` = 0. |
| recOn changes true → false | `st` = OVERDUB | `st` = PLAY. |
| `w` reaches Nmax | `st` = RECORD | `Lr` = Nmax; `st` = PLAY; `p` = 0. (A new take needs recOn to go false and true again.) |

Per sample:

1. Requests: recOn = (S(`lo.rec`) is ON) or H(`lo.rec`). playOn = H(`lo.play`) if patched(`lo.play`), else true. Apply the transition table for a change of recOn against `rp`; then `rp` = recOn.
2. If `st` = RECORD: B[`w`] = V(`lo.in`); `w` += 1; if `w` = Nmax apply the last table row. y = 0. Go to step 9.
3. If `st` = EMPTY: y = 0. Go to step 9.
4. Slice: a = u(`lo.start`) · `Lr`; Ls = max(K(`lo.len`) / 100 · `Lr`, 64); F = 0.5 · u(`lo.fade`) · Ls. If `p` ≥ Ls: `p` = `p` mod Ls.
5. Retrigger: if patched(`lo.play`) and edge(`lo.play`): `p` = 0.
6. Read. off(q) = q if S(`lo.rev`) is OFF, else Ls − q.
   - `ri` = (a + off(`p`)) mod `Lr`; main = R(a + off(`p`)) · sg(`ri`).
   - If F ≥ 1 and `p` > Ls − F and Ls < `Lr`: t = (`p` − (Ls − F)) / F; pre = R(a + off(`p` − Ls)) · sg((a + off(`p` − Ls)) mod `Lr`); yl = cos(π · t / 2) · main + sin(π · t / 2) · pre.
   - Else: yl = main.
   The second read head plays the audio that lies just before the slice start (forward) or just after the slice end (reverse). At the wrap its position becomes the position of the main head, so the hand-over is continuous. The cross-fade is equal-power (X4). With Ls = `Lr` both heads would read the same samples, so there is no cross-fade.
7. Play gain: ramp(`gp`, 1 if playOn else 0, 0.005 s) (X7). y = `gp` · yl.
8. Advance: sp = clamp(K(`lo.speed`) / 100 · 2^V(`lo.speed`), 0.0625, 8). If playOn or `gp` > 0: `p` += sp; if `p` ≥ Ls: `p` −= Ls; fire the trigger pulse generator.
   Overdub write (after the reads of this sample): ramp(`gd`, 1 if `st` = OVERDUB else 0, 0.005 s). If `gd` > 0: B[`w`] = B[`w`] · (1 − `gd` · (1 − u(`lo.dub`))) + `gd` · V(`lo.in`); `w` = (`w` + 1) mod `Lr`.
9. O(`lo.out`) = (1 − u(`lo.mix`)) · V(`lo.in`) + u(`lo.mix`) · y. O(`lo.end`) = trigger pulse generator output.

The overdub write head always moves forward at one sample per sample over the whole recording, starting at the position being heard when overdubbing began (design decision). With SPEED 100 %, REVERSE off, START 0 and LENGTH 100 it stays exactly under the play head; with other settings the new audio is laid down at original speed while the slice continues to play.

### Display
Red. T1: "LOOP". T2: the mode: "EMPTY", "REC", "PLAY" or "DUB" (design decision; the mock-up shows only T1). Trace: O(`lo.out`), window 0.5 s, range −5 … +5 V. The two toggle lamps show S(`lo.rec`) and S(`lo.rev`).

### Edge cases
- Nothing recorded: OUT is the dry input scaled by (1 − MIX); with MIX at its default of 100 % the output is silent. END never fires.
- First recording: recOn starts a take regardless of DUB. Playback of the previous take stops at once (no fade).
- Recording reaches 10 s: the take ends by itself and playback starts; the RECORD toggle stays lit until the user turns it off.
- A take shorter than 64 samples is discarded and the looper is EMPTY.
- DUB at 0 with a loop present: recOn erases the loop and starts a new take. DUB at 1 or above: recOn overdubs.
- DUB at 100: nothing is erased; repeated overdubs add up and can exceed ±12 V in the buffer (the buffer is not limited; the output is).
- FADE at 0: the loop point is a hard splice and clicks unless the audio is continuous there. The seam between the end and the start of the recording never clicks: a head within 5 ms of it is faded to 0, also with FADE at 0. FADE at 100: the cross-fade covers the second half of the slice.
- START + LENGTH beyond 100 %: the slice continues from the start of the recording, with a 5 ms dip to silence at the seam.
- START or LENGTH moved while playing: the slice boundaries move under the play head (smoothed over 5 ms); the position is wrapped into the new slice.
- REVERSE toggled while playing: the read position mirrors inside the slice on the next sample (a click is possible).
- SPEED: the combined knob and CV rate is limited to 1/16 … 8. Playback faster than 100 % is not band-limited and aliases for material with content above fs / (2 · sp).
- PLAY patched and low: the loop is silent and its position is frozen; a rising edge restarts the slice at its beginning (the end, when REVERSE is on) with a 5 ms fade-in.
- A sample-rate change or a NaN reset clears the recording.

---

## THUMP · drum voice
Classic name: DRUM · HP: 12 · Category: SOURCES · Mock-up id: `dm`

**Purpose.** THUMP is a synthesised percussion voice with three models: a kick (a sine with a falling pitch and a click), a snare (two tuned sines plus filtered noise) and a hi-hat (six detuned square waves and noise through a high-pass filter). A trigger starts the sound; ACCENT sets its loudness per hit.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| `dm.tune` | TUNE | knob | −12 … 12 st | 0 | Pitch offset K(`dm.tune`) / 12 octaves. Base frequency f0 = fb · 2^(K(`dm.tune`) / 12 + V(`dm.voct`)), fb = 55 Hz (KICK), 185 Hz (SNARE), 400 Hz (HAT). |
| `dm.decay` | DECAY | knob | 0 … 100 | 50 | Main decay time constant τ1, exponential taper: KICK expT(u, 0.05 s, 1.0 s) (default 224 ms); SNARE expT(u, 0.04 s, 0.4 s) (default 126 ms); HAT expT(u, 0.02 s, 0.5 s) (default 100 ms); u = u(`dm.decay`). |
| `dm.punch` | PUNCH | knob | 0 … 100 | 60 | pn = u(`dm.punch`), linear. KICK: pitch sweep start = f0 · (1 + 6 · pn). SNARE: pitch sweep start = f0 · (1 + 0.5 · pn). HAT: attack emphasis, initial gain 1 + 2 · pn. |
| `dm.snap` | SNAP | knob | 0 … 100 | 30 | sn = u(`dm.snap`), linear. KICK: click level 0.5 · sn. SNARE: noise level 0.4 + 0.6 · sn and tone level 1 − 0.5 · sn. HAT: noise share sn against the square-wave cluster 1 − sn. |
| `dm.tone` | TONE | knob | 0 … 100 | 50 | tn = u(`dm.tone`), exponential taper. KICK: low-pass corner expT(tn, 200 Hz, 20 kHz). SNARE: noise high-pass corner expT(tn, 1 kHz, 6 kHz). HAT: high-pass corner expT(tn, 3 kHz, 12 kHz). All limited to 0.45 · fs. |
| `dm.level` | LEVEL | knob | 0 … 100 % | 80 | Linear output gain 1.25 · u(`dm.level`) (80 % = 5 V peak for a full-accent hit before the final saturator). |
| `dm.type` | TYPE | selector | index 0 … 2: KICK, SNARE, HAT | 0 (KICK) | Selects the sound model. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| `dm.trig` TRIG | gate | 0 … +10 V | 0 V | Rising edge starts a hit. |
| `dm.acc` ACCENT | cv | 0 … +10 V | 0 V | Sampled at each trigger: hit gain gv = 0.6 + 0.4 · clamp(V(`dm.acc`) / 10, 0, 1) (0.6 without accent, 1.0 with full accent: +4.4 dB) (design decision). |
| `dm.voct` V/OCT | pitch | −5 … +5 V | 0 V | Added to the pitch at 1 V/octave, followed continuously (not sampled). Limited to ±5 V inside the module. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| `dm.out` OUT | audio (`a`) | ±10 V | The selected drum sound through a ±10 V soft limiter. |

### Algorithm
State: envelopes `e1` = 0 (main), `e2` = 0 (secondary), `ep` = 0 (pitch), `ec` = 0 (click / attack); sine phases φ1 = 0, φ2 = 0; six square-wave phases φh[0 … 5] = 0; hit gain `gv` = 0.6; one LP1 state = 0 (KICK tone filter); one SVF (S5) with states 0 (SNARE and HAT filters); previous type `tp` = S(`dm.type`); one xorshift32 generator (stream 0); Schmitt state of TRIG; de-click offset `dk` = 0.

An envelope with time constant τ is updated at the end of each sample as e = e · exp(−1 / (τ · fs)). All envelopes start a hit at 1 (instant attack). An envelope below 1e−9 is set to 0. `dk` decays the same way with τ = 0.002 s and is set to 0 once |`dk`| is below 1e−9.

Common steps:

1. Type change: if S(`dm.type`) ≠ `tp`: `e1` = `e2` = `ep` = `ec` = 0; clear the LP1 and SVF states; `dk` = 0; `tp` = S(`dm.type`). (The sound stops; the next trigger plays the new type.)
2. Trigger: on edge(`dm.trig`): g = `gv` / (0.6 + 0.4 · clamp(V(`dm.acc`) / 10, 0, 1)); KICK: `dk` = g · (`dk` + sin(2π · φ1) · `e1`) and the LP1 state is multiplied by g; SNARE: `dk` = g · (`dk` + (0.6 · sin(2π · φ1) + 0.4 · sin(2π · φ2)) · `e2`); HAT: `dk` = 0 (the value the sines had reached lives on as a decaying offset, scaled to the new hit gain). Then `e1` = `e2` = `ep` = `ec` = 1; φ1 = 0; φ2 = 0; `gv` = 0.6 + 0.4 · clamp(V(`dm.acc`) / 10, 0, 1). The square-wave phases are not reset.
3. Pitch: pv = K(`dm.tune`) / 12 + clamp(V(`dm.voct`), −5, +5). Parameters: dc = u(`dm.decay`); pn = u(`dm.punch`); sn = u(`dm.snap`); tn = u(`dm.tone`). Noise: nz = rnd2() (one value per sample for every type).
4. Model output x by S(`dm.type`) (sub-steps below).
5. O(`dm.out`) = sat(5 · 1.25 · u(`dm.level`) · `gv` · x, 10) (S8).
6. Envelope decay with the time constants of the selected type.

Type 0, KICK. Time constants: τ1 = 0.05 · 20^dc; τp = 0.025 s; τc = 0.002 s. `e2` is not used (τ2 = τ1).

- K1. f = min(55 · 2^pv · (1 + 6 · pn · `ep`), 0.45 · fs).
- K2. body = sin(2π · φ1) · `e1` + `dk`; φ1 = frac(φ1 + f / fs). (A sine needs no anti-aliasing. The phase starts at 0 on each hit, so the waveform of a hit from silence starts at 0 V.)
- K3. click = 0.5 · sn · nz · `ec`.
- K4. x = LP1(fc) applied to (body + click), fc = min(200 · 100^tn, 0.45 · fs).

Type 1, SNARE. Time constants: τ1 = 0.04 · 10^dc (noise); τ2 = 0.5 · τ1 (tone); τp = 0.012 s. `ec` is not used (τc = 0.002 s).

- S1. f1 = min(185 · 2^pv · (1 + 0.5 · pn · `ep`), 0.45 · fs); f2 = min(1.62 · f1, 0.45 · fs).
- S2. tone = (0.6 · sin(2π · φ1) + 0.4 · sin(2π · φ2)) · `e2` + `dk`; φ1 = frac(φ1 + f1 / fs); φ2 = frac(φ2 + f2 / fs).
- S3. hp = HIGH output of SVF(fc, Q = 0.7071) with input nz, fc = min(1000 · 6^tn, 0.45 · fs).
- S4. x = (1 − 0.5 · sn) · tone + (0.4 + 0.6 · sn) · hp · `e1`.

Type 2, HAT. Time constants: τ1 = 0.02 · 25^dc; τc = 0.005 s. `e2` and `ep` are not used (τ2 = τ1, τp = 0.025 s).

- H1. Frequency ratios RH = [1.000, 1.342, 1.689, 2.137, 2.561, 3.104] (design decision: an inharmonic set). For i = 0 … 5: d_i = min(400 · 2^pv · RH[i] / fs, 0.45); q_i = SQR(φh[i], 0.5, d_i) (S4, polyBLEP anti-aliasing); φh[i] = frac(φh[i] + d_i).
- H2. metal = (q_0 + q_1 + q_2 + q_3 + q_4 + q_5) / 6.
- H3. src = (1 − sn) · metal + sn · nz.
- H4. hp = HIGH output of SVF(fc, Q = 1.0) with input src, fc = min(3000 · 4^tn, 0.45 · fs).
- H5. x = 1.5 · hp · `e1` · (1 + 2 · pn · `ec`).

The six square-wave oscillators run continuously in every type (H1 phase advance only), so their phases differ from hit to hit.

### Display
Red. T1: the selected type name ("KICK", "SNARE" or "HAT"). Trace: O(`dm.out`), window 0.25 s, range −5 … +5 V.

### Edge cases
- Nothing patched: no trigger arrives and the output is 0 V.
- Retrigger while sounding: the envelopes jump to 1 and the sine phases to 0; the value the sines had reached decays as an offset over 2 ms, so the output does not step (apart from the new hit's noise).
- ACCENT unpatched: every hit has the gain 0.6. ACCENT is read only on the trigger sample; later changes do not affect the running hit.
- V/OCT is followed during the hit, so a pitch envelope or sequence can bend a sounding drum.
- TUNE and V/OCT at their maxima: all frequencies are limited to 0.45 · fs; the HAT partials merge at the limit for very high settings.
- TYPE changed while sounding: the sound stops at once (a click is possible) and the next trigger plays the new type.
- DECAY changed during a hit changes the remaining decay rate from the next sample.
- Trigger rate above about 1 / τ1: hits overlap in level only; the voice is monophonic.
- The final saturator keeps the output inside ±10 V; at LEVEL 100 % with full accent the KICK peak is 6.25 V before saturation and 5.5 V after it.
- Each instance has its own noise seed (S7); the noise sequence restarts when a patch is loaded, not at each hit.

---

## SCAR · blank panel
Classic name: BLANK 2 · HP: 2 · Category: UTILITIES · Mock-up id: `b2`

**Purpose.** SCAR is a blank panel that covers a 2 HP gap in a row. It has no function. It is mounted and ejected like any other module and occupies its HP interval, so the gap no longer shows an "EMPTY" marker and no other module can be mounted there.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| (none) | | | | | The module has no controls. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| (none) | | | | The module has no inputs. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| (none) | | | The module has no outputs. |

### Algorithm
None. The engine does not evaluate this module: it has no DSP state, is not part of the evaluation plan and uses no processing time.

### Display
None. The panel is drawn as in the mock-up: the panel finish of the active skin (classic skin: aluminium), the mounting screws, and the title in the narrow-panel style (12 px lower than on wide panels, font size reduced to fit, minimum 8 px). As on every panel narrower than 8 HP there is no subtitle, and as on every panel of 4 HP or less there is no "n HP" label. There is no display, lamp, knob or jack.

### Edge cases
- The module stores no parameters; in a patch its `params` object is empty.
- It cannot be the source or destination of a cable.
- It is listed in the module picker under UTILITIES and fits any gap of 2 HP or more.

---

## GAUZE · blank panel
Classic name: BLANK 4 · HP: 4 · Category: UTILITIES · Mock-up id: `b4`

**Purpose.** GAUZE is a blank panel that covers a 4 HP gap in a row. It has no function. It is mounted and ejected like any other module and occupies its HP interval, so the gap no longer shows an "EMPTY" marker and no other module can be mounted there.

### Controls
| ID | Label | Kind | Range | Default | Mapping |
|---|---|---|---|---|---|
| (none) | | | | | The module has no controls. |

### Inputs
| Jack | Signal | Expected range | Unpatched | Effect |
|---|---|---|---|---|
| (none) | | | | The module has no inputs. |

### Outputs
| Jack | Signal | Range | Definition |
|---|---|---|---|
| (none) | | | The module has no outputs. |

### Algorithm
None. The engine does not evaluate this module: it has no DSP state, is not part of the evaluation plan and uses no processing time.

### Display
None. The panel is drawn as in the mock-up: the panel finish of the active skin (classic skin: black), the mounting screws, and the title in the narrow-panel style (12 px lower than on wide panels, font size reduced to fit, minimum 8 px). As on every panel narrower than 8 HP there is no subtitle, and as on every panel of 4 HP or less there is no "n HP" label. There is no display, lamp, knob or jack.

### Edge cases
- The module stores no parameters; in a patch its `params` object is empty.
- It cannot be the source or destination of a cable.
- It is listed in the module picker under UTILITIES and fits any gap of 4 HP or more.
