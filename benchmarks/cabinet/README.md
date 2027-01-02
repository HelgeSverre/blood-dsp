# Zero-delay cabinet IR benchmark

Measures zero-delay 2,048-tap mono cabinet IR convolution in release Blood (`packages/blood_dsp_core/cabinet.blood`) at 48 kHz for 32- and 64-frame callbacks, with and without a 2×/4× oversampled stateful amp chain (`HiirOversampler4x`) and live `CrossfadeHop` `AssetPipe` IR swaps.

## Results

Apple Silicon, macOS arm64, Blood 0.0.28 (`--release`), LLVM 22, 10,000 timed callbacks after 512 warmup calls per row, instrumented with `alloc_spy` (`DYLD_INSERT_LIBRARIES`):

| Frames | Mode | Amp OS | p50 (µs) | p99 (µs) | Max (µs) | Missed deadlines | Mallocs | Frees |
| ---: | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 32 | `direct` (2,048-tap SIMD FIR) | 0× | 8.88 | 11.50 | 56.83 | 0 | 0 | 0 |
| 32 | `direct` | 2× | 13.04 | 16.46 | 42.92 | 0 | 0 | 0 |
| 32 | `direct` | 4× | 16.46 | 20.38 | 184.71 | 0 | 0 | 0 |
| 32 | `hybrid` (64 head + 31×64 FFT) | 0× | 2.92 | 3.25 | 198.71 | 0 | 0 | 0 |
| 32 | `hybrid` | 2× | 6.67 | 7.38 | 23.04 | 0 | 0 | 0 |
| 32 | `proc_xswap` (`AssetPipe` + 64-sample crossfade) | 2× | 6.67 | 8.79 | 40.42 | 0 | 0 | 0 |
| 32 | `proc_xswap` | 4× | 10.17 | 12.42 | 29.42 | 0 | 0 | 0 |
| 64 | `direct` | 0× | 17.38 | 19.83 | 36.46 | 0 | 0 | 0 |
| 64 | `direct` | 2× | 25.75 | 31.00 | 145.04 | 0 | 0 | 0 |
| 64 | `direct` | 4× | 32.46 | 39.25 | 60.92 | 0 | 0 | 0 |
| 64 | `hybrid` | 0× | 3.33 | 5.58 | 19.38 | 0 | 0 | 0 |
| 64 | `hybrid` | 2× | 11.08 | 15.71 | 32.25 | 0 | 0 | 0 |
| 64 | `hybrid` | 4× | 18.62 | 23.29 | 97.92 | 0 | 0 | 0 |
| 64 | `proc_xswap` | 0× | 3.42 | 7.29 | 20.12 | 0 | 0 | 0 |
| 64 | `proc_xswap` | 2× | 11.42 | 13.83 | 105.29 | 0 | 0 | 0 |
| 64 | `proc_xswap` | 4× | 18.71 | 24.50 | 340.75 | 0 | 0 | 0 |

## Reproduce

```sh
bash benchmarks/cabinet/run.sh
```
