/*
 * Blood DSP — Direct C++17 Pro Tools AAX Native / AudioSuite Adapter
 *
 * MIT-licensed, zero-vendored-SDK bring-your-own-SDK (BYO-SDK) adapter compiled
 * against the developer's local `BLOOD_AAX_SDK_DIR` (Avid AAX SDK 2.6.1–2.10.0).
 *
 * Features:
 *   - 1..16 plugin effects per bundle (single plugins & multi-plugin suites)
 *   - Arbitrary stem topologies (1->1, 1->2, 2->2, quad/5.1/7.1, instrument stems,
 *     and Pro Tools 2024.3+ `AAX_ePlugInCategory_MIDIEffect` audio passthrough)
 *   - Mono external sidechain (`AddSideChainIn`) fanned out dual-mono into Blood's
 *     stereo sidechain bus without changing plugin DSP
 *   - Multi-out Aux Output Stems (`AddAuxOutputStem`, e.g. NineOhNine 0->12)
 *   - AudioSuite offline clip rendering (`BLOOD_RENDER_OFFLINE` / `BLOOD_PROCESS_OFFLINE`)
 *   - PeTE PageTables XML (`AAX_eResourceType_PageTable`), CLGain GR mixer meter,
 *     `cDefaultMasterBypassID`, dynamic latency (`SetSignalLatency`), `'BDSP'` chunk
 *     snapshot + `CompareActiveChunk`
 *   - Native Retina Metal/CoreGraphics (macOS `NSView`) & Direct2D (Windows `HWND`)
 *     GUI via `blood_clap_gui_{macos,win32}`, `SetControlHighlightInfo`,
 *     `HandleParameterMouseDown`, and AAX SDK 2.10 `UpdateScalingFactor`
 *   - Zero RT heap allocations, external `BloodFtzGuard`, and trap-safe unstranding
 */

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

#include "blood_dsp_v1.h"
#include "blood_dsp_ui_v1.h"
#include "blood_plugin_profile.h"
#include "blood_aax_profile.h"
#include "blood_rt_guard.h"

#if defined(BLOOD_AAX_HAS_GUI) && BLOOD_AAX_HAS_GUI
#if defined(__APPLE__)
#include "blood_clap_gui_macos.h"
#elif defined(_WIN32)
#include "blood_clap_gui_win32.h"
#endif
#endif

#include "AAX.h"
#include "AAX_Version.h"
#include "AAX_Enums.h"
#include "AAX_Errors.h"
#include "AAX_Properties.h"
#include "AAX_Callbacks.h"
#include "AAX_ICollection.h"
#include "AAX_IEffectDescriptor.h"
#include "AAX_IComponentDescriptor.h"
#include "AAX_IPropertyMap.h"
#include "AAX_IController.h"
#include "AAX_IMIDINode.h"
#include "AAX_ITransport.h"
#include "AAX_CEffectParameters.h"
#include "AAX_CEffectGUI.h"
#include "AAX_IViewContainer.h"
#include "AAX_CParameter.h"
#include "AAX_CBinaryTaperDelegate.h"
#include "AAX_CBinaryDisplayDelegate.h"
#include "AAX_CString.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

constexpr uint32_t kBloodAaxMaxFrames       = 4096u;
constexpr uint32_t kBloodAaxMaxEvents       = 512u;
constexpr uint32_t kBloodAaxSysexCap        = 16384u;
constexpr uint32_t kBloodAaxMidiRingCap     = 128u;
constexpr uint32_t kBloodAaxMidiRingMask    = kBloodAaxMidiRingCap - 1u;
constexpr uint32_t kBloodAaxParamRingCap    = 256u;
constexpr uint32_t kBloodAaxParamRingMask   = kBloodAaxParamRingCap - 1u;
constexpr uint32_t kBloodAaxMaxTotalOutCh   = 32u;

constexpr AAX_CTypeID kBloodChunkID          = 'BDSP';
constexpr AAX_CTypeID kBloodGrMeterID        = 'GRMt';
constexpr AAX_CTypeID kBloodGuiBridgeDataID  = 'BGUI';

constexpr uint8_t kChunkMagic[4] = { 'B', 'D', 'A', 'X' };

/* ============================================================================
 * Cross-platform Shared Mutex Matching `blood_clap_gui_{macos,win32}`
 * ============================================================================ */

struct BloodSharedLock {
#if defined(_WIN32)
    CRITICAL_SECTION cs;
    BloodSharedLock()  { InitializeCriticalSection(&cs); }
    ~BloodSharedLock() { DeleteCriticalSection(&cs); }
    void lock()        { EnterCriticalSection(&cs); }
    void unlock()      { LeaveCriticalSection(&cs); }
    void* native_ptr() { return &cs; }
#else
    pthread_mutex_t mtx;
    BloodSharedLock()  { pthread_mutex_init(&mtx, nullptr); }
    ~BloodSharedLock() { pthread_mutex_destroy(&mtx); }
    void lock()        { pthread_mutex_lock(&mtx); }
    void unlock()      { pthread_mutex_unlock(&mtx); }
    pthread_mutex_t* native_ptr() { return &mtx; }
#endif
    BloodSharedLock(const BloodSharedLock&) = delete;
    BloodSharedLock& operator=(const BloodSharedLock&) = delete;
};

struct BloodLockGuard {
    BloodSharedLock& l;
    explicit BloodLockGuard(BloodSharedLock& lk) : l(lk) { l.lock(); }
    ~BloodLockGuard() { l.unlock(); }
};

/* ============================================================================
 * Process-Wide Blood Module Refcount
 * ============================================================================ */

std::mutex g_module_mtx;
int32_t    g_module_refs = 0;
#if defined(_WIN32)
int        g_aax_win_pin_anchor = 0;
#endif

bool blood_module_acquire() {
    std::lock_guard<std::mutex> g(g_module_mtx);
    if (g_module_refs == 0) {
#if defined(_WIN32)
        // Pin the DLL so host FreeLibrary() during Pro Tools plugin scanning
        // cannot unmap Blood runtime TLS/FLS destructors before process exit.
        HMODULE self_mod = nullptr;
        GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCSTR>(&g_aax_win_pin_anchor),
            &self_mod
        );
#endif
        if (blood_dsp_v1_module_init() != BLOOD_OK) {
            return false;
        }
    }
    ++g_module_refs;
    return true;
}

void blood_module_release() {
    std::lock_guard<std::mutex> g(g_module_mtx);
    if (g_module_refs > 0) {
        --g_module_refs;
        if (g_module_refs == 0) {
            blood_dsp_v1_module_deinit();
        }
    }
}

/* ============================================================================
 * FourCC, Stem Format & Helper Utilities
 * ============================================================================ */

inline AAX_CTypeID fourcc_of(const char* s) {
    if (!s || !s[0] || !s[1] || !s[2] || !s[3]) return 0;
    return (static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24)
         | (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 16)
         | (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 8)
         |  static_cast<uint32_t>(static_cast<uint8_t>(s[3]));
}

inline AAX_EStemFormat stem_format_for_channels(uint32_t ch) {
    switch (ch) {
        case 1u: return AAX_eStemFormat_Mono;
        case 2u: return AAX_eStemFormat_Stereo;
        case 3u: return AAX_eStemFormat_LCR;
        case 4u: return AAX_eStemFormat_Quad;
        case 5u: return AAX_eStemFormat_5_0;
        case 6u: return AAX_eStemFormat_5_1;
        case 7u: return AAX_eStemFormat_7_0_DTS;
        case 8u: return AAX_eStemFormat_7_1_DTS;
        default: return AAX_eStemFormat_Stereo;
    }
}

inline uint32_t parse_semver_u32(const char* ver) {
    unsigned maj = 0, min = 1, pat = 0;
    if (ver) {
        std::sscanf(ver, "%u.%u.%u", &maj, &min, &pat);
    }
    uint32_t packed = ((maj & 0xFFFFu) << 16) | ((min & 0xFFu) << 8) | (pat & 0xFFu);
    return packed ? packed : 1u;
}

inline bool profile_has_sidechain(const BloodPluginProfile* pr) {
    if (!pr || !pr->in_buses) return false;
    for (uint32_t i = 0; i < pr->in_bus_count; ++i) {
        if (pr->in_buses[i].is_sidechain) return true;
    }
    return false;
}

inline double clamp01(double v) {
    if (!(v > 0.0)) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

inline std::string abbreviate_name(const char* src, size_t max_len) {
    if (!src) return "";
    std::string s(src);
    if (s.size() <= max_len) return s;
    std::string compact;
    compact.reserve(s.size());
    for (char c : s) {
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            compact.push_back(c);
        }
    }
    if (compact.size() <= max_len) return compact;
    std::string out;
    out.reserve(max_len);
    for (size_t i = 0; i < compact.size() && out.size() < max_len; ++i) {
        char c = compact[i];
        bool vowel = (c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u'
                   || c == 'A' || c == 'E' || c == 'I' || c == 'O' || c == 'U');
        if (i == 0 || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || !vowel) {
            out.push_back(c);
        }
    }
    if (out.size() >= 2) return out;
    return compact.substr(0, max_len);
}

/* ============================================================================
 * Taper & Display Delegates Over `BloodParamMeta` + `blood_dsp_v1_param_*`
 * ============================================================================ */

class BloodAaxParameters;

class BloodAaxTaperDelegate final : public AAX_ITaperDelegate<double> {
public:
    BloodAaxTaperDelegate(double min_v, double max_v, double exp_v, bool is_log, bool is_stepped)
        : mMin(min_v)
        , mMax(max_v > min_v ? max_v : min_v + 1.0)
        , mExp(exp_v > 0.0 ? exp_v : 1.0)
        , mIsLog(is_log && min_v > 0.0 && max_v > min_v)
        , mStepped(is_stepped)
    {}

    AAX_ITaperDelegate<double>* Clone() const AAX_OVERRIDE {
        return new BloodAaxTaperDelegate(*this);
    }

    double GetMaximumValue() const AAX_OVERRIDE { return mMax; }
    double GetMinimumValue() const AAX_OVERRIDE { return mMin; }

    double ConstrainRealValue(double value) const AAX_OVERRIDE {
        if (!(value >= mMin)) value = mMin;
        if (value > mMax) value = mMax;
        if (mStepped) {
            value = std::floor(value + 0.5);
            if (value < mMin) value = mMin;
            if (value > mMax) value = mMax;
        }
        return value;
    }

    double NormalizedToReal(double normalizedValue) const AAX_OVERRIDE {
        double n = clamp01(normalizedValue);
        double real = mMin;
        if (mIsLog) {
            real = mMin * std::pow(mMax / mMin, n);
        } else if (mExp != 1.0) {
            real = mMin + (mMax - mMin) * std::pow(n, mExp);
        } else {
            real = mMin + (mMax - mMin) * n;
        }
        return ConstrainRealValue(real);
    }

    double RealToNormalized(double realValue) const AAX_OVERRIDE {
        double v = ConstrainRealValue(realValue);
        if (mIsLog) {
            return clamp01(std::log(v / mMin) / std::log(mMax / mMin));
        }
        double lin = (v - mMin) / (mMax - mMin);
        if (mExp != 1.0) {
            return clamp01(std::pow(clamp01(lin), 1.0 / mExp));
        }
        return clamp01(lin);
    }

private:
    double mMin;
    double mMax;
    double mExp;
    bool   mIsLog;
    bool   mStepped;
};

