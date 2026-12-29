#!/usr/bin/env python3
"""Blood DSP — Deterministic LV2 .ttl Manifest & Plugin Descriptor Generator (M1/M2/M3).

Generates `manifest.ttl` and 1..N `<slug>.ttl` files directly from declarative plugin
metadata matching `shims/include/blood_plugin_profile.h` and `shims/lv2/lv2_adapter.c`.
"""

import argparse
import os
import sys


def _reverberb_params():
    params = [
        ("mix", "Mix", 0.35, 0.0, 1.0, []),
        ("output_gain", "Output Gain", 0.0, -30.0, 12.0, []),
        ("morph", "Morph", 0.0, 0.0, 1.0, []),
    ]
    bank_specs = [
        ("decay", "Decay", 0.5, 0.0, 1.0),
        ("damping", "Damping", 0.3, 0.0, 1.0),
        ("predelay", "Predelay", 10.0, 0.0, 250.0),
        ("low_cut", "Low Cut", 250.0, 20.0, 1000.0),
        ("diffusion", "Diffusion", 0.75, 0.0, 1.0),
        ("mod_depth", "Mod Depth", 0.25, 0.0, 1.0),
        ("mod_rate", "Mod Rate", 0.9, 0.01, 8.0),
        ("width", "Width", 1.0, 0.0, 2.0),
        ("input_high_cut", "Input High Cut", 10000.0, 1000.0, 20000.0),
        ("freeze", "Freeze", 0.0, 0.0, 1.0),
        ("size", "Size", 1.0, 0.5, 2.0),
    ]
    for pfx, grp in [("a", "Bank A"), ("b", "Bank B"), ("c", "Bank C")]:
        for sym, name, d, lo, hi in bank_specs:
            params.append((f"{pfx}_{sym}", f"{grp} {name}", d, lo, hi, []))
    return params


