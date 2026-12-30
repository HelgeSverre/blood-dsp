# Acid bass voice: the single-oscillator bass line and its best-known modification

Research for `examples/vitriol`. Three parallel research passes (stock circuit, the modification's
controls, published DSP models), synthesized here. Confidence: **H** primary measurement or
schematic analysis, **M** reputable secondary, **L** forum or third-party model.

## Findings that shaped the build

1. The filter is a true 4-pole (24 dB/oct) diode ladder with coupled stages. The "18 dB" name comes from its soft knee, not its slope (H).
2. The stock unit never self-oscillates. The modification doubles the feedback; it then self-oscillates at mid and high frequencies only (H).
3. Accent is three mechanisms, not a volume boost: a forced short filter decay, the filter envelope added to the amplifier, and a capacitor that raises cutoff and keeps charge between notes (H).
4. Slide is a fixed RC (22 ms), heard as about 60 ms. The flag sits on the step before the glide, and the gate stays up with no retrigger (H).
5. More Env Mod lowers the resting cutoff, because about 0.3 of the envelope height is subtracted before scaling (M).

## Stock voice

| Element | Value | Conf. | Source |
|---|---|---|---|
| Ladder core | `H(s) = -1/(s^4 + 6.727s^3 + 14.142s^2 + 9.514s + 1)`, poles -3.24, -2.33, -1.04, -0.13 | H | Stinchcombe |
| Coupling network | Feedback path is high-passed; a second resonance sits near 8 to 10 Hz | H | Stinchcombe |
| Self-oscillation gain | k = 17 for the ideal ladder, at 1/sqrt(2) of the stage corner | H | Zavalishin 5.10 |
| Cutoff knob | about 314 Hz to 2.4 kHz | M | Open303 fit |
| Filter envelope | Sharp attack; decay 200 ms to 2 s audible (time constant 68 ms to 1.07 s) | H | Whittle manual |
| Amp envelope | Fixed, 3 to 4 s audible; gate-off is 8 ms hold then 8 ms linear fall | H | Whittle manual |
| Note start | about 4 ms delay, then about 3 ms attack | H | Whittle manual |
| Accent decay | Forced to 200 ms | H | Whittle manual |
| Accent to amplifier | Envelope through the accent pot, 47 k and 0.033 uF (1.5 ms) | H | Whittle, 303-unique |
| Accent sweep | Diode and 47 k into the second gang of the resonance pot, 1 uF to ground, 100 k to the cutoff summer | H | Whittle, 303-unique |
| Slide | 100 k into 0.22 uF, time constant 22 ms | H | Whittle manual |
| Gate length | Six clock pulses per step, off halfway through the fourth: 58 % | H | Whittle, 303-slide (marked "under review") |
| Env Mod | Never reaches zero; offset about 0.29 to 0.34 of envelope height | M | Open303 fit, KVR |
| Square duty | Narrows with pitch. 71 % to 45 % (second-hand) or 58 % at C1 to 42 % at C4 (SPICE fit) | L to M | disputed |
| Pitch range | 1 V/oct, 2 V is the low keyboard C at 65.4 Hz | H | Whittle manual |

## Modification controls

| Control | Range | Stock equivalent | Conf. |
|---|---|---|---|
| Normal Decay, Accent Decay | 30 ms to 3 s each | 200 ms to 2 s; accent 200 ms | H |
| Soft Attack (non-accented notes) | 0.3 to 30 ms | about 3 ms | H |
| Slide Time | 60 to 360 ms audible (103.3 k to 603.3 k into 0.22 uF) | 60 ms | H |
| Overdrive | Oscillator level into the filter, up to 66.6x. The ladder itself clips and loses resonance | 1x | H |
| Filter Tracking | 0 to about 2.7 kHz per volt, linear in hertz, zero point near the low C, follows the slid pitch | none | H |
| Filter FM | From the amplifier output after the muffler, AC-coupled, linear. Stronger on accents | none | H |
| Muffler | Off, or two strengths of soft clipping after the amplifier that leave the bass alone | off | H (behaviour) |
| Accent Sweep switch | 0: sweep off, high resonance. 1: sweep on, high resonance. 2: sweep on, normal resonance | 2 | H |
| Sweep Speed | Fast: first accent strongest. Normal: stock. Slow: longer, rises about twice as high | Normal | H (behaviour) |
| Amp Decay | First half 16 ms to 3 s; second half raises the sustain level to full | 12 o'clock | H |
| Cutoff, Env Mod | Cutoff to about 5 kHz and lower; Env Mod to about 3x stock, and down to zero | | H |
| Sub-oscillator | Not part of the modification | | H |