class BloodAaxDisplayDelegate final : public AAX_IDisplayDelegate<double> {
public:
    BloodAaxDisplayDelegate(
        uint64_t*        shared_handle_ptr,
        BloodSharedLock* lock_ptr,
        uint32_t         param_id,
        double           min_v,
        double           max_v,
        bool             stepped
    )
        : mSharedHandle(shared_handle_ptr)
        , mLock(lock_ptr)
        , mParamId(param_id)
        , mMin(min_v)
        , mMax(max_v)
        , mStepped(stepped)
    {}

    AAX_IDisplayDelegate<double>* Clone() const AAX_OVERRIDE {
        return new BloodAaxDisplayDelegate(*this);
    }

    bool ValueToString(double value, AAX_CString* valueString) const AAX_OVERRIDE {
        if (!valueString) return false;
        char buf[128] = {};
        bool formatted = false;
        if (mSharedHandle && *mSharedHandle != 0 && mLock) {
            BloodLockGuard g(*mLock);
            if (*mSharedHandle != 0) {
                int32_t rc = blood_dsp_v1_param_format(
                    *mSharedHandle,
                    mParamId,
                    value,
                    reinterpret_cast<uint8_t*>(buf),
                    static_cast<uint32_t>(sizeof(buf) - 1)
                );
                if (rc > 0 && buf[0] != '\0') {
                    buf[sizeof(buf) - 1] = '\0';
                    formatted = true;
                }
            }
        }
        if (!formatted) {
            if (mStepped) {
                std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(std::llround(value)));
            } else {
                std::snprintf(buf, sizeof(buf), "%.2f", value);
            }
        }
        *valueString = buf;
        return true;
    }

    bool ValueToString(double value, int32_t maxNumChars, AAX_CString* valueString) const AAX_OVERRIDE {
        if (!valueString) return false;
        if (!ValueToString(value, valueString)) return false;
        if (maxNumChars > 0 && valueString->Length() > static_cast<uint32_t>(maxNumChars)) {
            std::string s(valueString->Get());
            s.resize(static_cast<size_t>(maxNumChars));
            *valueString = s.c_str();
        }
        return true;
    }

    bool StringToValue(const AAX_CString& valueString, double* value) const AAX_OVERRIDE {
        if (!value) return false;
        const char* txt = valueString.Get();
        if (!txt || txt[0] == '\0') return false;
        if (mSharedHandle && *mSharedHandle != 0 && mLock) {
            BloodLockGuard g(*mLock);
            if (*mSharedHandle != 0) {
                double parsed = 0.0;
                int32_t rc = blood_dsp_v1_param_parse(*mSharedHandle, mParamId, txt, &parsed);
                if (rc == BLOOD_OK && std::isfinite(parsed)) {
                    if (parsed < mMin) parsed = mMin;
                    if (parsed > mMax) parsed = mMax;
                    *value = parsed;
                    return true;
                }
            }
        }
        char* end = nullptr;
        double d = std::strtod(txt, &end);
        if (end && end != txt && std::isfinite(d)) {
            if (d < mMin) d = mMin;
            if (d > mMax) d = mMax;
            *value = d;
            return true;
        }
        return false;
    }

private:
    uint64_t*        mSharedHandle;
    BloodSharedLock* mLock;
    uint32_t         mParamId;
    double           mMin;
    double           mMax;
    bool             mStepped;
};

/* ============================================================================
 * Zero-Gap Algorithm Context & Lock-Free Queues
 * ============================================================================ */

struct BloodAaxPriv {
    BloodAaxParameters* owner;
};

struct BloodAaxContext {
    float* const*  mAudioInputs;    /* AddAudioIn */
    float* const*  mAudioOutputs;   /* AddAudioOut (+ contiguous Aux Output Stems) */
    int32_t*       mBufferLength;   /* AddAudioBufferLength */
    int32_t*       mSideChainIdx;   /* AddSideChainIn OR dummy AddPrivateData */
    AAX_IMIDINode* mMidiIn;         /* AddMIDINode(LocalInput) OR dummy AddPrivateData */
    AAX_IMIDINode* mMidiOut;        /* AddMIDINode(LocalOutput) OR dummy AddPrivateData */
    float* const*  mMeters;         /* AddMeters OR dummy AddPrivateData */
    int32_t*       mBypass;         /* AddDataInPort(sizeof(int32_t)) */
    BloodAaxPriv*  mPrivateData;    /* AddPrivateData(sizeof(BloodAaxPriv)) */
};

struct GuiMidiMsg {
    uint8_t status;
    uint8_t d1;
    uint8_t d2;
    uint8_t _pad;
};

struct ParamEventMsg {
    uint32_t param_id;
    double   plain;
};

struct BloodAaxGuiBridgeInfo {
    uint64_t            shared_handle;
    void*               shared_mutex;
    BloodAaxParameters* owner;
    uint32_t            plugin_index;
};

/* ============================================================================
 * `BloodAaxParameters` (Data Model + RT Engine Owner)
 * ============================================================================ */

class BloodAaxParameters final : public AAX_CEffectParameters {
public:
    explicit BloodAaxParameters(uint32_t plugin_index)
        : mPluginIndex(plugin_index < BLOOD_PLUGIN_PROFILE_COUNT ? plugin_index : 0u)
        , mProfile(&kBloodPlugins[mPluginIndex])
        , mAaxMeta(&kBloodAaxPlugins[mPluginIndex])
        , mHandles{0u, 0u}
        , mModuleAcquired(false)
        , mActivated(false)
        , mSampleRate(48000.0)
        , mMainInCh(2u)
        , mMainOutCh(2u)
        , mHasSidechain(profile_has_sidechain(mProfile))
        , mBypassParamIdx(-1)
        , mBypassParamId(0u)
        , mBypassParamInverted(false)
        , mLastLatency(0u)
        , mSidechainConnected(false)
        , mOfflineMode(false)
        , mMasterBypass(false)
        , mFaulted(false)
        , mSteadyTime(0)
        , mInSysexLen(0u)
        , mMidiHead(0u)
        , mMidiTail(0u)
        , mParamHead(0u)
        , mParamTail(0u)
    {}

    ~BloodAaxParameters() AAX_OVERRIDE {
        teardown_blood();
    }

    template <uint32_t Index>
    static AAX_CEffectParameters* AAX_CALLBACK Create() {
        return new BloodAaxParameters(Index);
    }

    AAX_Result EffectInit() AAX_OVERRIDE {
        if (!blood_module_acquire()) {
            return AAX_ERROR_NOT_INITIALIZED;
        }
        mModuleAcquired = true;

        {
            BloodLockGuard g(mLock);
            if (blood_dsp_v1_create(mPluginIndex, &mHandles) != BLOOD_OK || mHandles.shared_handle == 0) {
                return AAX_ERROR_NOT_INITIALIZED;
            }
        }

        // Query host stem layout, sample rate, and AudioSuite mode.
        if (AAX_IController* ctrl = Controller()) {
            AAX_CSampleRate sr = 48000.0;
            if (ctrl->GetSampleRate(&sr) == AAX_SUCCESS && sr >= 8000.0 && sr <= 768000.0) {
                mSampleRate = static_cast<double>(sr);
            }
            AAX_EStemFormat in_fmt = AAX_eStemFormat_Stereo;
            AAX_EStemFormat out_fmt = AAX_eStemFormat_Stereo;
            if (ctrl->GetInputStemFormat(&in_fmt) == AAX_SUCCESS) {
                uint32_t c = static_cast<uint32_t>(AAX_STEM_FORMAT_CHANNEL_COUNT(in_fmt));
                if (c > 0u) mMainInCh = c;
            }
            if (ctrl->GetOutputStemFormat(&out_fmt) == AAX_SUCCESS) {
                uint32_t c = static_cast<uint32_t>(AAX_STEM_FORMAT_CHANNEL_COUNT(out_fmt));
                if (c > 0u) mMainOutCh = c;
            }
            AAX_CBoolean is_as = 0;
            if (ctrl->GetIsAudioSuite(&is_as) == AAX_SUCCESS && is_as) {
                mOfflineMode.store(true, std::memory_order_release);
            }
        }

        // Pre-allocate RT scratch storage (ZERO audio-thread allocations!).
        mInScratch.assign(static_cast<size_t>(BLOOD_SHIM_MAX_CHANNELS_PER_BUS) * kBloodAaxMaxFrames, 0.0f);
        mZeroScratch.assign(kBloodAaxMaxFrames, 0.0f);
        mDummyOutScratch.assign(kBloodAaxMaxFrames, 0.0f);
        mInEvents.resize(kBloodAaxMaxEvents);
        mOutEvents.resize(kBloodAaxMaxEvents);
        mOutSysexArena.resize(kBloodAaxSysexCap);
        mInSysexBuf.resize(kBloodAaxSysexCap);

        // Locate native bypass parameter if declared in manifest.
        for (uint32_t i = 0; i < mProfile->param_count; ++i) {
            bool is_byp = (mAaxMeta->param_tapers && i < mAaxMeta->param_taper_count && mAaxMeta->param_tapers[i].is_bypass);
            if (is_byp) {
                mBypassParamIdx = static_cast<int32_t>(i);
                mBypassParamId = mProfile->params[i].id;
                mBypassParamInverted = mProfile->params[i].lv2_invert_enabled;
                break;
            }
        }

        // 1. Register Master Bypass using `cDefaultMasterBypassID`.
        {
            AAX_CBinaryDisplayDelegate<bool> byp_disp("active", "bypass");
            byp_disp.AddShortenedStrings("act", "byp", 3);
            auto* byp = new AAX_CParameter<bool>(
                cDefaultMasterBypassID,
                AAX_CString("Master Bypass"),
                false,
                AAX_CBinaryTaperDelegate<bool>(),
                byp_disp,
                true
            );
            byp->SetNumberOfSteps(2);
            byp->SetType(AAX_eParameterType_Discrete);
            byp->AddShortenedName(AAX_CString("Bypass"));
            byp->AddShortenedName(AAX_CString("Byp"));
            mParameterManager.AddParameter(byp);
        }

        // 2. Register all exposed Blood DSP parameters (excluding native bypass mapped above).
        mParamByAaxId.clear();
        mAaxIdByParamId.clear();
        mParamIdsList.clear();
        if (mBypassParamIdx >= 0) {
            mAaxIdByParamId[mBypassParamId] = cDefaultMasterBypassID;
            mParamIdsList.push_back(mBypassParamId);
        }

        for (uint32_t i = 0; i < mProfile->param_count; ++i) {
            if (static_cast<int32_t>(i) == mBypassParamIdx) continue;
            const BloodParamMeta& pm = mProfile->params[i];
            double exp_v = 1.0;
            bool is_log = false;
            if (mAaxMeta->param_tapers && i < mAaxMeta->param_taper_count) {
                exp_v = mAaxMeta->param_tapers[i].exponent;
                is_log = mAaxMeta->param_tapers[i].is_log;
            }

            BloodAaxTaperDelegate taper(pm.min_val, pm.max_val, exp_v, is_log, pm.is_stepped);
            BloodAaxDisplayDelegate disp(&mHandles.shared_handle, &mLock, pm.id, pm.min_val, pm.max_val, pm.is_stepped);
            auto* param = new AAX_CParameter<double>(
                pm.symbol,
                AAX_CString(pm.name),
                pm.def_val,
                taper,
                disp,
                pm.is_automatable
            );
            if (pm.is_stepped) {
                int64_t steps = static_cast<int64_t>(std::llround(pm.max_val - pm.min_val)) + 1;
                if (steps < 2) steps = 2;
                if (steps > 1024) steps = 1024;
                param->SetNumberOfSteps(static_cast<uint32_t>(steps));
                param->SetType(AAX_eParameterType_Discrete);
            } else {
                param->SetNumberOfSteps(256);
                param->SetType(AAX_eParameterType_Continuous);
            }
            std::string s8 = abbreviate_name(pm.name, 8);
            std::string s4 = abbreviate_name(pm.name, 4);
            if (!s8.empty()) param->AddShortenedName(AAX_CString(s8.c_str()));
            if (!s4.empty() && s4 != s8) param->AddShortenedName(AAX_CString(s4.c_str()));

            mParameterManager.AddParameter(param);
            mParamByAaxId[pm.symbol] = i;
            mAaxIdByParamId[pm.id] = pm.symbol;
            mParamIdsList.push_back(pm.id);
        }

        // Register buffered bypass packet on `mBypass` port.
        mPacketDispatcher.RegisterPacket(
            cDefaultMasterBypassID,
            AAX_FIELD_INDEX(BloodAaxContext, mBypass),
            this,
            &BloodAaxParameters::UpdateBypassPacket
        );

        // Activate Blood DSP engine with current host configuration.
        activate_blood_locked();
        return AAX_SUCCESS;
    }

