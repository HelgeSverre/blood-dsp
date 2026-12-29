# JT-4000 Micro editor: design spec

Values match `Main.dc.html`. Sizes are CSS px on the fixed 1280 × 760 canvas (origin top-left); multiply by 2 for the Retina backing store.

## Color tokens

| Token | Hex | Used for |
|---|---|---|
| chassis | #26282E | Outer bezel, canvas ground |
| faceplate | #42547E | Synth panel. Brushed: 1 px rgba(255,255,255,.03) line every 3 px |
| well | #303E60 | Recessed module wells, selected list row |
| rule | #1B1D24 | 2 px frames, legend tabs, readout pills, knob track |
| accent | #F6982A | Section legends, value arcs (OSC / mixer / VCF), COMMIT SYSEX |
| label | #E0E4EC | Silkscreen parameter labels, readout digits |
| label-muted | #A4B0CC | Secondary legends, inactive segment text |
| oled-bg | #0A101A | OLED glass, scope and curve windows |
| oled-pixel | #40B8FF | OLED pixels, value arcs (LFO / porta), VCA curve, lit keys |
| led-off | #5C6E9C | Round button unlit, segment LED unlit |
| led-on | #FF3838 | Round button lit. Spill: 0 0 16px 5px rgba(255,56,56,.42) |
| key-strip | #0E0E10 | Capacitive keyboard strip, sharp key base |
| key-outline | #E8EAEE | Key outlines 1.5 px, sharp hatch at 50 % |
| sidebar | #242B3E | Librarian sidebar, modal card |
| sidebar-well | #1D2230 | Patch list, slot cells, modal step rows |
| sidebar-line | #3A4666 | Sidebar hairlines, tag chip outline |
| seg-off | #26304A | Segment button unselected, list row hover |
| seg-on | #1F2740 | Segment button selected |
| knob-body | #17181C | Knob skirt under the knurl |
| knob-knurl | #3B3E48 | Knurl teeth |
| knob-cap | #2A2D35 | Knob cap, fader cap (edge #111216) |

## Typography (Google Fonts)

| Role | Face | Size / line | Tracking | Colour |
|---|---|---|---|---|
| Wordmark | Chakra Petch italic 700 | 30 / 34 | .02em | #FFFFFF |
| Section legend | Chakra Petch 700 | 10 / 16 | .16em | #F6982A |
| Parameter label | Chakra Petch 600 | 9 / 11 | .12em | #E0E4EC |
| Muted legend | Chakra Petch 500 | 9 / 11 | .10em | #A4B0CC |
| Button | Chakra Petch 700 | 10 | .10em | per button |
| Segment button | Chakra Petch 600 | 9 | .08em | #A4B0CC / #FFFFFF |
| Patch name (list) | Chakra Petch 600 | 12 | .08em | #E0E4EC |
| Numeric readout | JetBrains Mono 500 | 11 / 15 | 0 | #E0E4EC on #1B1D24 |
| OLED line 1 | VT323 | 34 / 32 | 0 | #40B8FF |
| OLED line 2 | VT323 | 18 / 18 | 0 | #40B8FF |

## Component geometry

