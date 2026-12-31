# CLAP callback comparison

Blood DSP and Vessel had the same median callback time for a stereo four-stage low-pass filter on this machine. All four adapters produced **bit-identical samples** to the raw filter on every block. The comparison measures the cost of the selected CLAP paths with fixed DSP. It cannot establish which framework is faster for other plugins or how their DSP languages compare.

## Results

Apple M2 Max, macOS arm64, Homebrew Clang 22.1.8, 31 December 2026. Times include the filter. Median and p99 are the medians of the five runs' respective statistics. Worst time and missed deadlines span all five runs (327,680 measured callbacks per row). [Raw results](results.csv) include all outliers.

| Path | Median (µs) | p99 (µs) | Maximum (µs) | Missed 2.667 ms deadlines |
| --- | ---: | ---: | ---: | ---: |
| Raw filter | 2.292 | 3.000 | 3,792.250 | 2 |
| Blood DSP | 2.417 | 3.209 | 7,061.084 | 1 |
| [Vessel](https://github.com/krismuniz/ichor/tree/89e96c4fdcf975f545a9aaad8489b0321e45c1bb/vessel/clap) | 2.417 | 3.209 | 2,936.875 | 1 |
| [CPLUG](https://github.com/Tremus/CPLUG/tree/b8b964b805fae6728203a05782d90bb4d39f6696) | 2.333 | 3.083 | 2,342.667 | 0 |
| [DPF](https://github.com/DISTRHO/DPF/tree/b2db699be0a10fb06690313ac5e097bfb4fe5d66) | 2.292 | 3.041 | 2,485.583 | 0 |

All deadline misses occurred in the second run, including two in the raw filter. This offline host runs at ordinary priority on a shared desktop. Its wall clock includes OS scheduling. Differences of a few timer ticks and isolated stalls provide little basis for ranking frameworks.

## Method

- **One kernel.** Compile [kernel.c](kernel.c) once with `-O2 -ffp-contract=off -fno-fast-math`. Link the same object into the raw host and all four CLAP binaries. All adapters use the same compiler family and optimization settings, with no link-time optimization.
- **One input.** 48 kHz, two planar float32 channels, 128 frames per block, deterministic noise from seed 127, distinct input and output buffers, empty event lists, one instance per adapter, no GUI or hardware I/O.
- **One host.** Rotate call order every block, warm up for 2,048 blocks, then measure 65,536 calls with `CLOCK_MONOTONIC_RAW`. Exclude input generation and comparison from timing. Compare every output byte with the raw filter and stop on the first mismatch.
- **Scope.** Blood DSP uses Gain's lifecycle with `blood_dsp_v1_process` redirected to `probe_process` in [blood.c](blood.c), which calls the C filter kernel directly and therefore bypasses Blood's generated `cabi_process` wrapper and `std.hot` handle dispatch. Vessel uses its effect adapter and a minimal kernel ABI, including its in-place input copy. CPLUG and DPF use their standard CLAP adapters with minimal client implementations. All editor and instrument hooks are idle. Parameter automation, polyphony, generated DSP code and actual DAW scheduling are outside this experiment.

## Repeat on Apple silicon

The script fetches the three external repositories at pinned revisions under `build/compare`. It leaves the upstream sources unchanged. Use Blood 0.0.28, LLVM 22, Git, Node and just.

```sh
just cli
bash benchmarks/clap/run.sh
cd build/compare
for run in 1 2 3 4 5; do
  ./host ./blood.clap ./vessel.clap ./cplug.clap ./dpf.clap
done
```

The host prints nanoseconds. Keep the same machine, load, compiler flags and plugin order for each run.