    AAX_Result Uninitialize() AAX_OVERRIDE {
        teardown_blood();
        return AAX_CEffectParameters::Uninitialize();
    }

    AAX_Result UpdateParameterNormalizedValue(
        AAX_CParamID     iParameterID,
        double           iValue,
        AAX_EUpdateSource iSource
    ) AAX_OVERRIDE {
        AAX_Result res = AAX_CEffectParameters::UpdateParameterNormalizedValue(iParameterID, iValue, iSource);
        if (res != AAX_SUCCESS || !iParameterID) return res;

        if (std::strcmp(iParameterID, cDefaultMasterBypassID) == 0) {
            bool byp = (iValue > 0.5);
            mMasterBypass.store(byp, std::memory_order_release);
            if (mBypassParamIdx >= 0 && mHandles.shared_handle != 0) {
                double plain = byp ? 1.0 : 0.0;
                {
                    BloodLockGuard g(mLock);
                    if (mHandles.shared_handle != 0) {
                        blood_dsp_v1_param_set(mHandles.shared_handle, mBypassParamId, plain);
                    }
                }
                push_param_event(mBypassParamId, plain);
            }
            mPacketDispatcher.SetDirty(cDefaultMasterBypassID);
            sync_latency_if_changed();
            return res;
        }

        auto it = mParamByAaxId.find(iParameterID);
        if (it != mParamByAaxId.end()) {
            const uint32_t idx = it->second;
            const BloodParamMeta& pm = mProfile->params[idx];
            double plain = pm.def_val;
            if (AAX_IParameter* p = mParameterManager.GetParameterByID(iParameterID)) {
                p->GetValueAsDouble(&plain);
            }
            {
                BloodLockGuard g(mLock);
                if (mHandles.shared_handle != 0) {
                    blood_dsp_v1_param_set(mHandles.shared_handle, pm.id, plain);
                }
            }
            push_param_event(pm.id, plain);
            sync_latency_if_changed();
        }
        return res;
    }

    AAX_Result GenerateCoefficients() AAX_OVERRIDE {
        return AAX_CEffectParameters::GenerateCoefficients();
    }

    AAX_Result NotificationReceived(
        AAX_CTypeID inNotificationType,
        const void* inNotificationData,
        uint32_t    inNotificationDataSize
    ) AAX_OVERRIDE {
        switch (inNotificationType) {
            case AAX_eNotificationEvent_SideChainBeingConnected:
                mSidechainConnected.store(true, std::memory_order_release);
                break;
            case AAX_eNotificationEvent_SideChainBeingDisconnected:
                mSidechainConnected.store(false, std::memory_order_release);
                break;
            case AAX_eNotificationEvent_EnteringOfflineMode:
                set_offline_mode(true);
                break;
            case AAX_eNotificationEvent_ExitingOfflineMode:
                set_offline_mode(false);
                break;
            default:
                break;
        }
        return AAX_CEffectParameters::NotificationReceived(inNotificationType, inNotificationData, inNotificationDataSize);
    }

    AAX_Result ResetFieldData(
        AAX_CFieldIndex inFieldIndex,
        void*           oData,
        uint32_t        inDataSize
    ) const AAX_OVERRIDE {
        if (!oData) return AAX_ERROR_NULL_ARGUMENT;
        if (inFieldIndex == AAX_FIELD_INDEX(BloodAaxContext, mPrivateData)
            && inDataSize >= sizeof(BloodAaxPriv)) {
            auto* priv = static_cast<BloodAaxPriv*>(oData);
            priv->owner = const_cast<BloodAaxParameters*>(this);
            return AAX_SUCCESS;
        }
        std::memset(oData, 0, inDataSize);
        return AAX_SUCCESS;
    }

    /* ---- State Chunk Serialization (`'BDSP'`) ---- */

    AAX_Result GetNumberOfChunks(int32_t* oNumChunks) const AAX_OVERRIDE {
        if (!oNumChunks) return AAX_ERROR_NULL_ARGUMENT;
        *oNumChunks = 1;
        return AAX_SUCCESS;
    }

    AAX_Result GetChunkIDFromIndex(int32_t iIndex, AAX_CTypeID* oChunkID) const AAX_OVERRIDE {
        if (!oChunkID) return AAX_ERROR_NULL_ARGUMENT;
        if (iIndex != 0) return AAX_ERROR_INVALID_CHUNK_INDEX;
        *oChunkID = kBloodChunkID;
        return AAX_SUCCESS;
    }

    AAX_Result GetChunkSize(AAX_CTypeID iChunkID, uint32_t* oSize) const AAX_OVERRIDE {
        if (!oSize) return AAX_ERROR_NULL_ARGUMENT;
        if (iChunkID != kBloodChunkID) return AAX_ERROR_INVALID_CHUNK_ID;
        std::vector<uint8_t> snap;
        serialize_state_bytes(snap);
        {
            std::lock_guard<std::mutex> g(mChunkMtx);
            mCachedChunk = std::move(snap);
            *oSize = static_cast<uint32_t>(mCachedChunk.size());
        }
        return AAX_SUCCESS;
    }

    AAX_Result GetChunk(AAX_CTypeID iChunkID, AAX_SPlugInChunk* oChunk) const AAX_OVERRIDE {
        if (!oChunk) return AAX_ERROR_NULL_ARGUMENT;
        if (iChunkID != kBloodChunkID) return AAX_ERROR_INVALID_CHUNK_ID;
        std::lock_guard<std::mutex> g(mChunkMtx);
        if (mCachedChunk.empty()) {
            serialize_state_bytes(mCachedChunk);
        }
        oChunk->fSize = static_cast<int32_t>(mCachedChunk.size());
        oChunk->fVersion = 1;
        oChunk->fChunkID = kBloodChunkID;
        oChunk->fManufacturerID = fourcc_of(mAaxMeta->manufacturer);
        oChunk->fProductID = fourcc_of(mAaxMeta->product);
        oChunk->fPlugInID = mAaxMeta->stem_count > 0 ? fourcc_of(mAaxMeta->stems[0].native_id) : 0;
        std::memset(oChunk->fName, 0, sizeof(oChunk->fName));
        std::strncpy(reinterpret_cast<char*>(oChunk->fName), "BloodDSP", sizeof(oChunk->fName) - 1u);
        if (!mCachedChunk.empty()) {
            std::memcpy(oChunk->fData, mCachedChunk.data(), mCachedChunk.size());
        }
        return AAX_SUCCESS;
    }

    AAX_Result SetChunk(AAX_CTypeID iChunkID, const AAX_SPlugInChunk* iChunk) AAX_OVERRIDE {
        if (!iChunk) return AAX_ERROR_NULL_ARGUMENT;
        if (iChunkID != kBloodChunkID) return AAX_ERROR_INVALID_CHUNK_ID;
        if (iChunk->fSize <= 0) return AAX_SUCCESS;

        const auto* raw = reinterpret_cast<const uint8_t*>(iChunk->fData);
        const size_t raw_len = static_cast<size_t>(iChunk->fSize);

        bool loaded_bypass = false;
        const uint8_t* payload = raw;
        size_t payload_len = raw_len;

        if (raw_len >= 8u
            && raw[0] == kChunkMagic[0] && raw[1] == kChunkMagic[1]
            && raw[2] == kChunkMagic[2] && raw[3] == kChunkMagic[3]) {
            loaded_bypass = (raw[4] != 0u);
            payload = raw + 8u;
            payload_len = raw_len - 8u;
        }

        if (payload_len > 0u && mHandles.shared_handle != 0) {
            struct MemReadCtx {
                const uint8_t* data;
                size_t         len;
                size_t         pos;
            } rctx{ payload, payload_len, 0u };

            BloodStreamV1 stream{};
            stream.ctx = &rctx;
            stream.read_fn = [](void* ctx, uint8_t* buf, uint64_t cap) -> int64_t {
                auto* r = static_cast<MemReadCtx*>(ctx);
                if (!r || !buf || r->pos >= r->len) return 0;
                size_t avail = r->len - r->pos;
                size_t take = (static_cast<size_t>(cap) < avail) ? static_cast<size_t>(cap) : avail;
                std::memcpy(buf, r->data + r->pos, take);
                r->pos += take;
                return static_cast<int64_t>(take);
            };
            stream.write_fn = nullptr;

            BloodLockGuard g(mLock);
            if (mHandles.shared_handle != 0) {
                int32_t rc = blood_dsp_v1_state_load(&mHandles, &stream, 0u);
                if (rc != BLOOD_OK && rc != BLOOD_OK_DECLINED) {
                    return AAX_ERROR_MALFORMED_CHUNK;
                }
            }
        }

        // Sync AAX parameters from restored Blood state.
        mMasterBypass.store(loaded_bypass, std::memory_order_release);
        if (mBypassParamIdx >= 0 && mHandles.shared_handle != 0) {
            double bp = loaded_bypass ? 1.0 : 0.0;
            BloodLockGuard g(mLock);
            blood_dsp_v1_param_get(mHandles.shared_handle, mBypassParamId, &bp);
            loaded_bypass = (bp > 0.5);
            mMasterBypass.store(loaded_bypass, std::memory_order_release);
        }
        SetParameterNormalizedValue(cDefaultMasterBypassID, loaded_bypass ? 1.0 : 0.0);

        for (uint32_t i = 0; i < mProfile->param_count; ++i) {
            if (static_cast<int32_t>(i) == mBypassParamIdx) continue;
            const BloodParamMeta& pm = mProfile->params[i];
            double plain = pm.def_val;
            {
                BloodLockGuard g(mLock);
                if (mHandles.shared_handle != 0) {
                    blood_dsp_v1_param_get(mHandles.shared_handle, pm.id, &plain);
                }
            }
            if (AAX_IParameter* p = mParameterManager.GetParameterByID(pm.symbol)) {
                double norm = 0.0;
                if (p->GetNormalizedValueFromDouble(plain, &norm)) {
                    SetParameterNormalizedValue(pm.symbol, norm);
                }
            }
        }
        ++mNumPlugInChanges;
        sync_latency_if_changed();
        return AAX_SUCCESS;
    }