## Not published (estimated in the code)

| Item | What the sources say | What `vitriol` does |
|---|---|---|
| Sweep Speed capacitors | Not published. One third-party model guesses 0.22 / 1.0 / 4.7 uF with 15 k on Slow | Uses those guesses; Slow output doubled |
| Muffler circuit | Not published. Third-party model: tanh limiter then a 6 or 3 kHz low-pass | Bass below 160 Hz bypasses; the rest is tanh-limited and low-passed at 6 or 3 kHz |
| Filter FM depth | Not published | Depth is knob squared, up to 6 kHz per unit of output |
| Accent boost in dB | Not measured in any source found | Envelope times accent knob times 1.1 added to amplifier gain |

## DSP model choices

| Question | Options in published models | Choice | Why |
|---|---|---|---|
| Ladder structure | Buffered one-poles; fitted polynomial (Open303); zero-delay coupled ladder (Zavalishin, Pirkle, karrikuh) | Zero-delay coupled ladder, first stage at twice the rate | Matches the circuit's pole spread and its k = 17 oscillation point |
| Nonlinearity | None (Open303); one clipper at the input (karrikuh); tanh per rung with Newton steps (JC303 Hi-Fi) | One tanh at the input pair | Overdrive then quenches resonance, as described for the hardware; per-rung solve left out for cost |
| Feedback high-pass | 150 Hz (Open303); 79 to 115 Hz (JC303 fit); about 92 Hz dominant pole (Stinchcombe) | One pole at 95 Hz | Close to the circuit analysis. The five-pole network and its 8 Hz peak are not modelled |
| Oversampling | 2x to 8x | 4x for the whole voice, so filter FM closes at 4x | |
| Oscillator | Wavetables (Open303); polyBLEP | polyBLEP saw and pulse, duty from the SPICE fit | |
| Slide | 12 ms on hertz (Open303); 22 ms on log pitch (hardware, JC303) | 22.7 ms on pitch | Hardware RC |
| Amp decay | 1.23 s (Open303); 3 to 4 s (hardware) | Knob, 3 s at stock position | |

## Disagreements between sources

- Square duty: 71 % to 45 % versus 58 % to 36 %.
- Accent pot gang: 100 k versus 50 k.
- Slide: 60 to 360 ms ("six times") in the manual, "five times" on the web page.
- Overdrive minimum: zero signal (manual) versus normal level (a clone's quick-start guide). `vitriol` starts at 1x.

## Sources

- Robin Whittle, Devil Fish manual v2.0-5.1: https://www.firstpr.com.au/rwi/dfish/Devil-Fish-Manual.pdf
- Robin Whittle, "what makes it unique" and slide pages: https://www.firstpr.com.au/rwi/dfish/303-unique.html, https://www.firstpr.com.au/rwi/dfish/303-slide.html
- Tim Stinchcombe, diode ladder analysis: https://www.timstinchcombe.co.uk/index.php?pge=diode, https://www.timstinchcombe.co.uk/index.php?pge=diode2
- Vadim Zavalishin, *The Art of VA Filter Design* 2.1.2, section 5.10: https://www.discodsp.net/VAFilterDesign_2.1.2.pdf
- Will Pirkle, AN-6 Diode Ladder Filter (archived copy)
- Dominique Wurtz, diode ladder (MIT): https://www.kvraudio.com/forum/viewtopic.php?t=346155
- Robin Schmidt, Open303 (MIT): https://github.com/maddanio/open303
- JC303 (GPL-3): https://github.com/midilab/jc303
- Acid-303 circuit model (AGPL-3), source of the Sweep Speed and Muffler guesses: https://github.com/sd88me/mpc-vst-acid303

No code was copied from the GPL or AGPL projects; only published constants and behaviour were used.

## Not accessed

- Fontana and Civolani (2010), full text.
- The original KVR post behind the Open303 filter fit.
- The x0xb0x pages and one measurement thread (blocked).