PATHOGEN_FX_META = {
    "uri": "https://helge.audio/plugins/blood-dsp-pathogen-fx",
    "lv2_class": "lv2:MultiEQPlugin",
    "name": "Blood DSP Pathogen FX",
    "comment": "4->2 46.875 kHz 7-unit multi-FX with stereo sidechain written in Blood 0.0.26",
    "audio_in_buses": 2,
    "audio_out_buses": 1,
    "ttl": "pathogen_fx.ttl",
    "params": [
        ("unit", "Unit", 0.0, 0.0, 6.0, ["lv2:integer"]),
        ("mix", "Mix", 0.5, 0.0, 1.0, []),
        ("chorus_delay", "Chorus Delay", 32.0, 0.0, 127.0, ["lv2:integer"]),
        ("chorus_depth", "Chorus Depth", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("chorus_rate", "Chorus Rate", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("chorus_feedback", "Chorus Feedback", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("chorus_shape", "Chorus Shape", 1.0, 0.0, 67.0, ["lv2:integer"]),
        ("reverb_room", "Reverb Room", 0.0, 0.0, 3.0, ["lv2:integer"]),
        ("reverb_mode", "Reverb Mode", 2.0, 2.0, 4.0, ["lv2:integer"]),
        ("reverb_decay", "Reverb Decay", 102.0, 0.0, 127.0, ["lv2:integer"]),
        ("reverb_damping", "Reverb Damping", 0.0, 0.0, 127.0, ["lv2:integer"]),
        ("reverb_send", "Reverb Send", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("reverb_delay_time", "Reverb Delay Time", 0.0, 0.0, 127.0, ["lv2:integer"]),
        ("reverb_feedback", "Reverb Feedback", 0.0, 0.0, 127.0, ["lv2:integer"]),
        ("reverb_colour", "Reverb Colour", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("delay_mode", "Delay Mode", 1.0, 0.0, 25.0, ["lv2:integer"]),
        ("delay_time", "Delay Time", 32.0, 0.0, 127.0, ["lv2:integer"]),
        ("delay_sync", "Delay Sync", 0.0, 0.0, 16.0, ["lv2:integer"]),
        ("delay_feedback", "Delay Feedback", 0.0, 0.0, 127.0, ["lv2:integer"]),
        ("delay_mod_rate", "Delay Mod Rate", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("delay_mod_depth", "Delay Mod Depth", 0.0, 0.0, 127.0, ["lv2:integer"]),
        ("delay_tone", "Delay Tone", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("fallback_tempo", "Fallback Tempo", 120.0, 30.0, 300.0, []),
        ("phaser_mix", "Phaser Mix", 0.0, 0.0, 127.0, ["lv2:integer"]),
        ("phaser_rate", "Phaser Rate", 36.0, 0.0, 127.0, ["lv2:integer"]),
        ("phaser_depth", "Phaser Depth", 48.0, 0.0, 127.0, ["lv2:integer"]),
        ("phaser_centre", "Phaser Centre", 112.0, 0.0, 127.0, ["lv2:integer"]),
        ("phaser_feedback", "Phaser Feedback", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("phaser_spread", "Phaser Spread", 127.0, 0.0, 127.0, ["lv2:integer"]),
        ("distortion_curve", "Distortion Type", 0.0, 0.0, 11.0, ["lv2:integer"]),
        ("distortion_amount", "Distortion Intensity", 0.0, 0.0, 127.0, ["lv2:integer"]),
        ("ring_mod_amount", "Ring Mod Amount", 0.0, 0.0, 127.0, ["lv2:integer"]),
        ("ring_mod_source", "Ring Mod Source", 4.0, 0.0, 5.0, ["lv2:integer"]),
        ("analog_boost_intensity", "Analog Boost Intensity", 0.0, 0.0, 127.0, ["lv2:integer"]),
        ("analog_boost_tune", "Analog Boost Tune", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("low_eq_gain", "Low EQ Gain", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("low_eq_frequency", "Low EQ Frequency", 43.0, 0.0, 127.0, ["lv2:integer"]),
        ("mid_eq_gain", "Mid EQ Gain", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("mid_eq_frequency", "Mid EQ Frequency", 71.0, 0.0, 127.0, ["lv2:integer"]),
        ("mid_eq_q", "Mid EQ Q", 51.0, 0.0, 127.0, ["lv2:integer"]),
        ("high_eq_gain", "High EQ Gain", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("high_eq_frequency", "High EQ Frequency", 85.0, 0.0, 127.0, ["lv2:integer"]),
        ("delay_mod_shape", "Delay LFO Shape", 0.0, 0.0, 5.0, ["lv2:integer"]),
        ("phaser_stages", "Phaser Stages", 3.0, 0.0, 6.0, ["lv2:integer"]),
    ],
}

PATHOGEN_ARP_META = {
    "uri": "https://helge.audio/plugins/blood-dsp-pathogen-arp",
    "lv2_class": "lv2:UtilityPlugin",
    "name": "Blood DSP Pathogen ARP",
    "comment": "0->0 64-pattern MIDI arpeggiator note effect written in Blood 0.0.26",
    "audio_in_buses": 0,
    "audio_out_buses": 0,
    "ttl": "pathogen_arp.ttl",
    "params": [
        ("mode", "Mode", 1.0, 0.0, 6.0, ["lv2:integer"]),
        ("pattern", "Pattern", 0.0, 0.0, 63.0, ["lv2:integer"]),
        ("octaves", "Octaves", 0.0, 0.0, 3.0, ["lv2:integer"]),
        ("hold", "Hold", 0.0, 0.0, 1.0, ["lv2:toggled"]),
        ("note_length", "Note Length", 64.0, 0.0, 127.0, ["lv2:integer"]),
        ("swing", "Swing", 0.0, 0.0, 127.0, ["lv2:integer"]),
        ("clock", "Clock", 4.0, 0.0, 17.0, ["lv2:integer"]),
        ("fallback_tempo", "Fallback Tempo", 120.0, 30.0, 300.0, []),
    ],
}

BUNDLES = {
    "gain": [{
        "uri": "https://helge.audio/plugins/blood-dsp-gain",
        "lv2_class": "lv2:AmplifierPlugin",
        "name": "Blood DSP Gain",
        "comment": "Blood DSP stereo gain reference plugin compiled with Blood 0.0.26",
        "audio_in_buses": 1,
        "audio_out_buses": 1,
        "ttl": "gain.ttl",
        "params": [
            ("gain", "Gain", 1.0, 0.0, 2.0, []),
            ("enabled", "Enabled", 1.0, 0.0, 1.0, ["lv2:toggled", "DESIGNATION:lv2:enabled"]),
        ],
    }],
    "reverberb": [{
        "uri": "https://helge.audio/plugins/blood-dsp-reverberb",
        "lv2_class": "lv2:ReverbPlugin",
        "name": "Blood DSP Reverberb",
        "comment": "Morphing 3-bank Dattorro plate reverb written in Blood 0.0.26",
        "audio_in_buses": 1,
        "audio_out_buses": 1,
        "ttl": "reverberb.ttl",
        "params": _reverberb_params(),
    }],
    "threeohthree": [{
        "uri": "https://helge.audio/plugins/blood-dsp-threeohthree",
        "lv2_class": "lv2:InstrumentPlugin",
        "name": "Blood DSP ThreeOhThree",
        "comment": "TB-303 acid bassline synthesizer and 16-step sequencer written in Blood 0.0.26",
        "audio_in_buses": 0,
        "audio_out_buses": 1,
        "ttl": "threeohthree.ttl",
        "params": [
            ("waveform", "Waveform", 0.0, 0.0, 1.0, ["lv2:toggled"]),
            ("tuning", "Tuning", 0.0, -7.0, 7.0, []),
            ("cutoff", "Cutoff", 800.0, 200.0, 2400.0, []),
            ("resonance", "Resonance", 0.0, 0.0, 100.0, []),
            ("env_mod", "Env Mod", 50.0, 0.0, 100.0, []),
            ("decay", "Decay", 400.0, 200.0, 2000.0, []),
            ("accent", "Accent", 50.0, 0.0, 100.0, []),
            ("volume", "Volume", -6.0, -60.0, 6.0, []),
            ("tempo", "Tempo", 120.0, 40.0, 300.0, []),
            ("tempo_sync", "Tempo Sync", 1.0, 0.0, 1.0, ["lv2:toggled"]),
            ("run", "Run", 1.0, 0.0, 1.0, ["lv2:toggled"]),
            ("slide_time", "Slide Time", 22.0, 5.0, 100.0, []),
        ],
    }],
    "pathogen-suite": [PATHOGEN_FX_META, PATHOGEN_ARP_META],
    "nineohnine": [{
        "uri": "https://helge.audio/plugins/blood-dsp-nineohnine",
        "lv2_class": "lv2:InstrumentPlugin",
        "name": "Blood DSP NineOhNine",
        "comment": "0->12 multi-out procedural TR-909 drum machine and 48-pattern sequencer written in Blood 0.0.26",
        "audio_in_buses": 0,
        "audio_out_buses": 11,
        "aux_out_ports": [
            ("out_bd", "BD Out"),
            ("out_sd", "SD Out"),
            ("out_lt", "LT Out"),
            ("out_mt", "MT Out"),
            ("out_ht", "HT Out"),
            ("out_rs", "RS Out"),
            ("out_cp", "CP Out"),
            ("out_hh", "HH Out"),
            ("out_cr", "CR Out"),
            ("out_rd", "RD Out"),
        ],
        "ttl": "nineohnine.ttl",
        "params": [
            ("total_accent", "Total Accent", 0.5, 0.0, 1.0, []),
            ("bd_tune", "BD Tune", 0.5, 0.0, 1.0, []),
            ("bd_level", "BD Level", 0.75, 0.0, 1.0, []),
            ("bd_attack", "BD Attack", 0.5, 0.0, 1.0, []),
            ("bd_decay", "BD Decay", 0.5, 0.0, 1.0, []),
            ("sd_tune", "SD Tune", 0.5, 0.0, 1.0, []),
            ("sd_level", "SD Level", 0.75, 0.0, 1.0, []),
            ("sd_tone", "SD Tone", 0.5, 0.0, 1.0, []),
            ("sd_snappy", "SD Snappy", 0.5, 0.0, 1.0, []),
            ("lt_tune", "LT Tune", 0.5, 0.0, 1.0, []),
            ("lt_level", "LT Level", 0.75, 0.0, 1.0, []),
            ("lt_decay", "LT Decay", 0.5, 0.0, 1.0, []),
            ("mt_tune", "MT Tune", 0.5, 0.0, 1.0, []),
            ("mt_level", "MT Level", 0.75, 0.0, 1.0, []),
            ("mt_decay", "MT Decay", 0.5, 0.0, 1.0, []),
            ("ht_tune", "HT Tune", 0.5, 0.0, 1.0, []),
            ("ht_level", "HT Level", 0.75, 0.0, 1.0, []),
            ("ht_decay", "HT Decay", 0.5, 0.0, 1.0, []),
            ("rs_level", "RS Level", 0.75, 0.0, 1.0, []),
            ("cp_level", "CP Level", 0.75, 0.0, 1.0, []),
            ("hh_level", "HH Level", 0.75, 0.0, 1.0, []),
            ("ch_decay", "CH Decay", 0.35, 0.0, 1.0, []),
            ("oh_decay", "OH Decay", 0.6, 0.0, 1.0, []),
            ("cr_level", "CR Level", 0.75, 0.0, 1.0, []),
            ("rd_level", "RD Level", 0.75, 0.0, 1.0, []),
            ("cr_tune", "CR Tune", 0.5, 0.0, 1.0, []),
            ("rd_tune", "RD Tune", 0.5, 0.0, 1.0, []),
            ("volume", "Volume", 0.7, 0.0, 1.0, []),
            ("bd_pitch", "BD Pitch", 0.5, 0.0, 1.0, []),
            ("bd_depth", "BD Depth", 0.5, 0.0, 1.0, []),
            ("bd_drive", "BD Drive", 0.0, 0.0, 1.0, []),
            ("sd_decay", "SD Decay", 0.5, 0.0, 1.0, []),
            ("sd_depth", "SD Depth", 0.5, 0.0, 1.0, []),
            ("sd_snap_decay", "SD Snap Decay", 0.5, 0.0, 1.0, []),
            ("lt_depth", "LT Depth", 0.5, 0.0, 1.0, []),
            ("lt_bend", "LT Bend", 0.5, 0.0, 1.0, []),
            ("lt_tone", "LT Tone", 0.5, 0.0, 1.0, []),
            ("mt_depth", "MT Depth", 0.5, 0.0, 1.0, []),
            ("mt_bend", "MT Bend", 0.5, 0.0, 1.0, []),
            ("mt_tone", "MT Tone", 0.5, 0.0, 1.0, []),
            ("ht_depth", "HT Depth", 0.5, 0.0, 1.0, []),
            ("ht_bend", "HT Bend", 0.5, 0.0, 1.0, []),
            ("ht_tone", "HT Tone", 0.5, 0.0, 1.0, []),
            ("rs_tune", "RS Tune", 0.5, 0.0, 1.0, []),
            ("rs_decay", "RS Decay", 0.5, 0.0, 1.0, []),
            ("cp_tune", "CP Tune", 0.5, 0.0, 1.0, []),
            ("cp_tail", "CP Tail", 0.5, 0.0, 1.0, []),
            ("hh_tune", "HH Tune", 0.5, 0.0, 1.0, []),
            ("hh_tone", "HH Tone", 0.5, 0.0, 1.0, []),
            ("cr_decay", "CR Decay", 1.0, 0.0, 1.0, []),
            ("rd_decay", "RD Decay", 1.0, 0.0, 1.0, []),
            ("mode", "Mode", 1.0, 0.0, 1.0, ["lv2:toggled"]),
            ("run", "Run", 0.0, 0.0, 1.0, ["lv2:toggled"]),
            ("pattern", "Pattern", 0.0, 0.0, 47.0, ["lv2:integer"]),
            ("play_mode", "Play Mode", 0.0, 0.0, 2.0, ["lv2:integer"]),
            ("int_seq", "Internal Seq", 1.0, 0.0, 1.0, ["lv2:toggled"]),
            ("host_sync", "Host Sync", 1.0, 0.0, 1.0, ["lv2:toggled"]),
            ("tempo", "Tempo", 120.0, 37.0, 290.0, []),
            ("duck_amount", "Duck Amount", 0.0, 0.0, 1.0, []),
            ("duck_release", "Duck Release", 0.5, 0.0, 1.0, []),
            ("delay_hh", "Delay HH", 0.0, 0.0, 1.0, []),
            ("delay_cp", "Delay CP", 0.0, 0.0, 1.0, []),
            ("delay_rd", "Delay RD", 0.0, 0.0, 1.0, []),
            ("delay_time", "Delay Time", 3.0, 0.0, 4.0, ["lv2:integer"]),
            ("delay_feedback", "Delay Feedback", 0.35, 0.0, 1.0, []),
            ("delay_tone", "Delay Tone", 0.5, 0.0, 1.0, []),
            ("comp_amount", "Comp Amount", 0.0, 0.0, 1.0, []),
            ("drive", "Drive", 0.0, 0.0, 1.0, []),
            ("outputs", "Outputs", 0.0, 0.0, 1.0, ["lv2:toggled"]),
            ("kit", "Kit", 0.0, 0.0, 5.0, ["lv2:integer"]),
        ],
    }],
    "spectral-afterimage": [{
        "uri": "https://helge.audio/plugins/blood-dsp-spectral-afterimage",
        "lv2_class": "lv2:SpectralPlugin",
        "name": "Blood DSP Spectral Afterimage",
        "comment": "2->2 / 1->1 SIMD STFT spectral freeze, warp, and formant afterimage written in Blood 0.0.26",
        "audio_in_buses": 1,
        "audio_out_buses": 1,
        "ttl": "spectral_afterimage.ttl",
        "params": [
            ("memory", "Memory", 3.0, 0.1, 12.0, []),
            ("bend", "Bend", 0.15, -1.0, 1.0, []),
            ("pivot", "Pivot", 110.0, 40.0, 2000.0, []),
            ("evolution_mode", "Evolution Mode", 1.0, 0.0, 1.0, ["lv2:toggled"]),
            ("evolution_time", "Evolution Time", 0.75, 0.02, 6.0, []),
            ("body_amount", "Body Amount", 0.0, 0.0, 1.0, []),
            ("body_target", "Body Target", 1.0, 0.0, 3.0, ["lv2:integer"]),
            ("capture_mode", "Capture Mode", 1.0, 0.0, 1.0, ["lv2:toggled"]),
            ("onset_sens", "Onset Sensitivity", 0.5, 0.0, 1.0, []),
            ("hold", "Hold", 0.0, 0.0, 1.0, ["lv2:toggled"]),
            ("low_anchor", "Low Anchor", 1.0, 0.0, 1.0, ["lv2:toggled"]),
            ("anchor_cutoff", "Anchor Cutoff", 100.0, 40.0, 400.0, []),
            ("mix", "Mix", 0.35, 0.0, 1.0, []),
            ("output", "Output", -6.0, -24.0, 12.0, []),
            ("enabled", "Enabled", 1.0, 0.0, 1.0, ["lv2:toggled", "DESIGNATION:lv2:enabled"]),
        ],
    }],
}


def generate_manifest_ttl(metas: list, binary_name: str) -> str:
    entries = []
    for meta in metas:
        entries.append(f"""<{meta['uri']}>
    a lv2:Plugin ,
      {meta['lv2_class']} ;
    lv2:binary <{binary_name}> ;
    rdfs:seeAlso <{meta['ttl']}> .""")
    return "@prefix lv2:  <http://lv2plug.in/ns/lv2core#> .\n@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .\n\n" + "\n\n".join(entries) + "\n"


def generate_plugin_ttl(meta: dict) -> str:
    uri = meta["uri"]
    ports = []
    idx = 0

    if meta["audio_in_buses"] >= 1:
        ports.append(f"""    [
        a lv2:AudioPort ,
          lv2:InputPort ;
        lv2:index {idx} ;
        lv2:symbol "in_l" ;
        lv2:name "Input Left" ;
        pg:group <{uri}#in> ;
        lv2:designation pg:left ;
    ]""")
        idx += 1
        ports.append(f"""    [
        a lv2:AudioPort ,
          lv2:InputPort ;
        lv2:index {idx} ;
        lv2:symbol "in_r" ;
        lv2:name "Input Right" ;
        pg:group <{uri}#in> ;
        lv2:designation pg:right ;
    ]""")
        idx += 1

    if meta["audio_in_buses"] >= 2:
        ports.append(f"""    [
        a lv2:AudioPort ,
          lv2:InputPort ;
        lv2:index {idx} ;
        lv2:symbol "sc_l" ;
        lv2:name "Sidechain Left" ;
        lv2:portProperty lv2:isSideChain ,
                         lv2:connectionOptional ;
        pg:group <{uri}#sidechain> ;
        lv2:designation pg:left ;
    ]""")
        idx += 1
        ports.append(f"""    [
        a lv2:AudioPort ,
          lv2:InputPort ;
        lv2:index {idx} ;
        lv2:symbol "sc_r" ;
        lv2:name "Sidechain Right" ;
        lv2:portProperty lv2:isSideChain ,
                         lv2:connectionOptional ;
        pg:group <{uri}#sidechain> ;
        lv2:designation pg:right ;
    ]""")
        idx += 1

    if meta["audio_out_buses"] >= 1:
        ports.append(f"""    [
        a lv2:AudioPort ,
          lv2:OutputPort ;
        lv2:index {idx} ;
        lv2:symbol "out_l" ;
        lv2:name "Output Left" ;
        pg:group <{uri}#out> ;
        lv2:designation pg:left ;
    ]""")
        idx += 1
        ports.append(f"""    [
        a lv2:AudioPort ,
          lv2:OutputPort ;
        lv2:index {idx} ;
        lv2:symbol "out_r" ;
        lv2:name "Output Right" ;
        pg:group <{uri}#out> ;
        lv2:designation pg:right ;
    ]""")
        idx += 1

    for aux_sym, aux_name in meta.get("aux_out_ports", []):
        ports.append(f"""    [
        a lv2:AudioPort ,
          lv2:OutputPort ;
        lv2:index {idx} ;
        lv2:symbol "{aux_sym}" ;
        lv2:name "{aux_name}" ;
        lv2:portProperty lv2:connectionOptional ;
        pg:group <{uri}#{aux_sym}> ;
        lv2:designation pg:center ;
    ]""")
        idx += 1

    ports.append(f"""    [
        a atom:AtomPort ,
          lv2:InputPort ;
        lv2:index {idx} ;
        lv2:symbol "events_in" ;
        lv2:name "Events In" ;
        atom:bufferType atom:Sequence ;
        atom:supports midi:MidiEvent ;
        rsz:minimumSize 8192 ;
    ]""")
    idx += 1

    ports.append(f"""    [
        a atom:AtomPort ,
          lv2:OutputPort ;
        lv2:index {idx} ;
        lv2:symbol "events_out" ;
        lv2:name "Events Out" ;
        atom:bufferType atom:Sequence ;
        atom:supports midi:MidiEvent ;
        rsz:minimumSize 8192 ;
    ]""")
    idx += 1

    ports.append(f"""    [
        a lv2:ControlPort ,
          lv2:OutputPort ;
        lv2:index {idx} ;
        lv2:symbol "latency" ;
        lv2:name "Latency" ;
        lv2:designation lv2:latency ;
        lv2:portProperty lv2:reportsLatency ,
                         lv2:integer ;
        lv2:default 0 ;
        lv2:minimum 0 ;
        lv2:maximum 65536 ;
    ]""")
    idx += 1

    for sym, name, default, lo, hi, extra in meta["params"]:
        lines = [
            "    [",
            "        a lv2:ControlPort ,",
            "          lv2:InputPort ;",
            f"        lv2:index {idx} ;",
            f'        lv2:symbol "{sym}" ;',
            f'        lv2:name "{name}" ;',
        ]
        props = []
        for item in extra:
            if item.startswith("DESIGNATION:"):
                lines.append(f"        lv2:designation {item.split(':', 1)[1]} ;")
            else:
                props.append(item)
        if props:
            lines.append("        lv2:portProperty " + " , ".join(props) + " ;")
        lines.append(f"        lv2:default {default} ;")
        lines.append(f"        lv2:minimum {lo} ;")
        lines.append(f"        lv2:maximum {hi} ;")
        lines.append("    ]")
        ports.append("\n".join(lines))
        idx += 1

    ports.append(f"""    [
        a lv2:ControlPort ,
          lv2:InputPort ;
        lv2:index {idx} ;
        lv2:symbol "freewheel" ;
        lv2:name "Freewheel" ;
        lv2:designation lv2:freeWheeling ;
        lv2:portProperty lv2:toggled ,
                         lv2:connectionOptional ;
        lv2:default 0.0 ;
        lv2:minimum 0.0 ;
        lv2:maximum 1.0 ;
    ]""")

    groups = []
    bus_props = []
    if meta["audio_in_buses"] >= 1:
        groups.append(f"""<{uri}#in>
    a pg:StereoGroup ,
      pg:InputGroup ;
    lv2:name "Stereo Input" ;
    lv2:symbol "in" .""")
        bus_props.append(f"    pg:mainInput <{uri}#in> ;")
    if meta["audio_in_buses"] >= 2:
        groups.append(f"""<{uri}#sidechain>
    a pg:StereoGroup ,
      pg:InputGroup ;
    lv2:name "Stereo Sidechain" ;
    lv2:symbol "sidechain" ;
    pg:sideChainOf <{uri}#in> .""")
    if meta["audio_out_buses"] >= 1:
        src = f" ;\n    pg:source <{uri}#in>" if meta["audio_in_buses"] >= 1 else ""
        groups.append(f"""<{uri}#out>
    a pg:StereoGroup ,
      pg:OutputGroup ;
    lv2:name "Stereo Output" ;
    lv2:symbol "out"{src} .""")
        bus_props.append(f"    pg:mainOutput <{uri}#out> ;")
    for aux_sym, aux_name in meta.get("aux_out_ports", []):
        groups.append(f"""<{uri}#{aux_sym}>
    a pg:MonoGroup ,
      pg:OutputGroup ;
    lv2:name "{aux_name}" ;
    lv2:symbol "{aux_sym}" .""")

    groups_block = ("\n\n".join(groups) + "\n\n") if groups else ""
    bus_props_block = ("\n".join(bus_props) + "\n") if bus_props else ""
    ports_block = " ,\n".join(ports)

    return f"""@prefix atom:  <http://lv2plug.in/ns/ext/atom#> .
@prefix bufsz: <http://lv2plug.in/ns/ext/buf-size#> .
@prefix doap:  <http://usefulinc.com/ns/doap#> .
@prefix foaf:  <http://xmlns.com/foaf/0.1/> .
@prefix lv2:   <http://lv2plug.in/ns/lv2core#> .
@prefix midi:  <http://lv2plug.in/ns/ext/midi#> .
@prefix opts:  <http://lv2plug.in/ns/ext/options#> .
@prefix pg:    <http://lv2plug.in/ns/ext/port-groups#> .
@prefix rdfs:  <http://www.w3.org/2000/01/rdf-schema#> .
@prefix rsz:   <http://lv2plug.in/ns/ext/resize-port#> .
@prefix state: <http://lv2plug.in/ns/ext/state#> .
@prefix urid:  <http://lv2plug.in/ns/ext/urid#> .

{groups_block}<https://helge.audio/projects/blood-dsp>
    a doap:Project ;
    doap:name "Blood DSP" ;
    doap:license <https://spdx.org/licenses/MIT> ;
    doap:maintainer [
        a foaf:Person ;
        foaf:name "Helge Sverre" ;
        foaf:homepage <https://github.com/HelgeSverre/blood-dsp> ;
        foaf:mbox <mailto:helge@helgesverre.com> ;
    ] .

<{uri}>
    a lv2:Plugin ,
      {meta['lv2_class']} ;
    lv2:project <https://helge.audio/projects/blood-dsp> ;
    doap:name "{meta['name']}" ;
    doap:license <https://spdx.org/licenses/MIT> ;
    lv2:minorVersion 2 ;
    lv2:microVersion 0 ;
    rdfs:comment "{meta['comment']}" ;
    lv2:requiredFeature urid:map ;
    lv2:optionalFeature lv2:hardRTCapable ,
                        opts:options ;
    opts:supportedOption bufsz:maxBlockLength ;
    lv2:extensionData state:interface ;
{bus_props_block}    lv2:port
{ports_block} .
"""


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate LV2 manifest.ttl and plugin TTLs")
    ap.add_argument("--plugin", choices=sorted(BUNDLES.keys()), default="gain", help="Plugin or suite profile")
    ap.add_argument("--out-dir", required=True, help="Output .lv2 bundle directory")
    ap.add_argument("--binary", required=True, help="LV2 binary filename inside bundle")
    args = ap.parse_args()

    metas = BUNDLES[args.plugin]
    os.makedirs(args.out_dir, exist_ok=True)
    with open(os.path.join(args.out_dir, "manifest.ttl"), "w", encoding="utf-8") as f:
        f.write(generate_manifest_ttl(metas, args.binary))
    for meta in metas:
        with open(os.path.join(args.out_dir, meta["ttl"]), "w", encoding="utf-8") as f:
            f.write(generate_plugin_ttl(meta))
    print(f"[OK] Generated LV2 TTL manifests for {args.plugin} ({len(metas)} plugin(s)) in {args.out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