    AAX_Result CompareActiveChunk(const AAX_SPlugInChunk* iChunkP, AAX_CBoolean* oIsEqual) const AAX_OVERRIDE {
        if (!iChunkP || !oIsEqual) return AAX_ERROR_NULL_ARGUMENT;
        if (iChunkP->fChunkID != kBloodChunkID) {
            *oIsEqual = false;
            return AAX_ERROR_INVALID_CHUNK_ID;
        }
        std::vector<uint8_t> cur;
        serialize_state_bytes(cur);
        bool eq = (iChunkP->fSize == static_cast<int32_t>(cur.size()))
               && (cur.empty() || std::memcmp(cur.data(), iChunkP->fData, cur.size()) == 0);
        *oIsEqual = eq ? 1 : 0;
        return AAX_SUCCESS;
    }

    /* ---- GUI Custom-Data Bridge ---- */

    AAX_Result GetCustomData(
        AAX_CTypeID iDataBlockID,
        uint32_t    inDataSize,
        void*       oData,
        uint32_t*   oDataWritten
    ) const AAX_OVERRIDE {
        if (iDataBlockID == kBloodGuiBridgeDataID) {
            if (!oData || inDataSize < sizeof(BloodAaxGuiBridgeInfo)) {
                return AAX_ERROR_ARGUMENT_BUFFER_OVERFLOW;
            }
            auto* out = static_cast<BloodAaxGuiBridgeInfo*>(oData);
            out->shared_handle = mHandles.shared_handle;
            out->shared_mutex  = const_cast<BloodSharedLock&>(mLock).native_ptr();
            out->owner         = const_cast<BloodAaxParameters*>(this);
            out->plugin_index  = mPluginIndex;
            if (oDataWritten) *oDataWritten = sizeof(BloodAaxGuiBridgeInfo);
            return AAX_SUCCESS;
        }
        return AAX_CEffectParameters::GetCustomData(iDataBlockID, inDataSize, oData, oDataWritten);
    }

    /* ---- Helpers Called by GUI & RT Callback ---- */

    const BloodPluginProfile* profile() const { return mProfile; }
    const BloodAaxPluginMeta* aax_meta() const { return mAaxMeta; }
    const std::vector<uint32_t>& param_ids() const { return mParamIdsList; }

    const char* aax_id_for_param(uint32_t param_id) const {
        auto it = mAaxIdByParamId.find(param_id);
        return (it != mAaxIdByParamId.end()) ? it->second.c_str() : nullptr;
    }

    bool param_plain_to_norm(uint32_t param_id, double plain, double* out_norm) const {
        const char* aid = aax_id_for_param(param_id);
        if (!aid || !out_norm) return false;
        if (std::strcmp(aid, cDefaultMasterBypassID) == 0) {
            *out_norm = (plain > 0.5) ? 1.0 : 0.0;
            return true;
        }
        const AAX_IParameter* p = mParameterManager.GetParameterByID(aid);
        if (!p) return false;
        return p->GetNormalizedValueFromDouble(plain, out_norm);
    }

    void push_gui_midi(uint8_t status, uint8_t d1, uint8_t d2) {
        uint32_t h = mMidiHead.load(std::memory_order_relaxed);
        uint32_t next = (h + 1u) & kBloodAaxMidiRingMask;
        if (next == mMidiTail.load(std::memory_order_acquire)) return;
        mMidiRing[h] = GuiMidiMsg{ status, d1, d2, 0u };
        mMidiHead.store(next, std::memory_order_release);
    }

    void process_rt(const BloodAaxContext* ctx) {
        if (!ctx || !ctx->mBufferLength || !mActivated || mHandles.audio_handle == 0) return;
        const int32_t total_frames_i = *ctx->mBufferLength;
        if (total_frames_i <= 0) return;
        const uint32_t total_frames = static_cast<uint32_t>(total_frames_i);

        thread_local bool tl_entered = false;
        if (!tl_entered) {
            BLOOD_RT_THREAD_ENTER();
            tl_entered = true;
        }

        const bool is_midi_fx = mAaxMeta->is_midi_effect;
        const bool is_inst = mAaxMeta->is_instrument;
        const uint32_t main_in_ch = mMainInCh;
        const uint32_t main_out_ch = mMainOutCh;
        const bool host_bypass = (ctx->mBypass && (*ctx->mBypass != 0)) || mMasterBypass.load(std::memory_order_acquire);

        // If previously trapped, fail-safe zero outputs without touching Blood again.
        if (mFaulted.load(std::memory_order_acquire)) {
            zero_all_outputs(ctx, total_frames);
            return;
        }

        // Shim-level soft bypass when plugin does not own a native bypass param.
        if (host_bypass && mBypassParamIdx < 0) {
            if (!is_inst && ctx->mAudioInputs && ctx->mAudioOutputs) {
                for (uint32_t c = 0; c < main_out_ch; ++c) {
                    float* dst = ctx->mAudioOutputs[c];
                    if (!dst) continue;
                    const uint32_t src_c = (c < main_in_ch) ? c : (main_in_ch > 0u ? main_in_ch - 1u : 0u);
                    const float* src = (main_in_ch > 0u) ? ctx->mAudioInputs[src_c] : nullptr;
                    if (src && src != dst) {
                        std::memmove(dst, src, static_cast<size_t>(total_frames) * sizeof(float));
                    } else if (!src) {
                        std::memset(dst, 0, static_cast<size_t>(total_frames) * sizeof(float));
                    }
                }
                zero_aux_outputs(ctx, total_frames);
            } else {
                zero_all_outputs(ctx, total_frames);
            }
            if (mAaxMeta->has_gr_meter && ctx->mMeters && ctx->mMeters[0]) {
                *ctx->mMeters[0] = 0.0f;
            }
            return;
        }

        // Collect transport once per callback from versioned `AAX_VTransport`.
        BloodTransportV1 transport{};
        bool has_transport = false;
        if (AAX_ITransport* tr = Transport()) {
            double bpm = 120.0;
            int32_t num = 4, den = 4;
            bool playing = false;
            bool looping = false;
            int64_t tick = 0, loop_s = 0, loop_e = 0, sample_loc = 0;
            if (tr->GetCurrentTempo(&bpm) == AAX_SUCCESS && bpm > 0.0) {
                transport.tempo_bpm = bpm;
                transport.flags |= (1u << 1); // HAS_TEMPO
                has_transport = true;
            }
            if (tr->GetCurrentMeter(&num, &den) == AAX_SUCCESS && num > 0 && den > 0) {
                transport.tsig_num = static_cast<uint16_t>(num);
                transport.tsig_denom = static_cast<uint16_t>(den);
                transport.flags |= (1u << 4); // HAS_TIME_SIGNATURE
                has_transport = true;
            }
            if (tr->IsTransportPlaying(&playing) == AAX_SUCCESS && playing) {
                transport.flags |= (1u << 0); // IS_PLAYING
                has_transport = true;
            }
            if (tr->GetCurrentTickPosition(&tick) == AAX_SUCCESS) {
                // Avid transport tick = 1/960000 of a quarter note.
                transport.song_pos_beats = static_cast<double>(tick) / 960000.0;
                transport.flags |= (1u << 2); // HAS_BEATS_TIMELINE
                has_transport = true;
            }
            if (tr->GetCurrentNativeSampleLocation(&sample_loc) == AAX_SUCCESS && mSampleRate > 0.0) {
                transport.song_pos_seconds = static_cast<double>(sample_loc) / mSampleRate;
                transport.flags |= (1u << 3); // HAS_SECONDS_TIMELINE
                has_transport = true;
            }
            if (tr->GetCurrentLoopPosition(&looping, &loop_s, &loop_e) == AAX_SUCCESS && looping) {
                transport.flags |= (1u << 5); // IS_LOOP_ACTIVE
                transport.loop_start_beats = static_cast<double>(loop_s) / 960000.0;
                transport.loop_end_beats = static_cast<double>(loop_e) / 960000.0;
            }
        }

        // Gather incoming events (param updates + GUI MIDI + AAX LocalInput MIDI).
        uint32_t in_ev_count = 0u;
        drain_param_events(in_ev_count);
        drain_gui_midi(in_ev_count);
        if (ctx->mMidiIn) {
            if (AAX_CMidiStream* ms = ctx->mMidiIn->GetNodeBuffer()) {
                if (ms->mBuffer && ms->mBufferSize > 0) {
                    collect_aax_midi(ms, total_frames, in_ev_count);
                }
            }
        }

        // Process in chunks <= kBloodAaxMaxFrames so even huge offline AudioSuite blocks stay zero-alloc.
        float block_in_peak = 0.0f;
        float block_out_peak = 0.0f;
        uint32_t offset = 0u;
        bool first_chunk = true;

        while (offset < total_frames) {
            const uint32_t n = std::min(total_frames - offset, kBloodAaxMaxFrames);
            const uint32_t chunk_ev_count = first_chunk ? in_ev_count : 0u;
            first_chunk = false;

            if (is_midi_fx) {
                // Pro Tools MIDI FX inserts pass audio straight through untouched.
                if (ctx->mAudioInputs && ctx->mAudioOutputs) {
                    for (uint32_t c = 0; c < main_out_ch; ++c) {
                        float* dst = ctx->mAudioOutputs[c];
                        const float* src = (c < main_in_ch) ? ctx->mAudioInputs[c] : nullptr;
                        if (dst && src && (dst + offset) != (src + offset)) {
                            std::memmove(dst + offset, src + offset, static_cast<size_t>(n) * sizeof(float));
                        }
                    }
                }
            }

            BloodAudioBusPtrsV1 in_buses[BLOOD_SHIM_MAX_BUSES]{};
            BloodAudioBusPtrsV1 out_buses[BLOOD_SHIM_MAX_BUSES]{};
            BloodInF32ChanV1    in_chans[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS]{};
            BloodOutF32ChanV1   out_chans[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS]{};
            uint32_t in_bus_cnt = 0u;
            uint32_t out_bus_cnt = 0u;

            if (!is_midi_fx && !is_inst && mProfile->in_bus_count > 0u) {
                in_bus_cnt = std::min(mProfile->in_bus_count, BLOOD_SHIM_MAX_BUSES);
                for (uint32_t b = 0; b < in_bus_cnt; ++b) {
                    const BloodAudioBusMeta& bm = mProfile->in_buses[b];
                    if (bm.is_sidechain) {
                        const uint32_t sc_ch = std::min(bm.channel_count, BLOOD_SHIM_MAX_CHANNELS_PER_BUS);
                        const float* sc_ptr = nullptr;
                        if (mHasSidechain && ctx->mSideChainIdx && ctx->mAudioInputs) {
                            const int32_t sc_idx = *ctx->mSideChainIdx;
                            if (sc_idx > 0 && (mSidechainConnected.load(std::memory_order_acquire) || sc_idx >= static_cast<int32_t>(main_in_ch))) {
                                sc_ptr = ctx->mAudioInputs[sc_idx];
                            }
                        }
                        uint64_t cmask = 0u;
                        for (uint32_t c = 0; c < sc_ch; ++c) {
                            if (sc_ptr) {
                                in_chans[b][c].ptr = sc_ptr + offset;
                            } else {
                                in_chans[b][c].ptr = mZeroScratch.data();
                                cmask |= (1ULL << c);
                            }
                        }
                        in_buses[b].in_f32 = in_chans[b];
                        in_buses[b].channel_count = sc_ch;
                        in_buses[b].sample_bits = 32u;
                        in_buses[b].constant_mask = cmask;
                    } else {
                        const uint32_t ch = std::min(main_in_ch, BLOOD_SHIM_MAX_CHANNELS_PER_BUS);
                        for (uint32_t c = 0; c < ch; ++c) {
                            float* scratch = mInScratch.data() + static_cast<size_t>(c) * kBloodAaxMaxFrames;
                            const float* src = (ctx->mAudioInputs && ctx->mAudioInputs[c]) ? (ctx->mAudioInputs[c] + offset) : nullptr;
                            if (src) {
                                std::memcpy(scratch, src, static_cast<size_t>(n) * sizeof(float));
                                if (mAaxMeta->has_gr_meter) {
                                    for (uint32_t k = 0; k < n; ++k) {
                                        float a = std::fabs(scratch[k]);
                                        if (a > block_in_peak) block_in_peak = a;
                                    }
                                }
                            } else {
                                std::memset(scratch, 0, static_cast<size_t>(n) * sizeof(float));
                            }
                            in_chans[b][c].ptr = scratch;
                        }
                        in_buses[b].in_f32 = in_chans[b];
                        in_buses[b].channel_count = ch;
                        in_buses[b].sample_bits = 32u;
                        in_buses[b].constant_mask = 0u;
                    }
                }
            }

            if (!is_midi_fx && mProfile->out_bus_count > 0u) {
                out_bus_cnt = std::min(mProfile->out_bus_count, BLOOD_SHIM_MAX_BUSES);
                uint32_t out_cursor = 0u;
                for (uint32_t b = 0; b < out_bus_cnt; ++b) {
                    const BloodAudioBusMeta& bm = mProfile->out_buses[b];
                    const uint32_t ch = (b == 0u)
                        ? std::min(main_out_ch, BLOOD_SHIM_MAX_CHANNELS_PER_BUS)
                        : std::min(bm.channel_count, BLOOD_SHIM_MAX_CHANNELS_PER_BUS);
                    for (uint32_t c = 0; c < ch; ++c) {
                        float* dst = (ctx->mAudioOutputs && out_cursor < kBloodAaxMaxTotalOutCh && ctx->mAudioOutputs[out_cursor])
                            ? (ctx->mAudioOutputs[out_cursor] + offset)
                            : mDummyOutScratch.data();
                        out_chans[b][c].ptr = dst;
                        ++out_cursor;
                    }
                    out_buses[b].out_f32 = out_chans[b];
                    out_buses[b].channel_count = ch;
                    out_buses[b].sample_bits = 32u;
                    out_buses[b].constant_mask = 0u;
                }
            }

            uint32_t out_ev_count = 0u;
            uint32_t out_sysex_used = 0u;
            uint32_t out_dropped = 0u;

            BloodProcessV1 proc{};
            proc.steady_time           = mSteadyTime;
            proc.frames_count          = n;
            proc.process_flags         = mOfflineMode.load(std::memory_order_acquire) ? BLOOD_PROCESS_OFFLINE : 0u;
            proc.transport             = has_transport ? &transport : nullptr;
            proc.audio_input_count     = in_bus_cnt;
            proc.audio_output_count    = out_bus_cnt;
            proc.audio_inputs          = in_bus_cnt > 0u ? in_buses : nullptr;
            proc.audio_outputs         = out_bus_cnt > 0u ? out_buses : nullptr;
            proc.in_events             = chunk_ev_count > 0u ? mInEvents.data() : nullptr;
            proc.in_event_count        = chunk_ev_count;
            proc.out_event_cap         = kBloodAaxMaxEvents;
            proc.out_events            = mOutEvents.data();
            proc.out_event_count       = &out_ev_count;
            proc.out_sysex_arena       = mOutSysexArena.data();
            proc.out_sysex_cap         = kBloodAaxSysexCap;
            proc.out_sysex_used        = &out_sysex_used;
            proc.out_dropped_events    = &out_dropped;

            BloodFtzGuard ftz = blood_ftz_enter();
            int32_t rc = blood_dsp_v1_process(mHandles.audio_handle, &proc);
            int32_t trap_code = BLOOD_RT_LAST_TRAP_CODE();
            blood_ftz_leave(ftz);

            if (trap_code != 0 || rc == BLOOD_TRAP_OR_FAULT) {
                blood_dsp_v1_unstrand_after_trap(mHandles.audio_handle);
                mFaulted.store(true, std::memory_order_release);
                zero_all_outputs(ctx, total_frames);
                return;
            }

            if (mAaxMeta->has_gr_meter && out_bus_cnt > 0u && ctx->mAudioOutputs) {
                for (uint32_t c = 0; c < main_out_ch; ++c) {
                    const float* dst = ctx->mAudioOutputs[c];
                    if (!dst) continue;
                    for (uint32_t k = 0; k < n; ++k) {
                        float a = std::fabs(dst[offset + k]);
                        if (a > block_out_peak) block_out_peak = a;
                    }
                }
            }

            if (ctx->mMidiOut && out_ev_count > 0u) {
                emit_aax_midi(ctx->mMidiOut, out_ev_count, offset);
            }

            mSteadyTime += static_cast<int64_t>(n);
            offset += n;
        }

        // Report CLGain gain-reduction meter tap (0.0 = 0 dB GR, 1.0 = full attenuation).
        if (mAaxMeta->has_gr_meter && ctx->mMeters && ctx->mMeters[0]) {
            float gr = 0.0f;
            if (block_in_peak > 1e-6f && block_out_peak < block_in_peak) {
                gr = 1.0f - (block_out_peak / block_in_peak);
                if (gr < 0.0f) gr = 0.0f;
                if (gr > 1.0f) gr = 1.0f;
            }
            *ctx->mMeters[0] = gr;
        }
    }

private:
    AAX_Result UpdateBypassPacket(AAX_CPacket& ioPacket) {
        int32_t* payload = ioPacket.GetPtr<int32_t>();
        if (payload) {
            *payload = mMasterBypass.load(std::memory_order_acquire) ? 1 : 0;
        }
        return AAX_SUCCESS;
    }

