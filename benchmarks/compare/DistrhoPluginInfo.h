#pragma once
#include "bench_common.h"

#ifndef BENCH_WORKLOAD
#define BENCH_WORKLOAD BENCH_WORKLOAD_EQ4
#endif

#define DISTRHO_PLUGIN_BRAND "Blood DSP Benchmark"
#if BENCH_WORKLOAD == BENCH_WORKLOAD_COMP
#define DISTRHO_PLUGIN_NAME    "DPF Bench Comp"
#define DISTRHO_PLUGIN_URI     "https://helge.audio/bench/dpf-comp"
#define DISTRHO_PLUGIN_CLAP_ID "com.helgesverre.blood-dsp.bench.dpf.comp"
#define DISTRHO_PLUGIN_UNIQUE_ID DCmp
#else
#define DISTRHO_PLUGIN_NAME    "DPF Bench EQ4"
#define DISTRHO_PLUGIN_URI     "https://helge.audio/bench/dpf-eq4"
#define DISTRHO_PLUGIN_CLAP_ID "com.helgesverre.blood-dsp.bench.dpf.eq4"
#define DISTRHO_PLUGIN_UNIQUE_ID DEq4
#endif
#define DISTRHO_PLUGIN_HAS_UI       0
#define DISTRHO_PLUGIN_NUM_INPUTS   2
#define DISTRHO_PLUGIN_NUM_OUTPUTS  2
#define DISTRHO_PLUGIN_IS_RT_SAFE   1
#define DISTRHO_PLUGIN_BRAND_ID     BlDs
