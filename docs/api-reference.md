# Blood DSP API Reference

Source-verified reference for the Blood packages (`packages/`), C-ABI headers (`shims/include/`), Web runtime modules (`shims/web/`), and the pure-Blood `blood-dsp` CLI (`cli/blood_dsp/`).

---

## 1. Blood Packages (`packages/`)

### `blood_dsp_core` (`caps: []`)
Core real-time DSP building blocks, audio buffers, math, CV/modular utilities, spectral processing, and lock-free synchronization (depends on Blood's pure `pkg/audio`).

| Module | Namespace | Key Types & Functions |
| :--- | :--- | :--- |
| `buffers.blood` | `blood_dsp_core.buffers` | `BusRole`, `BusSpec`, `SampleFormat`, `ChannelAccess`, `BufferFlags`, `check_any_cross_alias`, `has_overlapping_outputs`, SIMD `gain_block_simd`, `mix_add_scaled_simd`, `peak_abs_block_simd` |
| `math.blood` | `blood_dsp_core.math` | `WrapIndex`, `flush_denormal_f32`/`f64`, `sanitize_f32`/`f64`, `safe_sample_rate`, `one_pole_alpha_ms`, `next_pow2_u64`, `clamp_f32`/`f64`, `soft_clip_f32`, `safe_output_f32`/`f64`, `poly_blep_f32`, `midi_note_to_hz_f64`, `pow10_f32`/`f64`, `db_to_lin_f32`/`f64`, `lin_to_db_f32`/`f64`, `exp_taper`/`exp_taper_f32`, `fast_tanh_f32`, `fast_sin_f32`, `fast_tan_f32`, `fast_exp2_f32`, `crc32_ieee` |
| `cv.blood` | `blood_dsp_core.cv` | `SchmittTrigger`, `TriggerPulse`, `ClockMeter`, `StepCounter`, `TptSvfCoeffs64`, `TptSvfState64`, `OnePoleSmoother`, `SlewLimiter`, `HermiteDelayLine`, `DelayBank`, `XorShiftRng`, `Oversampler4x`, `QuadratureOsc`, `ChangeCacheF32`/`F64`/`2F64`, `poly_blep_f64`, `poly_blamp_f64`, `polyblep_saw_f64`, `polyblep_pulse_f64`, `polyblamp_tri_f64`, `hermite4_f64` |
| `filters.blood` | `blood_dsp_core.filters` | `SvfMode`, `CytomicSvf`, `CytomicSvf4` (4-lane SIMD), `TptLadder4`, `DiodeLadder4`, `VicanekBiquad`, `DcBlocker`, `Svf64`, `SvfHpFirst`, `SvfRamp` (click-free coefficient changes), `TptOnePole`. `svf_from_biquad` runs biquad designs in the modulation-safe SVF |
| `biquad.blood` | `blood_dsp_core.biquad` | f64 `Biquad` and `FirstOrder` sections. `BiquadCoeffs.rbj_*` (cookbook) and `.matched_*` (follow the analog curve up to Nyquist), with exact `magnitude`, `phase` and `group_delay` for drawing curves. For fixed or slowly changing filters |
| `cascade.blood` | `blood_dsp_core.cascade` | `SectionCascade` (Butterworth, Chebyshev Type I/II, and AGM Elliptic/Cauer cuts & high-order shelves, order 1 to 16 / 1 to 8 elliptic), `CascadeSections`, `complete_elliptic_k`, `jacobi_elliptic`, `LinkwitzRiley` and `ThreeBandSplit` crossovers, `tilt`, `SlopeFilter` (pink and any other dB/octave) |
| `eq.blood` | `blood_dsp_core.eq` | `FirWindow`, `linear LinearPhaseKernel` (`reclaim_linear_phase_kernel`), `design_sinc_{lowpass,highpass,bandpass}`, `design_linear_phase_eq`, SIMD `LinearPhaseFir`, `LinearPhaseEq` (`AssetPipe` + hop crossfade), `LinearPhaseCrossover`, `SlidingSvfChain`, `DynEqShape`, `DynamicEqBand` (internal/external sidechain cut & boost) |
| `va_filters.blood` | `blood_dsp_core.va_filters` | Zero-delay `ZdfLadder`, `ZdfDiodeLadder`, `SallenKeyLp` and the SEM-style `SemSvf`. No built-in oversampling: run them inside an oversampler when driven hard |
| `utility_filters.blood` | `blood_dsp_core.utility_filters` | `ExpOnePole`, `DcBlocker64`, `FeedforwardComb`, `FeedbackComb`, `SchroederAllpass`, `read_lagrange3`, `ThiranRead`, `PeakResonator`, `EnvelopeFollower`, `KWeighting` (BS.1770), `PinkFilter`, `LinearSlewLimiter`, `MedianFilter3`, `MedianFilter5` |
| `bbd.blood` | `blood_dsp_core.bbd` | `Bbd`: a bucket-brigade delay line with its input and output filter (Holters and Parker), driven by clock edges per sample; `tick` for one channel, `tick2` for two on one clock, `set_scale` for the filters, `drive` and `noise` for the chip. `Compander`: NE570-style 2:1 compressor and 1:2 expander |
| `osc.blood` | `blood_dsp_core.osc` | `WaveShape`, `PolyBlepOsc`, `PolyBlepOsc4` (4-lane SIMD), `NoiseGen`, `poly_blep_f64` |
| `envelopes.blood` | `blood_dsp_core.envelopes` | `EnvStage`, `AdsrEnv`, `AdsrEnv4` (4-lane SIMD), `DecayEnvelope`, `AccentSweep`, `LfoShape`, `TempoLfo`, `vca_shape_303`, `BeatDivision`, `ModLfoShape`, `ModLfo` (free/tempo-synced, S&H/SmoothRandom/Noise, bipolar/unipolar, stereo spread, delay/fade-in), `EnvCurve`, `AhdsrStage`, `AhdsrEnv` (per-stage curves), `MsegNode`, `MsegLoopMode`, `MultiStageEnv` (16-node MSEG) |
| `modulation.blood` | `blood_dsp_core.modulation` | `ModWave`, `TremoloWave`, `ChorusMode`, `StereoChorus` (2–4 voices, Clean + BBD), `Flanger` (incl. through-zero), `Phaser` (2/4/6/8/12 ZDF stages), `TremoloMode`, `Tremolo` (Amplitude / LR2 Harmonic / Optical), `Vibrato`, `Ensemble` (3-phase tri-chorus) |
| `dynamics.blood` | `blood_dsp_core.dynamics` | `comp_gain_curve_db`, `gate_gain_curve_db`, `DetectorMode`, `CompModel` (`Vca`/`Opto`/`Fet`), `TruePeakDetector4x`, `Compressor` (external sidechain + HPF, look-ahead, auto-release, stereo link), `BrickwallLimiter` (O(1) look-ahead + 4× true-peak zero-overshoot ceiling), `GateExpander` (hysteresis, hold, range, SC bandpass), `MultibandDynamics` (3-band LR4 phase-coherent + aligned latency) |
| `delay.blood` | `blood_dsp_core.delay` | `DelayLine`, `Pow2DelayLine` |
| `reverb.blood` | `blood_dsp_core.reverb` | `PlateParams`, `PlateBranch`, `DattorroPlate`, `HouseholderFdn8` |
| `nonlinear.blood` | `blood_dsp_core.nonlinear` | `ShaperKind` (`Tanh`, `HardClip`, `SoftClipCubic`, `Arctan`, `Algebraic`, `AsymSoftClip`, `SineFold`, `TriFold`), `Adaa1`, `Adaa2`, `eval_f`/`f1`/`f2`, `TubeTriode` (bias/sag + DC block), `TapeSaturator` (flux hysteresis + head bump + HF rolloff), `DiodeKind`/`DiodeClipper` (`Silicon`/`Germanium`/`RedLed` + 2×/4× HIIR), `Wavefolder`, `BitCrusher`, `ring_mod_stereo` |
| `sampler.blood` | `blood_dsp_core.sampler` | `linear SampleAsset` (`reclaim_sample_asset`, `swap_sample_assets`), `SamplePlayMode`, `SampleInterp` (`Linear`/`Hermite4`/`Lagrange3`/`Sinc8`), `SamplePlayer`, `SamplePlayerHolder` (`AssetPipe` crossfade swap), `GrainWindow`, `GrainEngine` (32-voice pool + live freeze ring), `DelayPitchShifter`, `StftPitchShifter` (phase-locked vocoder), `TimeStretchBuffer` (WSOLA) |
| `metering.blood` | `blood_dsp_core.metering` | `LoudnessMeter` (ITU-R BS.1770-4 / EBU R128 Momentary/Short-Term/Integrated LUFS & LRA), `TruePeakMeter` (4× BS.1770 polyphase FIR in dBTP), `CorrelationMeter` & `StereoField` (phase correlation, balance, width, vectorscope ring), `SpectrumWindow`/`SpectrumAnalyzer` (log bands, tilt, peak hold, `pack_bands_u8`/`unpack_bands_u8` `rt_blob`), `OnsetMode`/`OnsetDetector` |
| `rates.blood` | `blood_dsp_core.rates` | `HalfBandFir15`, `FirOversampler4x`, `HiirOversampler4x`, `OsFactor`, `VariableOversampling`, `QuadSample`, `SincResampler`, `CoreRateAdapter` |
| `audiofile.blood` | `blood_dsp_core.audiofile` | `HARD_MAX_FRAMES`, `WavInfo`, `StereoAudio`, `probe_wav`, `decode_wav`, `resample`, `to_rate`, `decode_wav_at` (bounded PCM 8/16/24/32-bit + IEEE float 32/64-bit + `WAVE_FORMAT_EXTENSIBLE` WAV decoder & windowed-sinc resampler) |
| `spectral.blood` | `blood_dsp_core.spectral` | `RealFftF32`, `RealFftF64`, `StftProcessor`, `IrAsset` (`linear`), `PartitionedConvolver`, `reclaim_ir_asset`, `spectral_flux`, `parabolic_peak_offset`, `smooth_spectral_envelope` |
| `cabinet.blood` | `blood_dsp_core.cabinet` | Zero-delay 2,048-tap hybrid cabinet IR convolver (`CabinetBank`, `DirectCabinetFir`, `CabinetConvolver`, `CabinetProcessor`, `CabinetSwapMode`, `measure_ir_onset`, `reclaim_cabinet_bank`) |
| `events.blood` | `blood_dsp_core.events` | `NoteExprKind`, `AudioEventKind`, `AudioEvent`, `ProcessStatus`, `EventBuffer` |
| `rt_sync.blood` | `blood_dsp_core.rt_sync` | `ReaperCap`, `reaper_cap_non_rt`, `SpscU64State`/`Producer`/`Consumer` (`spsc_u64_pair`, `SpscU64Producer.free_slots`), `PackedMidiEvent`, `UiMidiSender`/`UiMidiReceiver` (`ui_midi_ring_pair`), `AtomicF32`, `StereoPeakMeter`, `TripleSync`/`Writer`/`Reader` (`triple_buffer_pair`, `TripleReader.empty`), `Snapshot<T>`/`SnapshotWriter`/`SnapshotReader` (`snapshot_channel`), `TraceRing`, `RtDiagEvent`, `AssetPipeWorker`/`AssetPipeAudio` (`asset_pipe_pair`) |

---

### `blood_dsp_params` (`caps: []`)
Parameter schema, atomic parameter storage, smoothing, formatting/parsing, versioned binary state, presets, remote controls, and gesture-coalesced undo/redo.

| Module | Namespace | Key Types & Functions |
| :--- | :--- | :--- |
| `spec.blood` | `blood_dsp_params.spec` | `ParamScope`, `UnitKind`, `ScaleKind`, `ParamSpec`, `ParamTable`, `snap_plain`, `normalize_plain`, `denormalize_norm` |
| `store.blood` | `blood_dsp_params.store` | `ParamSource`, `ParamStore` (atomic storage, dirty bitmask, `generation`/`preset_generation`, `get_plain`/`set_plain`, `get_normalized`/`set_normalized_from`) |
| `format.blood` | `blood_dsp_params.format` | `format_plain_bytes`, `parse_plain_bytes`, `format_plain_str`, `midi_note_name`, `fmt_pad2`, `fmt_pad3`, `fmt_hex2`, `fmt_fixed`, `fmt_dbfs`, `fmt_hz`, `fmt_ms`, `fmt_pct`, `fmt_semitones` |
| `smoother.blood` | `blood_dsp_params.smoother` | `SmoothStyle`, `Smoother` |
| `state.blood` | `blood_dsp_params.state` | `ParamsAndBlob`, `LegacyKvEntry`, `StateChunkWriter`, `StateChunkReader` (`"BDTL"` multi-chunk TLV), `encode_bdsp_frame`, `decode_bdsp_frame`, `is_bdsp_frame`, `encode_params_and_blob` (`"BDPB"`), `encode_plain_params_and_blob`, `decode_params_and_blob`, `apply_params_to_store`, `apply_plain_params_to_store`, `parse_legacy_dpf_kv` |
| `preset.blood` | `blood_dsp_params.preset` | `PresetMeta`, `PresetEntry`, `PresetCatalog`, `LicenseStatus`, `LicenseVerifier` (opt-in service), `encode_clipboard_preset`/`decode_clipboard_preset`, `encode_vstpreset`/`decode_vstpreset_comp`, `encode_aupreset_xml`/`decode_aupreset_data`, `encode_lv2_preset_ttl` |
| `remote_controls.blood` | `blood_dsp_params.remote_controls` | `RemoteControlPage`, `RemoteControlBank` |
| `undo.blood` | `blood_dsp_params.undo` | `ParamDelta`, `UndoEntry`, `UndoStack` |

---

### `blood_dsp_midi` (`caps: []`)
RT-safe MIDI 1.0, MPE v1.0, MIDI 2.0 UMP, SysEx, and Standard MIDI File (`.mid`) codecs.

| Module | Namespace | Key Types & Functions |
| :--- | :--- | :--- |
| `midi1_parser.blood` | `blood_dsp_midi.midi1_parser` | `ParsedMidi1`, `Midi1ByteParser` (Running Status + transparent `0xF8..0xFF` real-time interleaving) |
| `mpe.blood` | `blood_dsp_midi.mpe` | `MpeZoneRole`, `MpeZoneConfig` (dual Lower/Upper zones, RPN `00 06` MCM, Note-Off latching) |
| `ump.blood` | `blood_dsp_midi.ump` | `UmpPacket`, `ump_word_count`, `encode_midi2_note_on`, `encode_midi2_per_note_pb`, `encode_midi2_per_note_mgmt` |
| `scaling.blood` | `blood_dsp_midi.scaling` | `M2-115-U` Appendix-D scaling: `scale_up`, `scale_7_to_16`, `scale_7_to_32`, `scale_14_to_32`, `downscale_note_on_vel_16_to_7`, `downscale_32_to_7`, `downscale_32_to_14`, `pitch_7_9_to_semitones`, `pitch_7_25_to_semitones` |
| `normalizer.blood` | `blood_dsp_midi.normalizer` | `NormalizedEventKind`, `NormalizedEvent`, `normalize_midi1_cv`, `normalize_ump` |
| `sysex.blood` | `blood_dsp_midi.sysex` | `ChecksumKind`, `FieldEncoding`, `SysExFrameResult`, `Midi1SysExFramer`, `UniversalHandshake`, `IdentityReply`, `compute_checksum`, `encode_field`/`decode_field`, `pack_7to8_block`/`unpack_7to8_block`, `encode_ump_sysex7`/`decode_ump_sysex7`, `encode_ump_sysex8`/`decode_ump_sysex8`, `encode_ump_mds_chunk`/`decode_ump_mds_chunk`, `encode_identity_request`, `parse_identity_reply`, `scan_syx_archive`, `scan_smf_sysex` |
| `smf.blood` | `blood_dsp_midi.smf` | `SmfNoteEvent`, `SmfWriter`, `encode_smf_vlq`, `decode_smf_vlq`, `parse_smf_notes` |

---

### `blood_dsp_synth` (`caps: []`)
Polyphonic voice allocation, modulation routing, microtuning, transport sync, and step sequencing.

| Module | Namespace | Key Types & Functions |
| :--- | :--- | :--- |
| `voice.blood` | `blood_dsp_synth.voice` | `PlayMode`, `NoteEndEvent`, `SoaOscLane`, `VoiceState`, `VoiceSlot`, `VoiceManager`, `step_soa_saw_4x` |
| `mod_matrix.blood` | `blood_dsp_synth.mod_matrix` | `ModRoute`, `ModMatrix` (two-pass non-recursive modulation) |
| `mod_sources.blood` | `blood_dsp_synth.mod_sources` | `StepModulator` (32-step tempo/free modulation lane with glide), `RandomModMode`, `RandomMod` (`SampleAndHold`/`SmoothWalk`/`SlewedRandom`), `ModSourceBank` (`SRC_*` slots bridging LFOs, AHDSR envelopes, step/random modulators & MIDI/MPE directly into `ModMatrix`) |
| `tuning.blood` | `blood_dsp_synth.tuning` | `TuningTable` (`linear`), `KbmMapping`, `MtsEspOverride`, `parse_scl_bytes`, `parse_kbm_bytes`, `reclaim_tuning_table` |
| `transport.blood` | `blood_dsp_synth.transport` | `TransportTracker` (BBT sync with drift hysteresis) |
| `sequencer.blood` | `blood_dsp_synth.sequencer` | `StepTime`, `PitchEntry`, `StepPattern`, `SeqTick`, `StepSequencer`, `format_pattern_bytes`, `parse_pattern_bytes` |

---

### `blood_dsp_plugin` (`caps: []`)
Plugin metadata, soft bypass, and editor lifecycle contracts.

| Module | Namespace | Key Types |
| :--- | :--- | :--- |
| `meta.blood` | `blood_dsp_plugin.meta` | `HardwareTopology`, `PluginMeta` |
| `bypass.blood` | `blood_dsp_plugin.bypass` | `SoftBypass` (click-free latency-compensated wet/dry crossfade) |
| `editor.blood` | `blood_dsp_plugin.editor` | `ResizeMode`, `Size2`, `ResizeHints`, `EditorHandle` (`linear`), `Editor` trait, `HeadlessEditor` |

---

### `blood_dsp_hw` (`caps: []`) & `blood_dsp_hw_librarian` (`caps: [.Clock, .Env, .Fs, .Stdio]`)
Off-RT hardware synth editor protocol engine and desktop patch librarian.

| Package / Module | Namespace | Key Types & Functions |
| :--- | :--- | :--- |
| `blood_dsp_hw/service.blood` | `blood_dsp_hw.service` | `MidiHardware` service (mockable in CI), `MidiHwError`, `MidiBackendKind`, `MidiPortId`, `VirtualSynthState`, `probe_device_identity`, `make_virtual_synth` |
| `blood_dsp_hw/binding.blood` | `blood_dsp_hw.binding` | `WriteSafetyClass`, `SysExParamBinding`, `PatchBuffer`, `classify_raw_sysex_command`, `fuzzy_score_patch_name` |
| `blood_dsp_hw/pacer.blood` | `blood_dsp_hw.pacer` | `TxPacingProfile`, `TxLane`, `ScheduledMsg`, `EndpointTxScheduler`, `CoalescedTxSlot`, `DragCoalescer`, `align_chunk_6` |
| `blood_dsp_hw/echo.blood` | `blood_dsp_hw.echo` | `SysExRoutingDefaults`, `EchoGuardEntry`, `EchoSuppressor`, `should_enqueue_hw_tx` |
| `blood_dsp_hw/bulk_fsm.blood` | `blood_dsp_hw.bulk_fsm` | `BulkMode`, `BulkFsmState`, `BulkFailReason`, `BulkTransferFsm`, `pack_bulk_progress` |
| `blood_dsp_hw/recall.blood` | `blood_dsp_hw.recall` | `ProjectLoadSyncPolicy`, `LocalEndpointAuth`, `TotalRecallChunk`, `RecallDecision`, `evaluate_recall_decision`, `execute_project_recall` |
| `blood_dsp_hw_librarian/librarian.blood` | `blood_dsp_hw_librarian` | `PatchRecord`, `SearchHit`, `PatchLibrary` (`pkg/bsqlite` WAL), `MacroSlot`, `TieredParamExposure` |

---

### `blood_dsp_ui` (`caps: []`), `blood_dsp_ui_cpu` (`caps: []`), & `blood_dsp_ui_gpu` (`caps: []`)
Pure-Blood vector drawing, widgets, accessibility, software rasterization, and GPU display-list batching.

| Package / Module | Namespace | Key Types & Functions |
| :--- | :--- | :--- |
| `blood_dsp_ui/canvas.blood` | `blood_dsp_ui.canvas` | `DrawCmd` (72 B), `PathSeg` (28 B), `Canvas2D` (all 22 opcodes `0..21`, `content_hash`), `Canvas2DLayer` (`capture_layer` / `append_layer` static layer cache), `pack_rgba`, `fade`, `measure_text`, `PTR_*` & `KEY_*` constants |
| `blood_dsp_ui/layout.blood` | `blood_dsp_ui.layout` | `rgb`, `rgba`, `hex`, `hex_alpha`, `with_alpha`, `lerp_color`, `rect`, `rect_from_center`, `inset`, `pad`, `pad_xy`, `pad_trbl`, `split_top`/`bottom`/`left`/`right`, `hstack_cell`, `vstack_cell`, `grid_cell`, `center_in`, `align_right`, `align_bottom` |
| `blood_dsp_ui/canvas_widgets.blood` | `blood_dsp_ui.canvas_widgets` | **Headless interaction layer** (`ControlState`, `WidgetContext.*_control` binders for knobs, sliders, toggles, pills, buttons, dropdowns, interactive `menu_panel_control`, piano keys, `xy_pad_control` and `xy_handle_control` for two parameters at once, custom XY drags, keyboard stops for buttons, lists, grids and menus (`key_stop`, `key_list`, `key_grid`, `menu_keys`), tunable `knob_drag_px`/`scroll_step`/`key_step`, `ABBank`, `PresetBarState`, `PianoKeybedState`) and `arrow_icon` |
| `blood_dsp_ui/export.blood` | `blood_dsp_ui.export` | `ExportSlot` (`copy_text`, `copy_bytes`, `save_file`, `pending`, `peek`, `clear`), `name_ok`, `EXPORT_CLIPBOARD_TEXT`, `EXPORT_SAVE_FILE`, `EXPORT_MAX_BYTES`, `EXPORT_NAME_MAX`: clipboard text and files the editor hands to the host |
| `blood_dsp_ui/model.blood` | `blood_dsp_ui.model` | `ControlKind`, `ControlItem`, `ScrollAccumulator`, `FrameInfo`, `ScrollState`, `FocusRing`, `UiModel` |
| `blood_dsp_ui/standard_widgets.blood` | `blood_dsp_ui.standard_widgets` | **Standard widgets** with one look (`Look.graphite`, `paper`, `dark_studio`, `light_lab`, `with_mark`, `disabled`): knob, slider, fader, number field, toggle, button, options, menu, preset bar, text field, list, XY pad with an optional trail, ADSR and AHDSR envelopes, breakpoint envelope, steps, keyboard, waveform, spectrum, oscilloscope and meters. Pictures and examples: [Widget Library](widgets.md) |
| `blood_dsp_ui/widgets.blood` | `blood_dsp_ui.widgets` | `TextFieldState`, `draw_panel`, `draw_rotary_knob`, `draw_modulated_knob`, `draw_toggle_button`, `draw_slider`, `draw_peak_meter`, `draw_step_cell`, `draw_filter_curve`, `draw_piano_keybed`, `draw_context_menu`, `draw_hw_toolbar`, `draw_active_part_strip`, `draw_text_field`, `draw_fault_banner` |
| `blood_dsp_ui/a11y.blood` | `blood_dsp_ui.a11y` | `A11yRole`, `A11yNode`, `A11yTree` (`hit_test`, `tab_next`/`tab_prev`, `to_aria_json`), `A11yPaletteKind` (6 WCAG 2.1 AA / color-blind palettes), `relative_luminance`, `contrast_ratio`, `meets_wcag_aa`, `meets_wcag_aaa`, `palette_for_kind` |
| `blood_dsp_ui/scene.blood` | `blood_dsp_ui.scene` | Tier-1 `FrameBuffers`, `Rect`, `Color`, `ThemeKind`, `ThemePalette`, `QuadInst`, `StrokeInst`, `TriInst`, `ImageInst`, `TextInst`, `HostEvent` |
| `blood_dsp_ui_cpu/` | `blood_dsp_ui_cpu.{raster,font,png}` | `CpuRenderer` (32×32 dirty-tile BGRA rasterizer), `DirtyRect`, `ImageSurface`, `GlyphAtlas`, `encode_bgra_png` |
| `blood_dsp_ui_gpu/batch.blood` | `blood_dsp_ui_gpu.batch` | `GpuPrimitiveKind`, `Affine2D`, `ClipRect`, `ShadowSpec`, `GpuInstance` (128 B `@repr(C)`), `TextRequest`, `PathRequest`, `FontRegistration`, `DrawRun`, `BatchStats`, `GpuBatch.from_canvas` |

---

### `blood_dsp_cabi` (`caps: []`, `ffi`) & `blood_dsp_test` (`caps: [.Stdio]`, `ffi`)

| Package / Module | Namespace | Key Types & Functions |
| :--- | :--- | :--- |
| `blood_dsp_cabi/abi_types.blood` | `blood_dsp_cabi.abi` | `@repr(C)` mirrors of `blood_dsp_v1.h` (`BloodInstanceHandlesV1`, `BloodAudioBusPtrsV1`, `BloodEventV1`, `BloodProcessV1`, `BloodStreamV1`, `BLOOD_OK == 1`, `BLOOD_EVT_*`) |
| `blood_dsp_cabi/bridge.blood` | `blood_dsp_cabi.bridge` | `encode_bdsp_frame`, `decode_bdsp_frame`, `stream_write_all`, `stream_read_exact`, `stream_read_all`, `stream_read_bdsp_frame`, `decode_cabi_event` |
| `blood_dsp_test/measure.blood` | `blood_dsp_test.measure` | `goertzel_mag`, `goertzel_db`, `gain_at_freq`, `peak_freq_zcr`, `peak_freq_fft`, `measure_rms`, `measure_peak`, `measure_dc`, `estimate_t60_seconds`, `measure_thd_and_alias`, `ClockDriver`, `EdgeTally`, `inject_denormals_slice`, `with_ftz_scope`, release-mode diagnostic helpers |

---

## 2. C-ABI Headers (`shims/include/`)

- **`blood_dsp_v1.h`** — Core audio plugin C11 ABI (`BLOOD_DSP_ABI_VERSION = 0x00010000`, `BLOOD_RT_BLOB_MAX_BYTES = 8192`):
  - Lifecycle: `blood_dsp_v1_module_init`, `module_deinit`, `plugin_count`, `create`, `destroy`, `activate`, `deactivate`, `set_render_mode`, `reset`, `unstrand_after_trap`
  - Audio & events: `blood_dsp_v1_process`, `flush`, `latency_samples`, `tail_samples`
  - Parameters & state: `blood_dsp_v1_param_count`, `param_get`, `param_set`, `param_format`, `param_parse`, `state_save`, `state_load`
  - RT → GUI telemetry: `blood_dsp_v1_gui_get_rt_status`, `gui_set_rt_status`, `gui_get_rt_blob`, `gui_set_rt_blob`
  - `blood_dsp_v1_latency_samples` / `tail_samples` take the shared handle and are read on the main thread only; adapters compare them there and notify the host when they change while running (`shims/include/blood_main_timer.h` is the main-thread timer VST3 and Audio Unit v2 use)
- **`blood_dsp_ui_v1.h`** — vector canvas ABI (`BloodDrawCmdV1` = 72 B, `BloodPathSegV1` = 28 B, `blood_ui_frame_info_v1` = 24 B):
  - `blood_dsp_v1_gui_size`, `gui_pointer`, `gui_key`, `gui_build_canvas`, `gui_pop_midi`, `gui_set_frame_info`
  - File input (optional, `BLOOD_FILE_MAX_BYTES = 268435456`): `blood_dsp_v1_gui_file(shared, name, name_len, data, len)` returns > 0 when the plugin took the file; `blood_dsp_v1_gui_take_file_request(shared)` returns > 0 once after the editor asked for an open dialog. Native hosts reference them only when the plugin's manifest has `file_types`
  - Editor export (optional, `BLOOD_EXPORT_MAX_BYTES = 67108864`, `BLOOD_EXPORT_NAME_MAX = 255`): `blood_dsp_v1_gui_peek_export(shared, out_kind, out_name_len, out_len)` returns > 0 when the editor left clipboard text (`BLOOD_EXPORT_CLIPBOARD_TEXT`) or a file for the save dialog (`BLOOD_EXPORT_SAVE_FILE`); `blood_dsp_v1_gui_take_export(shared, name_dst, name_cap, dst, cap)` copies the suggested name and the bytes out and removes it (`BLOOD_ERR_OVERFLOW` when a buffer is too small). Native hosts reference them only when the plugin's manifest has `"editor_export": true`. In Blood: a Shared field `exports: blood_dsp_ui.export.ExportSlot`
  - State serial (every entry): `blood_dsp_v1_state_serial(shared)` returns a counter that moves when state outside the parameters changes; 0 always means parameters only and `BLOOD_STATE_SERIAL_UNKNOWN` (0xFFFFFFFF) means not counted. The web host copies editor state to the audio instance when it moves; CLAP calls `clap_host_state.mark_dirty` and direct VST3 `IComponentHandler2::setDirty`. In Blood: `blood_dsp_params.state.StateCell<T>` and `StateRev` fields on the Shared struct
  - Well-known Shared fields `gen-entry` drives: `status: blood_dsp_core.rt_status.RtStatus` (typed status word with a heartbeat, `running()`), `gate: blood_dsp_ui.frame.FrameGate` (skips building unchanged frames), `state_rev` / `StateCell` (above)
  - MIDI thru and observation in generated entries: `pub const MIDI_THRU: bool = true` in the plugin package copies every note, note choke, note expression, MIDI 1.0, MIDI 2.0 and SysEx input event to the output list unchanged before the hooks run. Audio hooks: `on_midi1(off, status, d1, d2)` (note-off carries its release velocity), `on_sysex(off, len)` with the bytes in the Audio field `sysex_in: Vec<u8>`, `on_thru_drop()` when the host's output list or SysEx arena was full. Direct VST3 gives such a plugin (no audio buses, note in and out) `IMidiMapping` and 2096 proxy parameters (id `0x4D430000 + channel * 131 + controller`; 128 channel pressure, 129 pitch bend, 130 program change), turned into `BLOOD_EVT_MIDI1` events at their sample offsets
  - Hardware MIDI bridge: `blood_dsp_v1_hw_sync_ports`, `hw_tick`, `hw_push_rx_sysex`, `hw_pop_tx_sysex`, `hw_get_selected_port`, `hw_pop_file_action`, `hw_apply_imported_syx`, `hw_build_export_syx`
- **`blood_dsp_a11y_v1.h`** — Pointer-free 80-byte `BloodA11yNodeV1` + `BloodA11yRoleV1` + `blood_dsp_v1_gui_build_a11y`.
- **`blood_rt_guard.h`** — Inline hardware FTZ/DAZ guard (`blood_ftz_enter`, `blood_ftz_leave`, `blood_ftz_read_raw`).

---

## 3. Web Runtime ES Modules (`shims/web/`)

| Module | Exports | Purpose |
| :--- | :--- | :--- |
| `runtime/blood-host.js` | `compileBloodWasm`, `createBloodPluginNode`, `canUseSabTransport` | Loads zero-import `wasm32-unknown` modules into an `AudioWorkletNode` with automatic SAB / `MessagePort` selection, parameter/state/MIDI/SysEx/transport methods, and `onRtStatus` / `onRtBlob` telemetry callbacks. |
| `runtime/blood-worklet.js` | `BloodAudioWorkletProcessor` | Zero-GC audio-thread worklet processor with `SharedArrayBuffer` seqlock `rt-blob` writer, `MessagePort` fallback, and trap guard. |
| `runtime/blood-canvas2d.js` | `BloodCanvas2DHost`, `BLOOD_DRAW_*`, `BLOOD_PTR_*`, `BLOOD_KEY_*`, `BLOOD_FILE_ACTION_*` | Replays all 22 `BloodDrawOpV1` opcodes at native `devicePixelRatio` (image assets load relative to `opts.assetBaseUrl`), dispatches pointer/keyboard/wheel events, syncs params/state/MIDI/SysEx/`.syx` files, and feeds `rt-blob` snapshots into the GUI WASM instance. |
| `runtime/blood-canvas2d.js` (file input) | `BLOOD_FILE_MAX_BYTES`, `normalizeFileTypes`, `fileNameAccepted`; `BloodCanvas2DHost` options `fileTypes`, `onFile(name, bytes, accepted)`; methods `deliverFile`, `openFileDialog`, getter `hasFileInput` | Drop on the canvas and the file picker for plugins that export `blood_dsp_v1_gui_file`. The page forwards accepted bytes to the audio instance with `node.sendFile(name, bytes)` (`blood-host.js`), which resolves to the audio side's answer. |
| `runtime/blood-a11y.js` | `BloodA11yOverlay` | Mounts a visually-hidden (visible on `:focus-visible`) semantic ARIA control tree (`role="slider"` / `role="checkbox"`, full keyboard nav, live WASM `param_format`, `aria-live="polite"` announcer) synchronized with `BloodCanvas2DHost`. |
| `wam2/blood-wam-module.js` & `blood-wam-processor.js` | `BloodWamModule`, `BloodWamProcessor` | Zero-GC WAM 2.0 plugin wrapper paired with auto-generated `descriptor.json`. |

---

## 4. `blood-dsp` CLI (`cli/blood_dsp/`)

Installed globally via `scripts/install.sh` (macOS/Linux) or `scripts/install.ps1` (Windows) as `blood-dsp` (or built directly as `build/bin/blood-dsp` inside a framework checkout via `cd cli/blood_dsp && blood build --release -o ../../build/bin/blood-dsp`). Zero Python required.

### Plugin Author Commands (No Repo Clone Required)

| Command | Purpose |
| :--- | :--- |
| `--version` (`-V`) | Prints the installed SDK version, Git ref, Blood target version, and SDK path. |
| `doctor [--json]` | Checks Blood `0.0.28`, Clang/MSVC (`BLOOD_CC`), `wasm-ld`, validators, Node, and platform tools (OS-aware on macOS, Linux, and Windows). |
| `update [--version <ref>]` | Updates an installed Blood DSP SDK & CLI to the latest release or specified Git tag/branch. |
| `new <name>` | Scaffolds a standalone zero-FFI pure-Blood plugin + starter unit tests (`--archetype fx\|synth\|midi-fx\|hw-editor`, `--gui`, `--dir`, `--sdk-tag`, `--sdk-branch`, `--workspace-deps`, `--emit-entry`, `--force`). |
| `bundle <path>` | Auto-generates the FFI entry crate (if needed) and builds bundles (`--formats clap,vst3,auv2,lv2,aax,wasm,wam2,wclap,standalone` — `vst3`/`auv2`/`au` alias `direct-vst3`/`direct-auv2`, `aax` is opt-in BYO-SDK via `BLOOD_AAX_SDK_DIR`/`--aax-sdk`, `--has-gui`, `--out-dir`, `--subtype`, `--core`). Defaults to 8 formats on macOS and 7 on Linux/Windows (`aax` excluded by default). |
| `lint-rt [paths...]` | Runs the Layer-4 static RT-safety linter on the given plugin path(s) (or all framework packages when omitted; supports `--self-test`). |
| `check` | Runs `blood check` in the current Blood plugin/workspace (or framework repo). |
| `test` | Runs `blood test --release` in the current Blood plugin/workspace (`-k`/`--filter`, or `--sanitizers` for ASan/TSan/UBSan). |
| `install <path>` | Installs `.clap`, `.vst3`, `.component`, and `.lv2` bundles from a file or `dist/` directory into the OS user plugin directories (and refreshes macOS `AudioComponentRegistrar`). |
| `validate <path>` | Runs installed host validators (`clap-validator`, `pluginval` L10, `sord_validate`) against bundles in a file or `dist/` directory. |
| `preview [dir\|--web <dist>]` | Launches the plugin's native standalone GUI (auto-bundling if missing) or serves a COOP/COEP WebAssembly AudioWorklet + Canvas2D + ARIA preview (`--port 8787`). |
| `watch [dir]` | Watches `.blood`, `plugin.json`, and `assets/` for edits, rebuilds with cached shims, and relaunches standalone GUI (or bumps `/__reload` with `--web`). |
| `serve [--plugin-dir <dir>\|--dir <dir>]` | Serves a consumer plugin web preview (with COOP/COEP headers, SDK fonts, and `/__reload` polling) or static site (`--host`, `--port`, `--open`). |
| `package` | Packages staged bundles (`--input-dir`, default `./dist`) into release installers (`--installer tarball\|pkg\|dmg\|deb\|inno`, `--out-dir`, `--name`, `--version`, `--sign-identity`, `--notarize-profile`) + `SHA256SUMS.txt` + SBOM `manifest.json` (auto-discovers Inno Setup 6 & 7 `ISCC.exe` on Windows). |
| `gen-entry` | Generates or verifies (`--check`) a standalone `<slug>_entry` C-ABI wrapper crate from a pure `caps: []` plugin + `plugin.json`. |
| `gen-meta` | Emits C profile headers, AAX companion headers (`--emit-aax-header`), PeTE Avid `PageTables` XML (`--emit-aax-pagetable`), LV2 `.ttl` files (`ui:CocoaUI`/`ui:X11UI`/`ui:WindowsUI`), CLAP `.bdsp-preset` files, or WAM 2.0 bundles from `plugin.json` (`--check` for drift detection). |
| `icons` | Generates `.icns`, Windows `.ico`/`.rc`, Linux `.desktop` + hicolor icons, VST3 1×/2× snapshots, macOS `.app`, and WAM 2.0 thumbnails purely in Blood. |
| `embed-fonts` / `embed-assets` | Generates `blood_default_fonts.h` (SIL OFL fonts) or per-plugin `blood_plugin_assets.h` (embedded images, fonts, `file_types`). |
| `auv3` | Builds signed macOS AUv3 `.appex` + host `.app`, or real **iOS/iPadOS `arm64` AUv3** with `--ios` (`--sdk iphoneos\|iphonesimulator`, `--min-ios 17.4`, `--no-canvas`). |
| `direct-vst3` / `direct-auv2` / `direct-aax` / `wclap` | Builds Phase-2 zero-C++ Direct C11 VST3/AUv2, opt-in BYO-SDK Pro Tools AAX (macOS/Windows x64), or freestanding zero-import WCLAP32 bundles. |

### Framework Repo & Reference Portfolio Commands

Run inside a cloned `blood-dsp` checkout (see [Framework Development Guide](framework-development.md)):

| Command | Purpose |
| :--- | :--- |
| `build [--web]` | Builds all reference native plugin bundles (and optional WAM 2.0 / WCLAP32 web targets). |
| `install` / `uninstall` | Installs/removes all reference bundles in `~/Library/Audio/Plug-Ins/` (when invoked without a path). |
| `preview [<plugin>\|--web]` | Launches a reference standalone GUI app or serves the 16-plugin WebAssembly playground. |
| `pages` | Builds the self-contained static GitHub Pages playground bundle (`--out-dir`, `--site-url`). |
| `screenshots` | Captures headless 2× Retina Metal GPU PNG snapshots for the reference GUI plugins (`--out-dir`/`--out`, `--scale`). |
| `validate` | Runs `clap-validator`, `pluginval` L10, `auval -strict`, `sord_validate`, and `lv2lint` across the reference bundles (when invoked without a path). |
| `bench` | Runs the pure-Blood portfolio audio quality, loudness, T60, and CPU benchmark suite (`--plugin`, `--markdown`, `--json`). |
| `rack-tables [--check]` | Regenerates or verifies `examples/rack/` tables from `docs/design/rack/rack_catalogue.json`. |