    void activate_blood_locked() {
        BloodLockGuard g(mLock);
        if (mHandles.shared_handle == 0 || mHandles.audio_handle == 0) return;
        if (mActivated) {
            blood_dsp_v1_deactivate(&mHandles);
            mActivated = false;
        }
        BloodChannelPairConfigV1 layout{};
        layout.input_channels  = (mAaxMeta->is_instrument || mAaxMeta->is_midi_effect) ? 0u : mMainInCh;
        layout.output_channels = mAaxMeta->is_midi_effect ? 0u : mMainOutCh;
        if (blood_dsp_v1_activate(&mHandles, mSampleRate, 1u, kBloodAaxMaxFrames, &layout) == BLOOD_OK) {
            mActivated = true;
            if (mOfflineMode.load(std::memory_order_acquire)) {
                blood_dsp_v1_set_render_mode(&mHandles, BLOOD_RENDER_OFFLINE);
            }
            uint32_t lat = blood_dsp_v1_latency_samples(mHandles.shared_handle);
            mLastLatency = lat;
            if (AAX_IController* ctrl = Controller()) {
                ctrl->SetSignalLatency(static_cast<int32_t>(lat));
            }
        }
    }

    void teardown_blood() {
        if (mHandles.shared_handle != 0 || mHandles.audio_handle != 0) {
            BloodLockGuard g(mLock);
            if (mActivated) {
                blood_dsp_v1_deactivate(&mHandles);
                mActivated = false;
            }
#if defined(BLOOD_AAX_HAS_GUI) && BLOOD_AAX_HAS_GUI
            if (mHandles.shared_handle != 0) {
#if defined(__APPLE__)
                blood_clap_gui_mac_drop_frame_cache(mHandles.shared_handle);
#elif defined(_WIN32)
                blood_clap_gui_win_drop_frame_cache(mHandles.shared_handle);
#endif
            }
#endif
            blood_dsp_v1_destroy(&mHandles);
            mHandles = BloodInstanceHandlesV1{0u, 0u};
        }
        if (mModuleAcquired) {
            mModuleAcquired = false;
            blood_module_release();
        }
    }

    void set_offline_mode(bool offline) {
        mOfflineMode.store(offline, std::memory_order_release);
        BloodLockGuard g(mLock);
        if (mHandles.shared_handle != 0 && mHandles.audio_handle != 0) {
            blood_dsp_v1_set_render_mode(&mHandles, offline ? BLOOD_RENDER_OFFLINE : BLOOD_RENDER_REALTIME);
        }
    }

    void sync_latency_if_changed() {
        uint32_t lat = 0u;
        {
            BloodLockGuard g(mLock);
            if (mHandles.shared_handle == 0) return;
            lat = blood_dsp_v1_latency_samples(mHandles.shared_handle);
        }
        if (lat != mLastLatency) {
            mLastLatency = lat;
            if (AAX_IController* ctrl = Controller()) {
                ctrl->SetSignalLatency(static_cast<int32_t>(lat));
            }
        }
    }

    void serialize_state_bytes(std::vector<uint8_t>& out) const {
        out.clear();
        out.reserve(256u);
        out.push_back(kChunkMagic[0]);
        out.push_back(kChunkMagic[1]);
        out.push_back(kChunkMagic[2]);
        out.push_back(kChunkMagic[3]);
        out.push_back(mMasterBypass.load(std::memory_order_acquire) ? 1u : 0u);
        out.push_back(0u);
        out.push_back(0u);
        out.push_back(0u);

        BloodStreamV1 stream{};
        stream.ctx = &out;
        stream.read_fn = nullptr;
        stream.write_fn = [](void* ctx, const uint8_t* buf, uint64_t len) -> int64_t {
            auto* v = static_cast<std::vector<uint8_t>*>(ctx);
            if (!v || !buf) return 0;
            v->insert(v->end(), buf, buf + static_cast<size_t>(len));
            return static_cast<int64_t>(len);
        };

        BloodLockGuard g(const_cast<BloodSharedLock&>(mLock));
        if (mHandles.shared_handle != 0) {
            blood_dsp_v1_state_save(mHandles.shared_handle, &stream, 0u);
        }
    }

