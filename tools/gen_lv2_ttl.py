#!/usr/bin/env python3
"""Blood DSP — Deterministic LV2 .ttl Manifest & Plugin Descriptor Generator (M1/M2).

Generates `manifest.ttl` and `<slug>.ttl` directly from declarative plugin metadata
matching `shims/include/blood_plugin_profile.h` and `shims/lv2/lv2_adapter.c`.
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


PLUGINS = {
    "gain": {
        "uri": "https://helge.audio/plugins/blood-dsp-gain",
        "lv2_class": "lv2:AmplifierPlugin",
        "name": "Blood DSP Gain",
        "comment": "Blood DSP stereo gain reference plugin compiled with Blood 0.0.26",
        "has_audio_in": True,
        "ttl": "gain.ttl",
        "params": [
            ("gain", "Gain", 1.0, 0.0, 2.0, []),
            ("enabled", "Enabled", 1.0, 0.0, 1.0, ["lv2:toggled", "DESIGNATION:lv2:enabled"]),
        ],
    },
    "reverberb": {
        "uri": "https://helge.audio/plugins/blood-dsp-reverberb",
        "lv2_class": "lv2:ReverbPlugin",
        "name": "Blood DSP Reverberb",
        "comment": "Morphing 3-bank Dattorro plate reverb written in Blood 0.0.26",
        "has_audio_in": True,
        "ttl": "reverberb.ttl",
        "params": _reverberb_params(),
    },
    "threeohthree": {
        "uri": "https://helge.audio/plugins/blood-dsp-threeohthree",
        "lv2_class": "lv2:InstrumentPlugin",
        "name": "Blood DSP ThreeOhThree",
        "comment": "TB-303 acid bassline synthesizer and 16-step sequencer written in Blood 0.0.26",
        "has_audio_in": False,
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
    },
}


def generate_manifest_ttl(meta: dict, binary_name: str) -> str:
    return f"""@prefix lv2:  <http://lv2plug.in/ns/lv2core#> .
@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .

<{meta['uri']}>
    a lv2:Plugin ,
      {meta['lv2_class']} ;
    lv2:binary <{binary_name}> ;
    rdfs:seeAlso <{meta['ttl']}> .
"""


def generate_plugin_ttl(meta: dict) -> str:
    uri = meta["uri"]
    ports = []
    idx = 0

    if meta["has_audio_in"]:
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

    groups = ""
    main_in_prop = ""
    out_source = ""
    if meta["has_audio_in"]:
        groups = f"""<{uri}#in>
    a pg:StereoGroup ,
      pg:InputGroup ;
    lv2:name "Stereo Input" ;
    lv2:symbol "in" .

"""
        main_in_prop = f"    pg:mainInput <{uri}#in> ;\n"
        out_source = f" ;\n    pg:source <{uri}#in>"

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

{groups}<{uri}#out>
    a pg:StereoGroup ,
      pg:OutputGroup ;
    lv2:name "Stereo Output" ;
    lv2:symbol "out"{out_source} .

<https://helge.audio/projects/blood-dsp>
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
{main_in_prop}    pg:mainOutput <{uri}#out> ;
    lv2:port
{ports_block} .
"""


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate LV2 manifest.ttl and plugin TTL")
    ap.add_argument("--plugin", choices=sorted(PLUGINS.keys()), default="gain", help="Plugin profile")
    ap.add_argument("--out-dir", required=True, help="Output .lv2 bundle directory")
    ap.add_argument("--binary", required=True, help="LV2 binary filename inside bundle")
    args = ap.parse_args()

    meta = PLUGINS[args.plugin]
    os.makedirs(args.out_dir, exist_ok=True)
    with open(os.path.join(args.out_dir, "manifest.ttl"), "w", encoding="utf-8") as f:
        f.write(generate_manifest_ttl(meta, args.binary))
    with open(os.path.join(args.out_dir, meta["ttl"]), "w", encoding="utf-8") as f:
        f.write(generate_plugin_ttl(meta))
    print(f"[OK] Generated LV2 TTL manifests for {args.plugin} in {args.out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