| Element | Size | Radius | Notes |
|---|---|---|---|
| Canvas | 1280 × 760 | 0 | Fixed size, rendered at 2× |
| Faceplate, sidebar | see bounds | 14 | 2 px inset rule |
| Keyboard strip | 1264 × 84 | 12 | 2 px inset rule; top 16 % fades from #1C1C20 |
| Module well | see bounds | 12 | 2 px inset rule + inner shadow 0 4px 8px rgba(0,0,0,.3) |
| Legend tab | h 16, padding 0 9 | 8 | Offset x +12, y −10 from the well: sits on the top rule |
| Lock toggle | 20 × 16 | 8 | Offset x (w − 34), y −10 from the well |
| Knob, standard | ø 44 in a 72-wide cell | 50 % | Cell: label 11, gap 3, knob, gap 3, readout 15 |
| Knob, hero | ø 60 in an 88-wide cell | 50 % | CUTOFF and RESO only |
| Knob anatomy | 60-unit viewBox | — | Arc r 27 w 3; skirt r 21.5; knurl r 20 w 3 dash 1.6 / 1.54 (40 teeth); cap r 16.5; pointer w 2.6 from r 19 to r 8 |
| Knob sweep | 270° | — | −135° to +135°, 0° is up. COARSE and BALANCE draw the arc from 0° |
| Fader | track 4 × 72, cap 20 × 10 | 2 | Travel 62; fill rises to the cap centre; cell 32 wide |
| Segment button | h 22 | 5 | 1.5 px inset rule; LED ø 5; lit LED glow 0 0 6px 1px rgba(255,56,56,.85) |
| Round LED button | ø 30 / 36 / 32 | 50 % | Header / RING MOD / HOLD; 2 px rule |
| Readout pill | h 15, min w 26 | 4 | Padding 0 6 |
| OLED | bezel 272 × 76, glass 256 × 64 | 8 / 2 | 128 × 32 pixels at 2 px pitch; grid 1 px #0A101A at 50 % every 2 px; glow 0 0 6px rgba(64,184,255,.75) |
| White key | 38 × 64, pitch 40 | 0 0 4 4 | Outline 1.5 px, no fill; lit: #40B8FF + glow 0 0 14px 2px rgba(64,184,255,.7) |
| Sharp key | 24 × 38 | 0 0 3 3 | Centred on the white-key boundary; hatch 45° and −45°, 1 px line every 5 px |
| List row | h 26 | 5 | Index 18 w, name, tag chip, bank, star 24 w |
| Slot cell | 42 × 22 / 174 × 22 | 4 | Pitch 44 × 24 / 178 × 24; orange outline = current; orange dot = pending write |

## Interaction

| Gesture | Result |
|---|---|
| Knob / fader drag | 140 px vertical = full range; Shift = quarter speed |
| Double-click | Reset to the firmware default |
| Arrow keys | ±1 step on the focused control |
| Any edit | Sets the * flag, shows NAME: VALUE on OLED line 2, pulses TX for 180 ms |
| List row click | Auditions over CC only; EEPROM is not written |
| Row drag to slot | Assigns the patch and marks the slot pending |
| RAND | Randomises every section whose lock is open |
| MORPH | Continuous values interpolate A to B; switches flip at 50 % |

## Panel bounds

| Region | x | y | w | h |
|---|---|---|---|---|
| Header strip | 0 | 0 | 1280 | 86 |
| Wordmark row | 16 | 9 | 346 | 34 |
| Status pill | 16 | 51 | 346 | 26 |
| Slot steppers | 375 / 407 | 23 | 28 | 40 |
| OLED bezel | 443 | 5 | 272 | 76 |
| OLED glass | 451 | 11 | 256 | 64 |
| Name field | 723 | 25 | 120 | 26 |
| Round buttons A/B, INIT, RAND, MORPH | 866 / 916 / 966 / 1016 | 28 | 30 | 30 |
| PULL SYNTH | 1064 | 26 | 88 | 34 |
| COMMIT SYSEX | 1160 | 26 | 104 | 34 |
| Synth faceplate | 8 | 90 | 880 | 574 |
| OSC 1 | 18 | 106 | 240 | 200 |
| OSC 2 | 18 | 320 | 240 | 200 |
| MIXER & RING MOD | 18 | 534 | 240 | 120 |
| ANALOG 12dB VCF | 270 | 106 | 340 | 232 |
| VCF ENVELOPE | 270 | 352 | 340 | 144 |
| VCA ENVELOPE | 270 | 510 | 340 | 144 |
| LFO 1 | 622 | 106 | 256 | 190 |
| LFO 2 | 622 | 310 | 256 | 150 |
| PORTAMENTO & PERFORM | 622 | 474 | 256 | 180 |
| OSC scope windows | 30 | 124 / 338 | 216 | 36 |
| VCF response window | 282 | 124 | 316 | 96 |
| Envelope windows | 458 | 372 / 530 | 140 | 106 |
| Librarian sidebar | 896 | 90 | 376 | 574 |
| Sidebar tabs | 908 | 102 | 352 | 30 |
| Search field | 908 | 140 | 352 | 30 |
| Filter chips | 908 | 178 | 352 | 22 |
| Patch list | 908 | 210 | 352 | 278 |
| Mini 32-slot grid (LIBRARY) | 908 | 512 | 350 | 94 |
| Slot grid (SYNTH 32) | 908 | 216 | 352 | 382 |
| Import / export bar | 908 | 622 | 352 | 30 |
| Keyboard strip | 8 | 668 | 1264 | 84 |
| Octave block | 22 | 678 | 78 | 64 |
| Keys C2–C5 | 112 | 678 | 880 | 64 |
| Status text | 1008 | 680 | 250 | 60 |
| Commit modal (centred) | 360 | 160 | 560 | 440 |