    void push_param_event(uint32_t param_id, double plain) {
        uint32_t h = mParamHead.load(std::memory_order_relaxed);
        uint32_t next = (h + 1u) & kBloodAaxParamRingMask;
        if (next == mParamTail.load(std::memory_order_acquire)) return;
        mParamRing[h] = ParamEventMsg{ param_id, plain };
        mParamHead.store(next, std::memory_order_release);
    }

    void drain_param_events(uint32_t& count) {
        while (count < kBloodAaxMaxEvents) {
            uint32_t t = mParamTail.load(std::memory_order_relaxed);
            if (t == mParamHead.load(std::memory_order_acquire)) break;
            ParamEventMsg msg = mParamRing[t];
            mParamTail.store((t + 1u) & kBloodAaxParamRingMask, std::memory_order_release);
            BloodEventV1 ev{};
            ev.kind = BLOOD_EVT_PARAM_VALUE;
            ev.target_id = msg.param_id;
            ev.value = msg.plain;
            mInEvents[count++] = ev;
        }
    }

    void drain_gui_midi(uint32_t& count) {
        while (count < kBloodAaxMaxEvents) {
            uint32_t t = mMidiTail.load(std::memory_order_relaxed);
            if (t == mMidiHead.load(std::memory_order_acquire)) break;
            GuiMidiMsg msg = mMidiRing[t];
            mMidiTail.store((t + 1u) & kBloodAaxMidiRingMask, std::memory_order_release);
            push_midi_bytes_as_event(msg.status, msg.d1, msg.d2, 0u, count);
        }
    }

    void push_midi_bytes_as_event(uint8_t b0, uint8_t b1, uint8_t b2, uint32_t sample_off, uint32_t& count) {
        if (count >= kBloodAaxMaxEvents) return;
        const uint8_t hi = b0 & 0xF0u;
        const int16_t ch = static_cast<int16_t>(b0 & 0x0Fu);
        BloodEventV1 ev{};
        ev.sample_offset = sample_off;
        ev.channel = ch;
        if (hi == 0x90u && b2 > 0u) {
            ev.kind = BLOOD_EVT_NOTE_ON;
            ev.key = static_cast<int16_t>(b1 & 0x7Fu);
            ev.note_id = -1;
            ev.value = static_cast<double>(b2) / 127.0;
        } else if (hi == 0x80u || (hi == 0x90u && b2 == 0u)) {
            ev.kind = BLOOD_EVT_NOTE_OFF;
            ev.key = static_cast<int16_t>(b1 & 0x7Fu);
            ev.note_id = -1;
            ev.value = static_cast<double>(b2) / 127.0;
        } else {
            ev.kind = BLOOD_EVT_MIDI1;
            ev.midi_bytes[0] = b0;
            ev.midi_bytes[1] = b1;
            ev.midi_bytes[2] = b2;
            ev.midi_bytes[3] = 0u;
        }
        mInEvents[count++] = ev;
    }

    void collect_aax_midi(const AAX_CMidiStream* ms, uint32_t max_frames, uint32_t& count) {
        for (uint32_t i = 0; i < ms->mBufferSize && count < kBloodAaxMaxEvents; ++i) {
            const AAX_CMidiPacket& pkt = ms->mBuffer[i];
            if (pkt.mLength == 0u) continue;
            uint32_t off = (pkt.mTimestamp < max_frames) ? pkt.mTimestamp : (max_frames > 0u ? max_frames - 1u : 0u);
            const uint8_t b0 = pkt.mData[0];

            // SysEx stream reassembly (AAX chunks SysEx into <= 4-byte packets).
            if (b0 == 0xF0u || mInSysexLen > 0u) {
                uint32_t len = std::min<uint32_t>(pkt.mLength, 4u);
                for (uint32_t k = 0; k < len; ++k) {
                    uint8_t byte = pkt.mData[k];
                    if (mInSysexLen < kBloodAaxSysexCap) {
                        mInSysexBuf[mInSysexLen++] = byte;
                    }
                    if (byte == 0xF7u) {
                        if (count < kBloodAaxMaxEvents) {
                            BloodEventV1 ev{};
                            ev.kind = BLOOD_EVT_MIDI_SYSEX;
                            ev.sample_offset = off;
                            ev.sysex_ptr = mInSysexBuf.data();
                            ev.sysex_size = mInSysexLen;
                            mInEvents[count++] = ev;
                        }
                        mInSysexLen = 0u;
                        break;
                    }
                }
                continue;
            }

            uint8_t b1 = pkt.mLength >= 2u ? pkt.mData[1] : 0u;
            uint8_t b2 = pkt.mLength >= 3u ? pkt.mData[2] : 0u;
            push_midi_bytes_as_event(b0, b1, b2, off, count);
        }
    }

    void emit_aax_midi(AAX_IMIDINode* node, uint32_t out_count, uint32_t chunk_offset) {
        for (uint32_t i = 0; i < out_count; ++i) {
            const BloodEventV1& ev = mOutEvents[i];
            AAX_CMidiPacket pkt{};
            pkt.mTimestamp = chunk_offset + ev.sample_offset;
            pkt.mIsImmediate = false;
            if (ev.kind == BLOOD_EVT_NOTE_ON) {
                int vel = static_cast<int>(std::llround(clamp01(ev.value) * 127.0));
                if (vel < 1) vel = 1;
                if (vel > 127) vel = 127;
                pkt.mLength = 3u;
                pkt.mData[0] = static_cast<uint8_t>(0x90u | (static_cast<uint32_t>(ev.channel) & 0x0Fu));
                pkt.mData[1] = static_cast<uint8_t>(ev.key & 0x7Fu);
                pkt.mData[2] = static_cast<uint8_t>(vel);
                node->PostMIDIPacket(&pkt);
            } else if (ev.kind == BLOOD_EVT_NOTE_OFF || ev.kind == BLOOD_EVT_NOTE_CHOKE) {
                int vel = static_cast<int>(std::llround(clamp01(ev.value) * 127.0));
                if (vel < 0) vel = 0;
                if (vel > 127) vel = 127;
                pkt.mLength = 3u;
                pkt.mData[0] = static_cast<uint8_t>(0x80u | (static_cast<uint32_t>(ev.channel) & 0x0Fu));
                pkt.mData[1] = static_cast<uint8_t>(ev.key & 0x7Fu);
                pkt.mData[2] = static_cast<uint8_t>(vel);
                node->PostMIDIPacket(&pkt);
            } else if (ev.kind == BLOOD_EVT_MIDI1) {
                const uint8_t hi = ev.midi_bytes[0] & 0xF0u;
                pkt.mLength = (hi == 0xC0u || hi == 0xD0u) ? 2u : 3u;
                pkt.mData[0] = ev.midi_bytes[0];
                pkt.mData[1] = ev.midi_bytes[1];
                pkt.mData[2] = ev.midi_bytes[2];
                node->PostMIDIPacket(&pkt);
            }
        }
    }

    void zero_aux_outputs(const BloodAaxContext* ctx, uint32_t frames) const {
        if (!ctx || !ctx->mAudioOutputs) return;
        uint32_t cursor = mMainOutCh;
        for (uint32_t b = 1u; b < mProfile->out_bus_count; ++b) {
            const uint32_t ch = mProfile->out_buses[b].channel_count;
            for (uint32_t c = 0u; c < ch && cursor < kBloodAaxMaxTotalOutCh; ++c, ++cursor) {
                if (ctx->mAudioOutputs[cursor]) {
                    std::memset(ctx->mAudioOutputs[cursor], 0, static_cast<size_t>(frames) * sizeof(float));
                }
            }
        }
    }

    void zero_all_outputs(const BloodAaxContext* ctx, uint32_t frames) const {
        if (!ctx || !ctx->mAudioOutputs) return;
        uint32_t total = mMainOutCh;
        for (uint32_t b = 1u; b < mProfile->out_bus_count; ++b) {
            total += mProfile->out_buses[b].channel_count;
        }
        if (total > kBloodAaxMaxTotalOutCh) total = kBloodAaxMaxTotalOutCh;
        for (uint32_t c = 0u; c < total; ++c) {
            if (ctx->mAudioOutputs[c]) {
                std::memset(ctx->mAudioOutputs[c], 0, static_cast<size_t>(frames) * sizeof(float));
            }
        }
    }

    uint32_t                        mPluginIndex;
    const BloodPluginProfile*       mProfile;
    const BloodAaxPluginMeta*       mAaxMeta;
    mutable BloodSharedLock         mLock;
    BloodInstanceHandlesV1          mHandles;
    bool                            mModuleAcquired;
    bool                            mActivated;
    double                          mSampleRate;
    uint32_t                        mMainInCh;
    uint32_t                        mMainOutCh;
    bool                            mHasSidechain;
    int32_t                         mBypassParamIdx;
    uint32_t                        mBypassParamId;
    bool                            mBypassParamInverted;
    uint32_t                        mLastLatency;
    std::atomic<bool>               mSidechainConnected;
    std::atomic<bool>               mOfflineMode;
    std::atomic<bool>               mMasterBypass;
    std::atomic<bool>               mFaulted;
    int64_t                         mSteadyTime;

    std::unordered_map<std::string, uint32_t> mParamByAaxId;
    std::unordered_map<uint32_t, std::string> mAaxIdByParamId;
    std::vector<uint32_t>                     mParamIdsList;

    mutable std::mutex              mChunkMtx;
    mutable std::vector<uint8_t>    mCachedChunk;

    /* Pre-allocated RT-safe storage */
    std::vector<float>              mInScratch;
    std::vector<float>              mZeroScratch;
    std::vector<float>              mDummyOutScratch;
    std::vector<BloodEventV1>       mInEvents;
    std::vector<BloodEventV1>       mOutEvents;
    std::vector<uint8_t>            mOutSysexArena;
    std::vector<uint8_t>            mInSysexBuf;
    uint32_t                        mInSysexLen;

    GuiMidiMsg                      mMidiRing[kBloodAaxMidiRingCap]{};
    std::atomic<uint32_t>           mMidiHead;
    std::atomic<uint32_t>           mMidiTail;

    ParamEventMsg                   mParamRing[kBloodAaxParamRingCap]{};
    std::atomic<uint32_t>           mParamHead;
    std::atomic<uint32_t>           mParamTail;
};

void AAX_CALLBACK BloodAaxProcessProc(
    BloodAaxContext* const inInstancesBegin[],
    const void*            inInstancesEnd
) {
    for (BloodAaxContext* const* walk = inInstancesBegin; walk < inInstancesEnd; ++walk) {
        const BloodAaxContext* ctx = *walk;
        if (!ctx || !ctx->mPrivateData || !ctx->mPrivateData->owner) continue;
        ctx->mPrivateData->owner->process_rt(ctx);
    }
}

/* ============================================================================
 * `BloodAaxGui` (macOS `NSView` & Windows `HWND` Canvas2D Native GUI)
 * ============================================================================ */

#if defined(BLOOD_AAX_HAS_GUI) && BLOOD_AAX_HAS_GUI

