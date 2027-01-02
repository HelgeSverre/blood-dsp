#pragma once
#include "bench_common.h"

#ifndef BENCH_WORKLOAD
#define BENCH_WORKLOAD BENCH_WORKLOAD_EQ4
#endif

#if BENCH_WORKLOAD == BENCH_WORKLOAD_COMP
#define PLUG_NAME        "IPlug2BenchComp"
#define BUNDLE_NAME      "IPlug2BenchComp"
#define PLUG_UNIQUE_ID   'IpCp'
#define CLAP_DESCRIPTION "iPlug2 stereo feed-forward bus compressor benchmark plugin"
#else
#define PLUG_NAME        "IPlug2BenchEQ4"
#define BUNDLE_NAME      "IPlug2BenchEQ4"
#define PLUG_UNIQUE_ID   'IpEq'
#define CLAP_DESCRIPTION "iPlug2 4-band stereo parametric EQ benchmark plugin"
#endif

#define PLUG_MFR           "BloodDSPBench"
#define PLUG_VERSION_HEX   0x00000100
#define PLUG_VERSION_STR   "0.1.0"
#define PLUG_MFR_ID        'BlDs'
#define PLUG_URL_STR       "https://github.com/HelgeSverre/blood-dsp"
#define PLUG_EMAIL_STR     "bench@example.org"
#define PLUG_COPYRIGHT_STR "MIT"
#define PLUG_CLASS_NAME    IPlug2Bench

#define BUNDLE_MFR         "blooddspbench"
#define BUNDLE_DOMAIN      "com"

#define PLUG_CHANNEL_IO       "2-2"
#define PLUG_LATENCY          0
#define PLUG_TYPE             0
#define PLUG_DOES_MIDI_IN     0
#define PLUG_DOES_MIDI_OUT    0
#define PLUG_DOES_MPE         0
#define PLUG_DOES_STATE_CHUNKS 0
#define PLUG_HAS_UI           0
#define PLUG_WIDTH            300
#define PLUG_HEIGHT           200
#define PLUG_FPS              60
#define PLUG_SHARED_RESOURCES  0
#define SHARED_RESOURCES_SUBPATH PLUG_NAME
#define PLUG_HOST_RESIZE       0

#define CLAP_MANUAL_URL  ""
#define CLAP_SUPPORT_URL ""
#define CLAP_FEATURES    "audio-effect", "stereo"