Knob and button positions are centres. Segment groups and sliders give the top-left of the first element. Faders give the track centre x and its top–bottom y. CC numbers and preset byte offsets come from `docs/research/09-jt4000-hardware-editor.md`.

## Controls: 31 patch parameters + 2 performance

| Parameter | Control | x, y | Range | Sent as | Preset byte |
|---|---|---|---|---|---|
| OSC 1 Wave | 8 segments 51 × 22, pitch 55 × 26 | 30, 168 | 0–7 | CC 24 | 0 |
| OSC 1 Shape (PWM / DETUNE / FDBK) | Knob | 66, 260 | 0–99 | CC 113 | 2 |
| OSC 1 Coarse | Knob, bipolar | 138, 260 | −12…+12 (raw 0–24) | CC 115 | 4 |
| OSC 1 Fine | Knob | 210, 260 | 0–100 | CC 111 | 5 |
| OSC 2 Wave | 6 segments 68 × 22, pitch 74 × 26 | 30, 382 | 0–5 | CC 25 | 1 |
| OSC 2 PWM | Knob | 66, 474 | 0–99 | CC 114 | 3 |
| OSC 2 Coarse | Knob, bipolar | 138, 474 | −12…+12 (raw 0–24) | CC 116 | 6 |
| OSC 2 Fine | Knob | 210, 474 | 0–100 | CC 112 | 7 |
| OSC Balance | Knob, bipolar, detent 31 | 60, 594 | 0–63 (100:0…0:100) | CC 29, fw ≥ 1.1.5 | 8 (0x40 + v) |
| Ring Mod switch | Round LED button ø 36 | 152, 594 | Off / On | CC 96 | 43 |
| Ring Mod amount | Knob | 216, 594 | 0–99 | CC 95 | 44 |
| VCF Cutoff | Hero knob | 340, 272 | 0–99 | CC 74 | 12 |
| VCF Resonance | Hero knob | 440, 272 | 0–99 | CC 71 | 13 |
| VCF Env amount | Knob | 550, 280 | 0–99 | CC 47 | 22 |
| VCF Attack | Fader | 304, 391–463 | 0–99 | CC 85 | 14 |
| VCF Decay | Fader | 344, 391–463 | 0–99 | CC 86 | 15 |
| VCF Sustain | Fader | 384, 391–463 | 0–99 | CC 87 | 16 |
| VCF Release | Fader | 424, 391–463 | 0–99 | CC 88 | 17 |
| VCA Attack | Fader | 304, 549–621 | 0–99 | CC 81 | 18 |
| VCA Decay | Fader | 344, 549–621 | 0–99 | CC 82 | 19 |
| VCA Sustain | Fader | 384, 549–621 | 0–99 | CC 83 | 20 |
| VCA Release | Fader | 424, 549–621 | 0–99 | CC 84 | 21 |
| LFO 1 Wave | 3 segments 74 × 22, pitch 79 | 634, 128 | TRI / SQR / SAW | CC 54 | 47 |
| LFO 1 Dest | 2 segments 74 × 22, pitch 79 | 713, 160 | VCF / OSC | CC 56 | 53 |
| LFO 1 Speed | Knob | 692, 238 | 0–99 | CC 72 | 49 |
| LFO 1 Amount | Knob | 808, 238 | 0–99 | CC 70 | 50 |
| LFO 2 Wave | 3 segments 74 × 22, pitch 79 | 634, 332 | TRI / SQR / SAW | CC 55 | 48 |
| LFO 2 Speed | Knob | 692, 404 | 0–99 | CC 73 | 51 |
| LFO 2 Amount | Knob | 808, 404 | 0–99 | CC 28 | 52 |
| Porta Time | Knob | 674, 534 | 0–99 | CC 5 | 46 |
| Porta Mode | 2 segments 62 × 22, pitch 66 | 730, 518 | PORT / GLIS | SysEx only | 45 |
| Mod Wheel | Slider 132 × 16 | 634, 604 | 0–127 | CC 1 | not stored |
| Hold | Round LED button ø 32 | 842, 618 | Off / On | CC 64 | not stored |
