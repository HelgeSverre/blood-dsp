/*
 * Compile-only C-vs-Blood `--emit-header` ABI layout verification.
 * Compiled on BOTH 64-bit native (with -DBLOOD_CHECK_NATIVE) AND 32-bit wasm32
 * (`--target=wasm32`) to prove zero struct-size / field-offset drift!
 */

#define BLOOD_DSP_V1_TYPES_ONLY
#include "blood_dsp_v1.h"

#if defined(__wasm32__)
#include "gain_wasm32.h"
_Static_assert(sizeof(BloodAudioBusPtrsV1) == 32, "wasm32 Bus == 32 B");
#else
#include "gain_native.h"
_Static_assert(sizeof(BloodAudioBusPtrsV1) == 48, "64-bit Bus == 48 B");
#endif

_Static_assert(sizeof(BloodInstanceHandlesV1) == sizeof(blood_dsp_cabi_abi_BloodInstanceHandlesV1), "Handles size");
_Static_assert(sizeof(BloodChannelPairConfigV1) == sizeof(blood_dsp_cabi_abi_BloodChannelPairConfigV1), "Layout size");
_Static_assert(sizeof(BloodAudioBusPtrsV1) == sizeof(blood_dsp_cabi_abi_BloodAudioBusPtrsV1), "Bus size");
_Static_assert(offsetof(BloodAudioBusPtrsV1, channel_count) == offsetof(blood_dsp_cabi_abi_BloodAudioBusPtrsV1, channel_count), "Bus ch off");
_Static_assert(offsetof(BloodAudioBusPtrsV1, sample_bits) == offsetof(blood_dsp_cabi_abi_BloodAudioBusPtrsV1, sample_bits), "Bus bits off");
_Static_assert(offsetof(BloodAudioBusPtrsV1, constant_mask) == offsetof(blood_dsp_cabi_abi_BloodAudioBusPtrsV1, constant_mask), "Bus mask off");
_Static_assert(sizeof(BloodTransportV1) == sizeof(blood_dsp_cabi_abi_BloodTransportV1), "Transport size");
_Static_assert(sizeof(BloodEventV1) == sizeof(blood_dsp_cabi_abi_BloodEventV1), "Event size");
_Static_assert(offsetof(BloodEventV1, sysex_size) == offsetof(blood_dsp_cabi_abi_BloodEventV1, sysex_size), "Event sysex_size off");
_Static_assert(offsetof(BloodEventV1, sysex_ptr) == offsetof(blood_dsp_cabi_abi_BloodEventV1, sysex_ptr), "Event sysex_ptr off");
_Static_assert(sizeof(BloodProcessV1) == sizeof(blood_dsp_cabi_abi_BloodProcessV1), "Process size");
_Static_assert(offsetof(BloodProcessV1, audio_inputs) == offsetof(blood_dsp_cabi_abi_BloodProcessV1, audio_inputs), "Process inputs off");
_Static_assert(offsetof(BloodProcessV1, in_events) == offsetof(blood_dsp_cabi_abi_BloodProcessV1, in_events), "Process in_events off");
_Static_assert(offsetof(BloodProcessV1, out_dropped_events) == offsetof(blood_dsp_cabi_abi_BloodProcessV1, out_dropped_events), "Process dropped off");
_Static_assert(sizeof(BloodStreamV1) == sizeof(blood_dsp_cabi_abi_BloodStreamV1), "Stream size");
