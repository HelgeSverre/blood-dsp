#!/usr/bin/env python3
"""Blood DSP — Deterministic LV2 .ttl Manifest & Plugin Descriptor Generator (M1).

Generates `manifest.ttl` and `gain.ttl` directly from declarative plugin metadata
so `.ttl` files are never hand-maintained and always stay in lockstep with
`shims/lv2/lv2_adapter.c` and `examples/gain`.
"""

import argparse
import os
import sys

PLUGIN_URI = "https://helge.audio/plugins/blood-dsp-gain"


def generate_manifest_ttl(binary_name: str, ttl_name: str) -> str:
    return f"""@prefix lv2:  <http://lv2plug.in/ns/lv2core#> .
@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .

<{PLUGIN_URI}>
    a lv2:Plugin ,
      lv2:AmplifierPlugin ;
    lv2:binary <{binary_name}> ;
    rdfs:seeAlso <{ttl_name}> .
"""


def generate_plugin_ttl() -> str:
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

<{PLUGIN_URI}#in>
    a pg:StereoGroup ,
      pg:InputGroup ;
    lv2:name "Stereo Input" ;
    lv2:symbol "in" .

<{PLUGIN_URI}#out>
    a pg:StereoGroup ,
      pg:OutputGroup ;
    lv2:name "Stereo Output" ;
    lv2:symbol "out" ;
    pg:source <{PLUGIN_URI}#in> .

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

<{PLUGIN_URI}>
    a lv2:Plugin ,
      lv2:AmplifierPlugin ;
    lv2:project <https://helge.audio/projects/blood-dsp> ;
    doap:name "Blood DSP Gain" ;
    doap:license <https://spdx.org/licenses/MIT> ;
    lv2:minorVersion 2 ;
    lv2:microVersion 0 ;
    rdfs:comment "Blood DSP stereo gain reference plugin compiled with Blood 0.0.26" ;
    lv2:requiredFeature urid:map ;
    lv2:optionalFeature lv2:hardRTCapable ,
                        opts:options ;
    opts:supportedOption bufsz:maxBlockLength ;
    lv2:extensionData state:interface ;
    pg:mainInput <{PLUGIN_URI}#in> ;
    pg:mainOutput <{PLUGIN_URI}#out> ;
    lv2:port [
        a lv2:AudioPort ,
          lv2:InputPort ;
        lv2:index 0 ;
        lv2:symbol "in_l" ;
        lv2:name "Input Left" ;
        pg:group <{PLUGIN_URI}#in> ;
        lv2:designation pg:left ;
    ] , [
        a lv2:AudioPort ,
          lv2:InputPort ;
        lv2:index 1 ;
        lv2:symbol "in_r" ;
        lv2:name "Input Right" ;
        pg:group <{PLUGIN_URI}#in> ;
        lv2:designation pg:right ;
    ] , [
        a lv2:AudioPort ,
          lv2:OutputPort ;
        lv2:index 2 ;
        lv2:symbol "out_l" ;
        lv2:name "Output Left" ;
        pg:group <{PLUGIN_URI}#out> ;
        lv2:designation pg:left ;
    ] , [
        a lv2:AudioPort ,
          lv2:OutputPort ;
        lv2:index 3 ;
        lv2:symbol "out_r" ;
        lv2:name "Output Right" ;
        pg:group <{PLUGIN_URI}#out> ;
        lv2:designation pg:right ;
    ] , [
        a atom:AtomPort ,
          lv2:InputPort ;
        lv2:index 4 ;
        lv2:symbol "events_in" ;
        lv2:name "Events In" ;
        atom:bufferType atom:Sequence ;
        atom:supports midi:MidiEvent ;
        rsz:minimumSize 8192 ;
    ] , [
        a atom:AtomPort ,
          lv2:OutputPort ;
        lv2:index 5 ;
        lv2:symbol "events_out" ;
        lv2:name "Events Out" ;
        atom:bufferType atom:Sequence ;
        atom:supports midi:MidiEvent ;
        rsz:minimumSize 8192 ;
    ] , [
        a lv2:ControlPort ,
          lv2:OutputPort ;
        lv2:index 6 ;
        lv2:symbol "latency" ;
        lv2:name "Latency" ;
        lv2:designation lv2:latency ;
        lv2:portProperty lv2:reportsLatency ,
                         lv2:integer ;
        lv2:default 0 ;
        lv2:minimum 0 ;
        lv2:maximum 65536 ;
    ] , [
        a lv2:ControlPort ,
          lv2:InputPort ;
        lv2:index 7 ;
        lv2:symbol "gain" ;
        lv2:name "Gain" ;
        lv2:default 1.0 ;
        lv2:minimum 0.0 ;
        lv2:maximum 2.0 ;
    ] , [
        a lv2:ControlPort ,
          lv2:InputPort ;
        lv2:index 8 ;
        lv2:symbol "enabled" ;
        lv2:name "Enabled" ;
        lv2:designation lv2:enabled ;
        lv2:portProperty lv2:toggled ;
        lv2:default 1.0 ;
        lv2:minimum 0.0 ;
        lv2:maximum 1.0 ;
    ] , [
        a lv2:ControlPort ,
          lv2:InputPort ;
        lv2:index 9 ;
        lv2:symbol "freewheel" ;
        lv2:name "Freewheel" ;
        lv2:designation lv2:freeWheeling ;
        lv2:portProperty lv2:toggled ,
                         lv2:connectionOptional ;
        lv2:default 0.0 ;
        lv2:minimum 0.0 ;
        lv2:maximum 1.0 ;
    ] .
"""


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate LV2 manifest.ttl and gain.ttl")
    ap.add_argument("--out-dir", required=True, help="Output .lv2 bundle directory")
    ap.add_argument("--binary", default="gain.dylib", help="LV2 binary filename inside bundle")
    args = ap.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)
    with open(os.path.join(args.out_dir, "manifest.ttl"), "w", encoding="utf-8") as f:
        f.write(generate_manifest_ttl(args.binary, "gain.ttl"))
    with open(os.path.join(args.out_dir, "gain.ttl"), "w", encoding="utf-8") as f:
        f.write(generate_plugin_ttl())
    print(f"[OK] Generated LV2 TTL manifests in {args.out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