class BloodAaxGui final : public AAX_CEffectGUI {
public:
    explicit BloodAaxGui(uint32_t plugin_index)
        : mPluginIndex(plugin_index < BLOOD_PLUGIN_PROFILE_COUNT ? plugin_index : 0u)
        , mBridge{0u, nullptr, nullptr, mPluginIndex}
        , mScaleFactor(1.0f)
        , mLogicalW(800u)
        , mLogicalH(500u)
#if defined(__APPLE__)
        , mGui(nullptr)
#elif defined(_WIN32)
        , mGui(nullptr)
#endif
    {}

    ~BloodAaxGui() AAX_OVERRIDE {
        // Detach view container before `AAX_CEffectGUI::~AAX_CEffectGUI()` runs so
        // the base destructor never calls virtual `DeleteViewContainer()`.
        SetViewContainer(nullptr);
    }

    template <uint32_t Index>
    static AAX_IEffectGUI* AAX_CALLBACK Create() {
        return new BloodAaxGui(Index);
    }

    void CreateViewContents() AAX_OVERRIDE {
        query_bridge();
        if (mBridge.shared_handle != 0) {
            uint32_t w = 0u, h = 0u;
            if (blood_dsp_v1_gui_size(mBridge.shared_handle, &w, &h) == BLOOD_OK && w > 0u && h > 0u) {
                mLogicalW = w;
                mLogicalH = h;
            }
        }
    }

    void CreateViewContainer() AAX_OVERRIDE {
        DeleteViewContainer();
        query_bridge();
        if (mBridge.shared_handle == 0 || !mBridge.owner) return;

        AAX_IViewContainer* vc = GetViewContainer();
        if (!vc) return;
        float scale = 1.0f;
        if (vc->GetScalingFactor(&scale) == AAX_SUCCESS && scale > 0.25f && scale <= 8.0f) {
            mScaleFactor = scale;
        }

        const auto& pids = mBridge.owner->param_ids();
        const uint32_t* pid_ptr = pids.empty() ? nullptr : pids.data();
        const uint32_t pid_cnt = static_cast<uint32_t>(pids.size());

#if defined(__APPLE__)
        if (GetViewContainerType() == AAX_eViewContainer_Type_NSView) {
            mGui = blood_clap_gui_mac_create_ex(
                mBridge.shared_handle,
                static_cast<pthread_mutex_t*>(mBridge.shared_mutex),
                mBridge.owner->profile()->name,
                &BloodAaxGui::OnGuiMidi,
                this,
                pid_ptr,
                pid_cnt,
                &BloodAaxGui::OnGuiParam,
                this
            );
            if (mGui) {
                blood_clap_gui_mac_set_context_menu_cb(mGui, &BloodAaxGui::OnGuiContextMenu, this);
                uint32_t lw = 0u, lh = 0u;
                if (blood_clap_gui_mac_get_logical_size(mGui, &lw, &lh) && lw > 0u && lh > 0u) {
                    mLogicalW = lw;
                    mLogicalH = lh;
                }
                blood_clap_gui_mac_set_parent(mGui, GetViewContainerPtr());
                blood_clap_gui_mac_show(mGui);
            }
        }
#elif defined(_WIN32)
        if (GetViewContainerType() == AAX_eViewContainer_Type_HWND) {
            mGui = blood_clap_gui_win_create_ex(
                mBridge.shared_handle,
                mBridge.shared_mutex,
                mBridge.owner->profile()->name,
                &BloodAaxGui::OnGuiMidi,
                this,
                pid_ptr,
                pid_cnt,
                &BloodAaxGui::OnGuiParam,
                this
            );
            if (mGui) {
                blood_clap_gui_win_set_context_menu_cb(mGui, &BloodAaxGui::OnGuiContextMenu, this);
                uint32_t lw = 0u, lh = 0u;
                if (blood_clap_gui_win_get_logical_size(mGui, &lw, &lh) && lw > 0u && lh > 0u) {
                    mLogicalW = lw;
                    mLogicalH = lh;
                }
                blood_clap_gui_win_set_parent(mGui, GetViewContainerPtr());
                blood_clap_gui_win_set_size(
                    mGui,
                    static_cast<uint32_t>(std::lround(static_cast<float>(mLogicalW) * mScaleFactor)),
                    static_cast<uint32_t>(std::lround(static_cast<float>(mLogicalH) * mScaleFactor))
                );
                blood_clap_gui_win_show(mGui);
            }
        }
#endif
    }

    void DeleteViewContainer() AAX_OVERRIDE {
#if defined(__APPLE__)
        if (mGui) {
            blood_clap_gui_mac_hide(mGui);
            blood_clap_gui_mac_destroy(mGui);
            mGui = nullptr;
        }
#elif defined(_WIN32)
        if (mGui) {
            blood_clap_gui_win_hide(mGui);
            blood_clap_gui_win_destroy(mGui);
            mGui = nullptr;
        }
#endif
    }

    AAX_Result GetViewSize(AAX_Point* oViewSize) const AAX_OVERRIDE {
        if (!oViewSize) return AAX_ERROR_NULL_ARGUMENT;
        // CRITICAL: `AAX_Point` stores `vert` (height) first, `horz` (width) second!
        float s = 1.0f;
#if defined(_WIN32)
        s = mScaleFactor;
#endif
        oViewSize->horz = static_cast<float>(mLogicalW) * s;
        oViewSize->vert = static_cast<float>(mLogicalH) * s;
        return AAX_SUCCESS;
    }

    AAX_Result GetMinimumViewSize(AAX_Point* oMinimumViewSize) const AAX_OVERRIDE {
        return GetViewSize(oMinimumViewSize);
    }

    AAX_Result TimerWakeup() AAX_OVERRIDE {
#if defined(__APPLE__)
        if (mGui) {
            blood_clap_gui_mac_idle(mGui);
        }
#endif
        return AAX_SUCCESS;
    }

    AAX_Result SetControlHighlightInfo(
        AAX_CParamID        iParameterID,
        AAX_CBoolean        iIsHighlighted,
        AAX_EHighlightColor iColor
    ) AAX_OVERRIDE {
        if (iParameterID) {
            if (iIsHighlighted) {
                mHighlights[iParameterID] = iColor;
            } else {
                mHighlights.erase(iParameterID);
            }
        }
        return AAX_SUCCESS;
    }

#if defined(AAX_SDK_2p10p0_REVISION)
    AAX_Result UpdateScalingFactor(IACFUnknown* /*inViewContainer*/, float inScalingFactor) AAX_OVERRIDE {
        if (inScalingFactor > 0.25f && inScalingFactor <= 8.0f) {
            mScaleFactor = inScalingFactor;
#if defined(_WIN32)
            if (mGui) {
                uint32_t pw = static_cast<uint32_t>(std::lround(static_cast<float>(mLogicalW) * mScaleFactor));
                uint32_t ph = static_cast<uint32_t>(std::lround(static_cast<float>(mLogicalH) * mScaleFactor));
                blood_clap_gui_win_set_size(mGui, pw, ph);
            }
#endif
            if (AAX_IViewContainer* vc = GetViewContainer()) {
                AAX_Point sz{};
                GetViewSize(&sz);
                vc->SetViewSize(sz);
            }
        }
        return AAX_SUCCESS;
    }
#endif

private:
    void query_bridge() {
        if (mBridge.shared_handle != 0) return;
        if (AAX_IEffectParameters* ep = GetEffectParameters()) {
            uint32_t written = 0u;
            ep->GetCustomData(kBloodGuiBridgeDataID, sizeof(mBridge), &mBridge, &written);
        }
    }

    static void OnGuiMidi(void* ud, uint8_t status, uint8_t d1, uint8_t d2) {
        auto* self = static_cast<BloodAaxGui*>(ud);
        if (self && self->mBridge.owner) {
            self->mBridge.owner->push_gui_midi(status, d1, d2);
        }
    }

    static void OnGuiParam(void* ud, uint32_t kind, uint32_t param_id, double plain) {
        auto* self = static_cast<BloodAaxGui*>(ud);
        if (!self || !self->mBridge.owner) return;
        AAX_IEffectParameters* ep = self->GetEffectParameters();
        const char* aid = self->mBridge.owner->aax_id_for_param(param_id);
        if (!ep || !aid) return;

        if (kind == BLOOD_CLAP_GUI_PARAM_GESTURE_BEGIN) {
            ep->TouchParameter(aid);
        } else if (kind == BLOOD_CLAP_GUI_PARAM_VALUE) {
            double norm = 0.0;
            if (self->mBridge.owner->param_plain_to_norm(param_id, plain, &norm)) {
                ep->SetParameterNormalizedValue(aid, norm);
            }
        } else if (kind == BLOOD_CLAP_GUI_PARAM_GESTURE_END) {
            ep->ReleaseParameter(aid);
        }
    }

    static bool OnGuiContextMenu(void* ud, bool has_param, uint32_t param_id, int32_t /*x*/, int32_t /*y*/) {
        auto* self = static_cast<BloodAaxGui*>(ud);
        if (!self || !has_param || !self->mBridge.owner) return false;
        AAX_IViewContainer* vc = self->GetViewContainer();
        const char* aid = self->mBridge.owner->aax_id_for_param(param_id);
        if (!vc || !aid) return false;
        uint32_t mods = 0u;
        vc->GetModifiers(&mods);
        AAX_Result r = vc->HandleParameterMouseDown(aid, mods | AAX_eModifiers_SecondaryButton);
        return (r == AAX_SUCCESS);
    }

    uint32_t                                           mPluginIndex;
    BloodAaxGuiBridgeInfo                              mBridge;
    float                                              mScaleFactor;
    uint32_t                                           mLogicalW;
    uint32_t                                           mLogicalH;
    std::unordered_map<std::string, AAX_EHighlightColor> mHighlights;
#if defined(__APPLE__)
    BloodClapGuiMac*                                   mGui;
#elif defined(_WIN32)
    BloodClapGuiWin*                                   mGui;
#endif
};

#endif /* BLOOD_AAX_HAS_GUI */

/* ============================================================================
 * Suite Factory Trampolines (`0..15` — matching `BLOOD_SHIM_MAX_SUITE`)
 * ============================================================================ */

using ParamsFactoryFn = AAX_CEffectParameters* (AAX_CALLBACK *)();
constexpr ParamsFactoryFn kParamsFactories[BLOOD_SHIM_MAX_SUITE] = {
    &BloodAaxParameters::Create<0>,  &BloodAaxParameters::Create<1>,
    &BloodAaxParameters::Create<2>,  &BloodAaxParameters::Create<3>,
    &BloodAaxParameters::Create<4>,  &BloodAaxParameters::Create<5>,
    &BloodAaxParameters::Create<6>,  &BloodAaxParameters::Create<7>,
    &BloodAaxParameters::Create<8>,  &BloodAaxParameters::Create<9>,
    &BloodAaxParameters::Create<10>, &BloodAaxParameters::Create<11>,
    &BloodAaxParameters::Create<12>, &BloodAaxParameters::Create<13>,
    &BloodAaxParameters::Create<14>, &BloodAaxParameters::Create<15>,
};

#if defined(BLOOD_AAX_HAS_GUI) && BLOOD_AAX_HAS_GUI
using GuiFactoryFn = AAX_IEffectGUI* (AAX_CALLBACK *)();
constexpr GuiFactoryFn kGuiFactories[BLOOD_SHIM_MAX_SUITE] = {
    &BloodAaxGui::Create<0>,  &BloodAaxGui::Create<1>,
    &BloodAaxGui::Create<2>,  &BloodAaxGui::Create<3>,
    &BloodAaxGui::Create<4>,  &BloodAaxGui::Create<5>,
    &BloodAaxGui::Create<6>,  &BloodAaxGui::Create<7>,
    &BloodAaxGui::Create<8>,  &BloodAaxGui::Create<9>,
    &BloodAaxGui::Create<10>, &BloodAaxGui::Create<11>,
    &BloodAaxGui::Create<12>, &BloodAaxGui::Create<13>,
    &BloodAaxGui::Create<14>, &BloodAaxGui::Create<15>,
};
#endif

} // namespace

/* ============================================================================
 * Avid AAX Entrypoint: `GetEffectDescriptions(AAX_ICollection*)`
 * ============================================================================ */

AAX_Result GetEffectDescriptions(AAX_ICollection* outCollection) {
    if (!outCollection) return AAX_ERROR_NULL_OBJECT;
    if (BLOOD_PLUGIN_PROFILE_COUNT == 0u || BLOOD_AAX_PLUGIN_COUNT == 0u) {
        return AAX_ERROR_NULL_OBJECT;
    }

    const BloodPluginProfile* p0 = &kBloodPlugins[0];
    AAX_Result err = outCollection->SetManufacturerName(p0->vendor ? p0->vendor : "Blood DSP");
    if (err != AAX_SUCCESS) return err;

    const char* pkg_name = p0->name ? p0->name : "BloodPlugin";
    err = outCollection->AddPackageName(pkg_name);
    if (err != AAX_SUCCESS) return err;
    // Avid mandates at least one package name variant <= 16 chars (used for Presets folder).
    std::string pkg_short = abbreviate_name(pkg_name, 16);
    if (!pkg_short.empty() && pkg_short != pkg_name) {
        outCollection->AddPackageName(pkg_short.c_str());
    }
    err = outCollection->SetPackageVersion(parse_semver_u32(p0->version));
    if (err != AAX_SUCCESS) return err;

    const uint32_t plugin_cnt = std::min<uint32_t>(
        std::min<uint32_t>(BLOOD_PLUGIN_PROFILE_COUNT, BLOOD_AAX_PLUGIN_COUNT),
        BLOOD_SHIM_MAX_SUITE
    );

    for (uint32_t pidx = 0; pidx < plugin_cnt; ++pidx) {
        const BloodPluginProfile* pr = &kBloodPlugins[pidx];
        const BloodAaxPluginMeta* am = &kBloodAaxPlugins[pidx];
        const bool has_sc = profile_has_sidechain(pr);
        const bool has_midi_in = pr->has_note_in || am->is_instrument || am->is_midi_effect;
        const bool has_midi_out = pr->has_note_out || am->is_midi_effect;

        AAX_IEffectDescriptor* edesc = outCollection->NewDescriptor();
        if (!edesc) return AAX_ERROR_NULL_OBJECT;

        const char* ename = pr->name ? pr->name : "BloodPlugin";
        edesc->AddName(ename);
        std::string n31 = abbreviate_name(ename, 31);
        std::string n16 = abbreviate_name(ename, 16);
        std::string n8  = abbreviate_name(ename, 8);
        if (!n31.empty() && n31 != ename) edesc->AddName(n31.c_str());
        if (!n16.empty() && n16 != n31 && n16 != ename) edesc->AddName(n16.c_str());
        if (!n8.empty()  && n8 != n16) edesc->AddName(n8.c_str());

        edesc->AddCategory(am->category_mask);

        if (am->pagetable_file && am->pagetable_file[0] != '\0') {
            edesc->AddResourceInfo(AAX_eResourceType_PageTable, am->pagetable_file);
        }

        // Effect-level properties
        if (AAX_IPropertyMap* eprops = edesc->NewPropertyMap()) {
            eprops->AddProperty(AAX_eProperty_UsesTransport, 1);
            if (has_sc && am->has_audiosuite) {
                eprops->AddProperty(AAX_eProperty_SupportsSideChainInput, 1);
            }
            edesc->SetProperties(eprops);
        }

        // GR Meter descriptor on dynamics plugins
        if (am->has_gr_meter) {
            if (AAX_IPropertyMap* mprops = edesc->NewPropertyMap()) {
                mprops->AddProperty(AAX_eProperty_Meter_Type, AAX_eMeterType_CLGain);
                mprops->AddProperty(AAX_eProperty_Meter_Orientation, AAX_eMeterOrientation_TopRight);
                mprops->AddProperty(AAX_eProperty_Meter_Ballistics, AAX_eMeterBallisticType_Host);
                edesc->AddMeterDescription(kBloodGrMeterID, "Gain Reduction", mprops);
            }
        }

        // Data model & optional GUI factory procs
        err = edesc->AddProcPtr(reinterpret_cast<void*>(kParamsFactories[pidx]), kAAX_ProcPtrID_Create_EffectParameters);
        if (err != AAX_SUCCESS) return err;
#if defined(BLOOD_AAX_HAS_GUI) && BLOOD_AAX_HAS_GUI
        err = edesc->AddProcPtr(reinterpret_cast<void*>(kGuiFactories[pidx]), kAAX_ProcPtrID_Create_EffectGUI);
        if (err != AAX_SUCCESS) return err;
#endif

        // Register one AAX_IComponentDescriptor per supported stem configuration.
        for (uint32_t s = 0; s < am->stem_count; ++s) {
            const BloodAaxStemMeta& st = am->stems[s];
            AAX_IComponentDescriptor* cdesc = edesc->NewComponentDescriptor();
            if (!cdesc) return AAX_ERROR_NULL_OBJECT;

            // Zero-gap field registration across all 9 fields of `BloodAaxContext`.
            err = cdesc->AddAudioIn(AAX_FIELD_INDEX(BloodAaxContext, mAudioInputs));
            if (err != AAX_SUCCESS) return err;
            err = cdesc->AddAudioOut(AAX_FIELD_INDEX(BloodAaxContext, mAudioOutputs));
            if (err != AAX_SUCCESS) return err;
            err = cdesc->AddAudioBufferLength(AAX_FIELD_INDEX(BloodAaxContext, mBufferLength));
            if (err != AAX_SUCCESS) return err;

            if (has_sc) {
                err = cdesc->AddSideChainIn(AAX_FIELD_INDEX(BloodAaxContext, mSideChainIdx));
            } else {
                err = cdesc->AddPrivateData(AAX_FIELD_INDEX(BloodAaxContext, mSideChainIdx), sizeof(void*));
            }
            if (err != AAX_SUCCESS) return err;

            if (has_midi_in) {
                err = cdesc->AddMIDINode(
                    AAX_FIELD_INDEX(BloodAaxContext, mMidiIn),
                    AAX_eMIDINodeType_LocalInput,
                    n16.empty() ? "MIDI In" : n16.c_str(),
                    0xFFFFu
                );
            } else {
                err = cdesc->AddPrivateData(AAX_FIELD_INDEX(BloodAaxContext, mMidiIn), sizeof(void*));
            }
            if (err != AAX_SUCCESS) return err;

            if (has_midi_out) {
                err = cdesc->AddMIDINode(
                    AAX_FIELD_INDEX(BloodAaxContext, mMidiOut),
                    AAX_eMIDINodeType_LocalOutput,
                    "MIDI Out",
                    0xFFFFu
                );
            } else {
                err = cdesc->AddPrivateData(AAX_FIELD_INDEX(BloodAaxContext, mMidiOut), sizeof(void*));
            }
            if (err != AAX_SUCCESS) return err;

            if (am->has_gr_meter) {
                AAX_CTypeID meter_ids[1] = { kBloodGrMeterID };
                err = cdesc->AddMeters(AAX_FIELD_INDEX(BloodAaxContext, mMeters), meter_ids, 1u);
            } else {
                err = cdesc->AddPrivateData(AAX_FIELD_INDEX(BloodAaxContext, mMeters), sizeof(void*));
            }
            if (err != AAX_SUCCESS) return err;

            err = cdesc->AddDataInPort(AAX_FIELD_INDEX(BloodAaxContext, mBypass), sizeof(int32_t));
            if (err != AAX_SUCCESS) return err;

            err = cdesc->AddPrivateData(
                AAX_FIELD_INDEX(BloodAaxContext, mPrivateData),
                sizeof(BloodAaxPriv),
                AAX_ePrivateDataOptions_DefaultOptions
            );
            if (err != AAX_SUCCESS) return err;

            // Auxiliary output stems (e.g., NineOhNine 10 mono voice outs).
            for (uint32_t b = 1u; b < pr->out_bus_count; ++b) {
                const BloodAudioBusMeta& ob = pr->out_buses[b];
                std::string aux_name = ob.name ? ob.name : "Aux";
                if (ob.channel_count == 1u && aux_name.find("Mono") == std::string::npos && aux_name.find("mono") == std::string::npos) {
                    aux_name += " (Mono)";
                } else if (ob.channel_count == 2u && aux_name.find("Stereo") == std::string::npos && aux_name.find("stereo") == std::string::npos) {
                    aux_name += " (Stereo)";
                }
                cdesc->AddAuxOutputStem(0, stem_format_for_channels(ob.channel_count), aux_name.c_str());
            }

            AAX_IPropertyMap* props = cdesc->NewPropertyMap();
            if (!props) return AAX_ERROR_NULL_OBJECT;
            props->AddProperty(AAX_eProperty_ManufacturerID, fourcc_of(am->manufacturer));
            props->AddProperty(AAX_eProperty_ProductID, fourcc_of(am->product));
            props->AddProperty(AAX_eProperty_PlugInID_Native, fourcc_of(st.native_id));
            if (st.audiosuite_id && st.audiosuite_id[0] != '\0') {
                props->AddProperty(AAX_eProperty_PlugInID_AudioSuite, fourcc_of(st.audiosuite_id));
            }
            props->AddProperty(AAX_eProperty_InputStemFormat, stem_format_for_channels(st.in_channels));
            props->AddProperty(AAX_eProperty_OutputStemFormat, stem_format_for_channels(st.out_channels));
            props->AddProperty(AAX_eProperty_SampleRate, AAX_eSampleRateMask_All);
            props->AddProperty(AAX_eProperty_CanBypass, 1);
            props->AddProperty(AAX_eProperty_Constraint_Location, AAX_eConstraintLocationMask_DataModel);
#if !defined(BLOOD_AAX_HAS_GUI) || !BLOOD_AAX_HAS_GUI
            props->AddProperty(AAX_eProperty_UsesClientGUI, 1);
#endif
            if (has_midi_in || am->is_instrument || am->is_midi_effect) {
                props->AddProperty(AAX_eProperty_Constraint_MultiMonoSupport, 0);
            }

            err = cdesc->AddProcessProc_Native(BloodAaxProcessProc, props);
            if (err != AAX_SUCCESS) return err;

            err = edesc->AddComponent(cdesc);
            if (err != AAX_SUCCESS) return err;
        }

        err = outCollection->AddEffect(pr->id ? pr->id : "com.blood-dsp.plugin", edesc);
        if (err != AAX_SUCCESS) return err;
    }

    return AAX_SUCCESS;
}
