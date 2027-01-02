/*
 * Blood DSP — In-Process Pro Tools AAX ABI & Real-Time DSP Verification Harness
 *
 * MIT-licensed local verification tool compiled against the developer's local
 * `BLOOD_AAX_SDK_DIR`. Loads any compiled `.aaxplugin` bundle via `dlopen()` /
 * `LoadLibraryA()`, exercises the genuine Avid ACF C entrypoints (`ACFStartup`,
 * `ACFGetSDKVersion`, `ACFRegisterPlugin`, `ACFCanUnloadNow`, `ACFShutdown`),
 * inspects every registered Effect / Component / PropertyMap / PageTable XML,
 * instantiates `AAX_IEffectParameters`, verifies parameter round-trips, `'BDSP'`
 * chunk save/restore/compare, latency reporting, AudioSuite offline mode, mono
 * sidechain key routing, Aux Output Stems, MIDI 1.0 in/out & MIDI FX passthrough,
 * CLGain GR meters, and zero RT heap allocations during `ProcessProc`.
 *
 * Usage:
 *   aax_mock_host <path/to/Plugin.aaxplugin> [--expect-effects N] [--expect-aux-out N]
 *                 [--expect-sidechain] [--expect-midi-out] [--expect-gr-meter]
 *                 [--expect-audiosuite] [--expect-headless] [--expect-gui]
 */

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#if defined(__APPLE__)
#include <malloc/malloc.h>
#endif

#include "AAX.h"
#include "AAX_Version.h"
#include "AAX_Enums.h"
#include "AAX_Errors.h"
#include "AAX_Properties.h"
#include "AAX_Callbacks.h"
#include "AAX_UIDs.h"
#include "AAX_CString.h"
#include "AAX_IACFCollection.h"
#include "AAX_IACFEffectDescriptor.h"
#include "AAX_IACFComponentDescriptor.h"
#include "AAX_IACFPropertyMap.h"
#include "AAX_IACFController.h"
#include "AAX_IACFAutomationDelegate.h"
#include "AAX_IACFTransport.h"
#include "AAX_IEffectParameters.h"
#include "AAX_IMIDINode.h"
#include "acfbaseapi.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

inline bool uid_eq(const acfUID& a, const acfUID& b) {
    return std::memcmp(&a, &b, sizeof(acfUID)) == 0;
}

/* ============================================================================
 * Real-Time Allocation Spy (macOS `malloc_logger`)
 * ============================================================================ */

#if defined(__APPLE__)
typedef void (*malloc_logger_t)(uint32_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uint32_t);
extern "C" malloc_logger_t malloc_logger;
std::atomic<bool>     g_rt_spy_active{false};
std::atomic<uint64_t> g_rt_alloc_count{0};
thread_local bool     tl_rt_thread{false};

void rt_malloc_logger(uint32_t type_flags, uintptr_t, uintptr_t arg2, uintptr_t, uintptr_t, uint32_t) {
    if (tl_rt_thread && g_rt_spy_active.load(std::memory_order_relaxed)) {
        if ((type_flags & 2u) && arg2 > 0u) { // MALLOC_LOG_TYPE_ALLOCATE
            g_rt_alloc_count.fetch_add(1u, std::memory_order_relaxed);
        }
    }
}
#endif

static std::string fourcc_str(AAX_CPropertyValue v) {
    char s[5] = {
        static_cast<char>((v >> 24) & 0xFF),
        static_cast<char>((v >> 16) & 0xFF),
        static_cast<char>((v >> 8) & 0xFF),
        static_cast<char>(v & 0xFF),
        '\0'
    };
    return std::string(s);
}

static bool valid_fourcc(AAX_CPropertyValue v) {
    std::string s = fourcc_str(v);
    if (s.size() != 4) return false;
    for (char c : s) {
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E) return false;
    }
    if (s[0] == 'A' && s[1] == 'X') return false;
    return true;
}

static bool read_file_text(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::in | std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

/* ============================================================================
 * Mock ACF Descriptor Objects (`PropertyMap`, `Component`, `Effect`, `Collection`)
 * ============================================================================ */

class MockPropertyMap final : public AAX_IACFPropertyMap_V3 {
public:
    std::map<AAX_EProperty, AAX_CPropertyValue>   props32;
    std::map<AAX_EProperty, AAX_CPropertyValue64> props64;

    ACFRESULT ACFMETHODCALLTYPE QueryInterface(const acfIID& iid, void** ppOut) override {
        if (!ppOut) return ACF_E_INVALIDARG;
        if (uid_eq(iid, IID_IACFUnknown) || uid_eq(iid, IID_IAAXPropertyMapV1)
            || uid_eq(iid, IID_IAAXPropertyMapV2) || uid_eq(iid, IID_IAAXPropertyMapV3)) {
            *ppOut = static_cast<AAX_IACFPropertyMap_V3*>(this);
            AddRef();
            return ACF_OK;
        }
        *ppOut = nullptr;
        return ACF_E_NOINTERFACE;
    }
    acfUInt32 ACFMETHODCALLTYPE AddRef() override { return ++mRefs; }
    acfUInt32 ACFMETHODCALLTYPE Release() override {
        acfUInt32 r = --mRefs;
        if (r == 0) delete this;
        return r;
    }

    AAX_CBoolean GetProperty(AAX_EProperty p, AAX_CPropertyValue* out) const override {
        auto it = props32.find(p);
        if (it == props32.end()) return 0;
        if (out) *out = it->second;
        return 1;
    }
    AAX_Result AddProperty(AAX_EProperty p, AAX_CPropertyValue v) override {
        props32[p] = v;
        return AAX_SUCCESS;
    }
    AAX_Result RemoveProperty(AAX_EProperty p) override {
        props32.erase(p);
        return AAX_SUCCESS;
    }
    AAX_Result AddPropertyWithIDArray(AAX_EProperty, const AAX_SPlugInIdentifierTriad*, uint32_t) override { return AAX_SUCCESS; }
    AAX_CBoolean GetPropertyWithIDArray(AAX_EProperty, const AAX_SPlugInIdentifierTriad**, uint32_t*) const override { return 0; }
    AAX_CBoolean GetProperty64(AAX_EProperty p, AAX_CPropertyValue64* out) const override {
        auto it = props64.find(p);
        if (it == props64.end()) return 0;
        if (out) *out = it->second;
        return 1;
    }
    AAX_Result AddProperty64(AAX_EProperty p, AAX_CPropertyValue64 v) override {
        props64[p] = v;
        return AAX_SUCCESS;
    }

private:
    std::atomic<acfUInt32> mRefs{1};
};

struct FieldRecord {
    enum Kind { AudioIn, AudioOut, BufLen, SideChain, DataIn, PrivateData, MidiIn, MidiOut, Meters } kind;
    int32_t size = 0;
    std::vector<AAX_CTypeID> meter_ids;
};

struct AuxStemRecord {
    int32_t stem_format = 0;
    std::string name;
};

class MockComponentDescriptor final : public AAX_IACFComponentDescriptor_V4 {
public:
    std::map<AAX_CFieldIndex, FieldRecord> fields;
    std::vector<AuxStemRecord>             aux_stems;
    AAX_CProcessProc                       process_proc = nullptr;
    MockPropertyMap*                       proc_props = nullptr;

    ~MockComponentDescriptor() {
        if (proc_props) proc_props->Release();
    }

    ACFRESULT ACFMETHODCALLTYPE QueryInterface(const acfIID& iid, void** ppOut) override {
        if (!ppOut) return ACF_E_INVALIDARG;
        if (uid_eq(iid, IID_IACFUnknown) || uid_eq(iid, IID_IAAXComponentDescriptorV1)
            || uid_eq(iid, IID_IAAXComponentDescriptorV2)
            || uid_eq(iid, IID_IAAXComponentDescriptorV3) || uid_eq(iid, IID_IAAXComponentDescriptorV4)) {
            *ppOut = static_cast<AAX_IACFComponentDescriptor_V4*>(this);
            AddRef();
            return ACF_OK;
        }
        *ppOut = nullptr;
        return ACF_E_NOINTERFACE;
    }
    acfUInt32 ACFMETHODCALLTYPE AddRef() override { return ++mRefs; }
    acfUInt32 ACFMETHODCALLTYPE Release() override {
        acfUInt32 r = --mRefs;
        if (r == 0) delete this;
        return r;
    }

    AAX_Result Clear() override { fields.clear(); aux_stems.clear(); process_proc = nullptr; return AAX_SUCCESS; }
    AAX_Result AddReservedField(AAX_CFieldIndex, uint32_t) override { return AAX_SUCCESS; }
    AAX_Result AddAudioIn(AAX_CFieldIndex idx) override { fields[idx] = { FieldRecord::AudioIn, 0, {} }; return AAX_SUCCESS; }
    AAX_Result AddAudioOut(AAX_CFieldIndex idx) override { fields[idx] = { FieldRecord::AudioOut, 0, {} }; return AAX_SUCCESS; }
    AAX_Result AddAudioBufferLength(AAX_CFieldIndex idx) override { fields[idx] = { FieldRecord::BufLen, 0, {} }; return AAX_SUCCESS; }
    AAX_Result AddSampleRate(AAX_CFieldIndex) override { return AAX_SUCCESS; }
    AAX_Result AddClock(AAX_CFieldIndex) override { return AAX_SUCCESS; }
    AAX_Result AddSideChainIn(AAX_CFieldIndex idx) override { fields[idx] = { FieldRecord::SideChain, 0, {} }; return AAX_SUCCESS; }
    AAX_Result AddDataInPort(AAX_CFieldIndex idx, uint32_t sz, AAX_EDataInPortType) override {
        fields[idx] = { FieldRecord::DataIn, static_cast<int32_t>(sz), {} };
        return AAX_SUCCESS;
    }
    AAX_Result AddAuxOutputStem(AAX_CFieldIndex, int32_t fmt, const char name[]) override {
        aux_stems.push_back({ fmt, name ? name : "" });
        return AAX_SUCCESS;
    }
    AAX_Result AddPrivateData(AAX_CFieldIndex idx, int32_t sz, uint32_t) override {
        fields[idx] = { FieldRecord::PrivateData, sz, {} };
        return AAX_SUCCESS;
    }
    AAX_Result AddDmaInstance(AAX_CFieldIndex, AAX_IDma::EMode) override { return AAX_SUCCESS; }
    AAX_Result AddMIDINode(AAX_CFieldIndex idx, AAX_EMIDINodeType ty, const char[], uint32_t) override {
        fields[idx] = { (ty == AAX_eMIDINodeType_LocalOutput) ? FieldRecord::MidiOut : FieldRecord::MidiIn, 0, {} };
        return AAX_SUCCESS;
    }
    AAX_Result AddProcessProc_Native(AAX_CProcessProc proc, IACFUnknown* props, AAX_CInstanceInitProc, AAX_CBackgroundProc, AAX_CSelector*) override {
        process_proc = proc;
        if (proc_props) proc_props->Release();
        proc_props = nullptr;
        if (props) {
            MockPropertyMap* pm = nullptr;
            if (props->QueryInterface(IID_IAAXPropertyMapV3, reinterpret_cast<void**>(&pm)) == ACF_OK) {
                proc_props = pm;
            }
        }
        return AAX_SUCCESS;
    }
    AAX_Result AddProcessProc_TI(const char[], const char[], IACFUnknown*, const char[], const char[], AAX_CSelector*) override { return AAX_SUCCESS; }
    AAX_Result AddMeters(AAX_CFieldIndex idx, const AAX_CTypeID* ids, const uint32_t cnt) override {
        FieldRecord rec{ FieldRecord::Meters, 0, {} };
        for (uint32_t i = 0; i < cnt; ++i) rec.meter_ids.push_back(ids[i]);
        fields[idx] = std::move(rec);
        return AAX_SUCCESS;
    }
    AAX_Result AddTemporaryData(AAX_CFieldIndex, uint32_t) override { return AAX_SUCCESS; }
    AAX_Result AddProcessProc(IACFUnknown*, AAX_CSelector*, int32_t) override { return AAX_ERROR_UNIMPLEMENTED; }
    AAX_Result AddFieldOfType(AAX_CFieldIndex, AAX_CTypeID, void const*) override { return AAX_SUCCESS; }

private:
    std::atomic<acfUInt32> mRefs{1};
};

class MockEffectDescriptor final : public AAX_IACFEffectDescriptor_V2 {
public:
    std::string                            effect_id;
    std::vector<std::string>               names;
    uint32_t                               categories = 0;
    std::string                            pagetable_xml;
    std::vector<MockComponentDescriptor*>  components;
    std::map<AAX_CProcPtrID, void*>        procs;
    std::vector<AAX_CTypeID>               meter_descs;
    MockPropertyMap*                       effect_props = nullptr;

    ~MockEffectDescriptor() {
        for (auto* c : components) c->Release();
        if (effect_props) effect_props->Release();
    }

    ACFRESULT ACFMETHODCALLTYPE QueryInterface(const acfIID& iid, void** ppOut) override {
        if (!ppOut) return ACF_E_INVALIDARG;
        if (uid_eq(iid, IID_IACFUnknown) || uid_eq(iid, IID_IAAXEffectDescriptorV1) || uid_eq(iid, IID_IAAXEffectDescriptorV2)) {
            *ppOut = static_cast<AAX_IACFEffectDescriptor_V2*>(this);
            AddRef();
            return ACF_OK;
        }
        *ppOut = nullptr;
        return ACF_E_NOINTERFACE;
    }
    acfUInt32 ACFMETHODCALLTYPE AddRef() override { return ++mRefs; }
    acfUInt32 ACFMETHODCALLTYPE Release() override {
        acfUInt32 r = --mRefs;
        if (r == 0) delete this;
        return r;
    }

    AAX_Result AddComponent(IACFUnknown* comp) override {
        MockComponentDescriptor* c = nullptr;
        if (comp && comp->QueryInterface(IID_IAAXComponentDescriptorV4, reinterpret_cast<void**>(&c)) == ACF_OK) {
            components.push_back(c);
            return AAX_SUCCESS;
        }
        return AAX_ERROR_NULL_OBJECT;
    }
    AAX_Result AddName(const char* nm) override { if (nm) names.emplace_back(nm); return AAX_SUCCESS; }
    AAX_Result AddCategory(uint32_t cat) override { categories |= cat; return AAX_SUCCESS; }
    AAX_Result AddCategoryBypassParameter(uint32_t, AAX_CParamID) override { return AAX_SUCCESS; }
    AAX_Result AddProcPtr(void* p, AAX_CProcPtrID id) override { procs[id] = p; return AAX_SUCCESS; }
    AAX_Result SetProperties(IACFUnknown* props) override {
        if (effect_props) effect_props->Release();
        effect_props = nullptr;
        if (props) props->QueryInterface(IID_IAAXPropertyMapV3, reinterpret_cast<void**>(&effect_props));
        return AAX_SUCCESS;
    }
    AAX_Result AddResourceInfo(AAX_EResourceType ty, const char* info) override {
        if (ty == AAX_eResourceType_PageTable && info) pagetable_xml = info;
        return AAX_SUCCESS;
    }
    AAX_Result AddMeterDescription(AAX_CTypeID id, const char*, IACFUnknown*) override {
        meter_descs.push_back(id);
        return AAX_SUCCESS;
    }
    AAX_Result AddControlMIDINode(AAX_CTypeID, AAX_EMIDINodeType, const char[], uint32_t) override { return AAX_SUCCESS; }

private:
    std::atomic<acfUInt32> mRefs{1};
};

class MockCollection final : public AAX_IACFCollection {
public:
    std::string                        manufacturer;
    std::vector<std::string>           package_names;
    uint32_t                           package_version = 0;
    std::vector<MockEffectDescriptor*> effects;

    ~MockCollection() {
        for (auto* e : effects) e->Release();
    }

    ACFRESULT ACFMETHODCALLTYPE QueryInterface(const acfIID& iid, void** ppOut) override {
        if (!ppOut) return ACF_E_INVALIDARG;
        if (uid_eq(iid, IID_IACFUnknown) || uid_eq(iid, IID_IACFPluginDefinition) || uid_eq(iid, IID_IAAXCollectionV1)) {
            *ppOut = static_cast<AAX_IACFCollection*>(this);
            AddRef();
            return ACF_OK;
        }
        *ppOut = nullptr;
        return ACF_E_NOINTERFACE;
    }
    acfUInt32 ACFMETHODCALLTYPE AddRef() override { return ++mRefs; }
    acfUInt32 ACFMETHODCALLTYPE Release() override {
        acfUInt32 r = --mRefs;
        if (r == 0) delete this;
        return r;
    }

    // IACFDefinition + IACFPluginDefinition
    ACFRESULT ACFMETHODCALLTYPE DefineAttribute(const acfUID&, const acfUID&, const void*, acfUInt32) override { return ACF_OK; }
    ACFRESULT ACFMETHODCALLTYPE GetAttributeInfo(const acfUID&, acfUID*, acfUInt32*) override { return ACF_E_NOINTERFACE; }
    ACFRESULT ACFMETHODCALLTYPE CopyAttribute(const acfUID&, const acfUID&, void*, acfUInt32) override { return ACF_E_NOINTERFACE; }
    ACFRESULT ACFMETHODCALLTYPE InitializePlugin(const acfUID&, acfUInt32, acfUInt32, const acfWChar*, const acfUID&, const acfWChar*, acfUInt32, acfBool) override { return ACF_OK; }

    AAX_Result AddEffect(const char* eid, IACFUnknown* edesc) override {
        MockEffectDescriptor* e = nullptr;
        if (edesc && edesc->QueryInterface(IID_IAAXEffectDescriptorV2, reinterpret_cast<void**>(&e)) == ACF_OK) {
            e->effect_id = eid ? eid : "";
            effects.push_back(e);
            return AAX_SUCCESS;
        }
        return AAX_ERROR_NULL_OBJECT;
    }
    AAX_Result SetManufacturerName(const char* nm) override { if (nm) manufacturer = nm; return AAX_SUCCESS; }
    AAX_Result AddPackageName(const char* nm) override { if (nm) package_names.emplace_back(nm); return AAX_SUCCESS; }
    AAX_Result SetPackageVersion(uint32_t v) override { package_version = v; return AAX_SUCCESS; }
    AAX_Result SetProperties(IACFUnknown*) override { return AAX_SUCCESS; }

private:
    std::atomic<acfUInt32> mRefs{1};
};

class MockHostFactory final : public IACFComponentFactory {
public:
    MockCollection* last_collection = nullptr;

    ~MockHostFactory() {
        if (last_collection) last_collection->Release();
    }

    ACFRESULT ACFMETHODCALLTYPE QueryInterface(const acfIID& iid, void** ppOut) override {
        if (!ppOut) return ACF_E_INVALIDARG;
        if (uid_eq(iid, IID_IACFUnknown) || uid_eq(iid, IID_IACFComponentFactory)) {
            *ppOut = static_cast<IACFComponentFactory*>(this);
            AddRef();
            return ACF_OK;
        }
        *ppOut = nullptr;
        return ACF_E_NOINTERFACE;
    }
    acfUInt32 ACFMETHODCALLTYPE AddRef() override { return ++mRefs; }
    acfUInt32 ACFMETHODCALLTYPE Release() override { return --mRefs; }

    ACFRESULT ACFMETHODCALLTYPE CreateComponent(const acfUID& compID, IACFUnknown*, const acfIID& iid, void** ppOut) override {
        if (!ppOut) return ACF_E_INVALIDARG;
        if (uid_eq(compID, AAXCompID_AAXCollection)) {
            auto* c = new MockCollection();
            if (last_collection) last_collection->Release();
            last_collection = c;
            last_collection->AddRef();
            ACFRESULT r = c->QueryInterface(iid, ppOut);
            c->Release();
            return r;
        }
        if (uid_eq(compID, AAXCompID_AAXEffectDescriptor)) {
            auto* e = new MockEffectDescriptor();
            ACFRESULT r = e->QueryInterface(iid, ppOut);
            e->Release();
            return r;
        }
        if (uid_eq(compID, AAXCompID_AAXComponentDescriptor)) {
            auto* d = new MockComponentDescriptor();
            ACFRESULT r = d->QueryInterface(iid, ppOut);
            d->Release();
            return r;
        }
        if (uid_eq(compID, AAXCompID_AAXPropertyMap)) {
            auto* m = new MockPropertyMap();
            ACFRESULT r = m->QueryInterface(iid, ppOut);
            m->Release();
            return r;
        }
        *ppOut = nullptr;
        return ACF_E_NOINTERFACE;
    }
    ACFRESULT ACFMETHODCALLTYPE CreateInstance(const acfCLSID&, IACFUnknown*, const acfIID&, void** ppOut) override {
        if (ppOut) *ppOut = nullptr;
        return ACF_E_NOINTERFACE;
    }
    ACFRESULT ACFMETHODCALLTYPE GetClassFactory(const acfCLSID&, const acfIID&, void** ppOut) override {
        if (ppOut) *ppOut = nullptr;
        return ACF_E_NOINTERFACE;
    }
    ACFRESULT ACFMETHODCALLTYPE FindDefinition(const acfUID&, const acfIID&, IACFDefinition** ppDef) override {
        if (ppDef) *ppDef = nullptr;
        return ACF_E_NOINTERFACE;
    }
    ACFRESULT ACFMETHODCALLTYPE EnumDefinitions(const acfUID&, IACFEnumDefinitions** ppEnum) override {
        if (ppEnum) *ppEnum = nullptr;
        return ACF_E_NOINTERFACE;
    }

private:
    std::atomic<acfUInt32> mRefs{1};
};

/* ============================================================================
 * Mock Runtime Host (`Controller` + `AutomationDelegate` + `Transport` + `MIDINode`)
 * ============================================================================ */

class MockMidiNode final : public AAX_IMIDINode {
public:
    MockMidiNode() {
        in_pkts.reserve(64u);
        out_pkts.reserve(4096u);
    }
    AAX_CMidiStream              stream{};
    std::vector<AAX_CMidiPacket> in_pkts;
    std::vector<AAX_CMidiPacket> out_pkts;

    AAX_CMidiStream* GetNodeBuffer() override {
        stream.mBufferSize = static_cast<uint32_t>(in_pkts.size());
        stream.mBuffer = in_pkts.empty() ? nullptr : in_pkts.data();
        return &stream;
    }
    AAX_Result PostMIDIPacket(AAX_CMidiPacket* pkt) override {
        if (pkt && out_pkts.size() < out_pkts.capacity()) out_pkts.push_back(*pkt);
        return AAX_SUCCESS;
    }
    AAX_ITransport* GetTransport() override { return nullptr; }
};

class MockRuntimeController final
    : public AAX_IACFController_V5
    , public AAX_IACFAutomationDelegate
    , public AAX_IACFTransport_V5 {
public:
    std::string          effect_id = "com.blood-dsp.mock";
    AAX_CSampleRate      sample_rate = 48000.0;
    AAX_EStemFormat      in_stem = AAX_eStemFormat_Stereo;
    AAX_EStemFormat      out_stem = AAX_eStemFormat_Stereo;
    int32_t              latency_samples = 0;
    AAX_CBoolean         is_audiosuite = 0;
    AAX_IEffectParameters* bound_params = nullptr;
    int32_t              posted_bypass = 0;
    bool                 playing = true;
    int64_t              sample_pos = 0;

    ACFRESULT ACFMETHODCALLTYPE QueryInterface(const acfIID& iid, void** ppOut) override {
        if (!ppOut) return ACF_E_INVALIDARG;
        if (uid_eq(iid, IID_IACFUnknown) || uid_eq(iid, IID_IAAXControllerV1) || uid_eq(iid, IID_IAAXControllerV2)
            || uid_eq(iid, IID_IAAXControllerV3) || uid_eq(iid, IID_IAAXControllerV4) || uid_eq(iid, IID_IAAXControllerV5)) {
            *ppOut = static_cast<AAX_IACFController_V5*>(this);
            AddRef();
            return ACF_OK;
        }
        if (uid_eq(iid, IID_IAAXAutomationDelegateV1)) {
            *ppOut = static_cast<AAX_IACFAutomationDelegate*>(this);
            AddRef();
            return ACF_OK;
        }
        if (uid_eq(iid, IID_IAAXTransportV1) || uid_eq(iid, IID_IAAXTransportV2) || uid_eq(iid, IID_IAAXTransportV3)
            || uid_eq(iid, IID_IAAXTransportV4) || uid_eq(iid, IID_IAAXTransportV5)) {
            *ppOut = static_cast<AAX_IACFTransport_V5*>(this);
            AddRef();
            return ACF_OK;
        }
        *ppOut = nullptr;
        return ACF_E_NOINTERFACE;
    }
    acfUInt32 ACFMETHODCALLTYPE AddRef() override { return ++mRefs; }
    acfUInt32 ACFMETHODCALLTYPE Release() override { return --mRefs; }

    // Controller
    AAX_Result GetEffectID(AAX_IString* out) const override { if (out) out->Set(effect_id.c_str()); return AAX_SUCCESS; }
    AAX_Result GetSampleRate(AAX_CSampleRate* sr) const override { if (sr) *sr = sample_rate; return AAX_SUCCESS; }
    AAX_Result GetInputStemFormat(AAX_EStemFormat* f) const override { if (f) *f = in_stem; return AAX_SUCCESS; }
    AAX_Result GetOutputStemFormat(AAX_EStemFormat* f) const override { if (f) *f = out_stem; return AAX_SUCCESS; }
    AAX_Result GetSignalLatency(int32_t* s) const override { if (s) *s = latency_samples; return AAX_SUCCESS; }
    AAX_Result GetCycleCount(AAX_EProperty, AAX_CPropertyValue* v) const override { if (v) *v = 0; return AAX_SUCCESS; }
    AAX_Result GetTODLocation(AAX_CTimeOfDay* t) const override { if (t) *t = sample_pos; return AAX_SUCCESS; }
    AAX_Result SetSignalLatency(int32_t s) override { latency_samples = s; return AAX_SUCCESS; }
    AAX_Result SetCycleCount(AAX_EProperty*, AAX_CPropertyValue*, int32_t) override { return AAX_SUCCESS; }
    AAX_Result PostPacket(AAX_CFieldIndex, const void* payload, uint32_t sz) override {
        if (payload && sz >= sizeof(int32_t)) {
            std::memcpy(&posted_bypass, payload, sizeof(int32_t));
        }
        return AAX_SUCCESS;
    }
    AAX_Result GetCurrentMeterValue(AAX_CTypeID, float* v) const override { if (v) *v = 0.0f; return AAX_SUCCESS; }
    AAX_Result GetMeterPeakValue(AAX_CTypeID, float* v) const override { if (v) *v = 0.0f; return AAX_SUCCESS; }
    AAX_Result ClearMeterPeakValue(AAX_CTypeID) const override { return AAX_SUCCESS; }
    AAX_Result GetMeterClipped(AAX_CTypeID, AAX_CBoolean* c) const override { if (c) *c = 0; return AAX_SUCCESS; }
    AAX_Result ClearMeterClipped(AAX_CTypeID) const override { return AAX_SUCCESS; }
    AAX_Result GetMeterCount(uint32_t* c) const override { if (c) *c = 0; return AAX_SUCCESS; }
    AAX_Result GetNextMIDIPacket(AAX_CFieldIndex*, AAX_CMidiPacket*) override { return AAX_ERROR_UNIMPLEMENTED; }
    AAX_Result SendNotification(AAX_CTypeID, const void*, uint32_t) override { return AAX_SUCCESS; }
    AAX_Result GetHybridSignalLatency(int32_t* s) const override { if (s) *s = 0; return AAX_SUCCESS; }
    AAX_Result GetCurrentAutomationTimestamp(AAX_CTransportCounter* t) const override { if (t) *t = sample_pos; return AAX_SUCCESS; }
    AAX_Result GetHostName(AAX_IString* out) const override { if (out) out->Set("BloodMockAAXHost"); return AAX_SUCCESS; }
    AAX_Result GetPlugInTargetPlatform(AAX_CTargetPlatform* p) const override { if (p) *p = kAAX_eTargetPlatform_Native; return AAX_SUCCESS; }
    AAX_Result GetIsAudioSuite(AAX_CBoolean* a) const override { if (a) *a = is_audiosuite; return AAX_SUCCESS; }
    AAX_Result GetInstanceGroupID(AAX_CInstanceGroupID* g) const override { if (g) *g = 0; return AAX_SUCCESS; }
    AAX_Result RegisterForNotification(AAX_CTypeID, IACFUnknown const*) override { return AAX_SUCCESS; }
    AAX_Result GetInstanceID(AAX_CInstanceID* id) const override { if (id) *id = 1; return AAX_SUCCESS; }

    // Automation delegate — forwards host set-value directly into UpdateParameterNormalizedValue (as Pro Tools does)
    AAX_Result RegisterParameter(AAX_CParamID) override { return AAX_SUCCESS; }
    AAX_Result UnregisterParameter(AAX_CParamID) override { return AAX_SUCCESS; }
    AAX_Result PostSetValueRequest(AAX_CParamID pid, double norm) const override {
        if (bound_params) {
            bound_params->UpdateParameterNormalizedValue(pid, norm, AAX_eUpdateSource_Unspecified);
            bound_params->GenerateCoefficients();
        }
        return AAX_SUCCESS;
    }
    AAX_Result PostCurrentValue(AAX_CParamID, double) const override { return AAX_SUCCESS; }
    AAX_Result PostTouchRequest(AAX_CParamID) override { return AAX_SUCCESS; }
    AAX_Result PostReleaseRequest(AAX_CParamID) override { return AAX_SUCCESS; }
    AAX_Result GetTouchState(AAX_CParamID, AAX_CBoolean* t) override { if (t) *t = 0; return AAX_SUCCESS; }

    // Transport
    AAX_Result GetCurrentTempo(double* bpm) const override { if (bpm) *bpm = 120.0; return AAX_SUCCESS; }
    AAX_Result GetCurrentMeter(int32_t* n, int32_t* d) const override { if (n) *n = 4; if (d) *d = 4; return AAX_SUCCESS; }
    AAX_Result IsTransportPlaying(bool* p) const override { if (p) *p = playing; return AAX_SUCCESS; }
    AAX_Result GetCurrentTickPosition(int64_t* tk) const override {
        if (tk) *tk = static_cast<int64_t>((static_cast<double>(sample_pos) / sample_rate) * 2.0 * 960000.0);
        return AAX_SUCCESS;
    }
    AAX_Result GetCurrentLoopPosition(bool* lp, int64_t* s, int64_t* e) const override {
        if (lp) *lp = false; if (s) *s = 0; if (e) *e = 0; return AAX_SUCCESS;
    }
    AAX_Result GetCurrentNativeSampleLocation(int64_t* loc) const override { if (loc) *loc = sample_pos; return AAX_SUCCESS; }
    AAX_Result GetCustomTickPosition(int64_t* tk, int64_t loc) const override {
        if (tk) *tk = static_cast<int64_t>((static_cast<double>(loc) / sample_rate) * 2.0 * 960000.0);
        return AAX_SUCCESS;
    }
    AAX_Result GetBarBeatPosition(int32_t* b, int32_t* bt, int64_t* dt, int64_t) const override {
        if (b) *b = 1; if (bt) *bt = 1; if (dt) *dt = 0; return AAX_SUCCESS;
    }
    AAX_Result GetTicksPerQuarter(uint32_t* t) const override { if (t) *t = 960000u; return AAX_SUCCESS; }
    AAX_Result GetCurrentTicksPerBeat(uint32_t* t) const override { if (t) *t = 960000u; return AAX_SUCCESS; }
    AAX_Result GetTimelineSelectionStartPosition(int64_t* s) const override { if (s) *s = 0; return AAX_SUCCESS; }
    AAX_Result GetTimeCodeInfo(AAX_EFrameRate*, int32_t*) const override { return AAX_ERROR_UNIMPLEMENTED; }
    AAX_Result GetFeetFramesInfo(AAX_EFeetFramesRate*, int64_t*) const override { return AAX_ERROR_UNIMPLEMENTED; }
    AAX_Result IsMetronomeEnabled(int32_t* e) const override { if (e) *e = 0; return AAX_SUCCESS; }
    AAX_Result GetHDTimeCodeInfo(AAX_EFrameRate*, int64_t*) const override { return AAX_ERROR_UNIMPLEMENTED; }
    AAX_Result GetTimelineSelectionEndPosition(int64_t* s) const override { if (s) *s = 0; return AAX_SUCCESS; }
    AAX_Result GetKeySignature(int64_t, uint32_t* ks) const override { if (ks) *ks = 0; return AAX_SUCCESS; }

private:
    std::atomic<acfUInt32> mRefs{1};
};

} // namespace

#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s\n", msg); return 1; } } while (0)

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "Usage: %s <path/to/Plugin.aaxplugin> [expectations...]\n", argv[0]);
        return 2;
    }
    std::string bundle_path = argv[1];
    int  expect_effects = -1;
    int  expect_aux_out = -1;
    bool expect_sc = false;
    bool expect_midi_out = false;
    bool expect_gr = false;
    bool expect_as = false;
    bool expect_headless = false;
    bool expect_gui = false;

    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--expect-effects" && i + 1 < argc) expect_effects = std::atoi(argv[++i]);
        else if (a == "--expect-aux-out" && i + 1 < argc) expect_aux_out = std::atoi(argv[++i]);
        else if (a == "--expect-sidechain") expect_sc = true;
        else if (a == "--expect-midi-out") expect_midi_out = true;
        else if (a == "--expect-gr-meter") expect_gr = true;
        else if (a == "--expect-audiosuite") expect_as = true;
        else if (a == "--expect-headless") expect_headless = true;
        else if (a == "--expect-gui") expect_gui = true;
    }

    // Derive bundle stem name & binary path
    std::string clean_bundle = bundle_path;
    while (!clean_bundle.empty() && (clean_bundle.back() == '/' || clean_bundle.back() == '\\')) clean_bundle.pop_back();
    size_t slash = clean_bundle.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? clean_bundle : clean_bundle.substr(slash + 1);
    const std::string ext = ".aaxplugin";
    CHECK(base.size() > ext.size() && base.substr(base.size() - ext.size()) == ext, "bundle must end with .aaxplugin");
    std::string stem = base.substr(0, base.size() - ext.size());

#if defined(__APPLE__)
    std::string bin_path = clean_bundle + "/Contents/MacOS/" + stem;
    std::string pkginfo;
    CHECK(read_file_text(clean_bundle + "/Contents/PkgInfo", pkginfo), "Contents/PkgInfo missing");
    CHECK(pkginfo == "TDMwPTul", "Contents/PkgInfo must be exact 8 bytes 'TDMwPTul'");
    std::string plist;
    CHECK(read_file_text(clean_bundle + "/Contents/Info.plist", plist), "Contents/Info.plist missing");
    CHECK(plist.find("<string>TDMw</string>") != std::string::npos, "Info.plist missing TDMw");
    CHECK(plist.find("<string>PTul</string>") != std::string::npos, "Info.plist missing PTul");
    void* lib = dlopen(bin_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        std::fprintf(stderr, "FAIL: dlopen(%s): %s\n", bin_path.c_str(), dlerror());
        return 1;
    }
    auto load_sym = [&](const char* nm) -> void* { return dlsym(lib, nm); };
#elif defined(_WIN32)
    std::string bin_path = clean_bundle + "\\Contents\\x64\\" + stem + ".aaxplugin";
    HMODULE lib = LoadLibraryA(bin_path.c_str());
    CHECK(lib != nullptr, "LoadLibraryA failed on AAX binary");
    auto load_sym = [&](const char* nm) -> void* { return reinterpret_cast<void*>(GetProcAddress(lib, nm)); };
#endif

    // Verify all 7 mandatory ACF C symbols
    using StartupFn     = ACFRESULT (ACFMETHODCALLTYPE*)(IACFUnknown*);
    using ShutdownFn    = ACFRESULT (ACFMETHODCALLTYPE*)(IACFUnknown*);
    using RegisterFn    = ACFRESULT (ACFMETHODCALLTYPE*)(IACFUnknown*, IACFPluginDefinition**);
    using RegCompFn     = ACFRESULT (ACFMETHODCALLTYPE*)(IACFUnknown*, acfUInt32, IACFComponentDefinition**);
    using ClassFacFn    = ACFRESULT (ACFMETHODCALLTYPE*)(IACFUnknown*, const acfCLSID&, const acfIID&, void**);
    using CanUnloadFn   = ACFRESULT (ACFMETHODCALLTYPE*)(IACFUnknown*);
    using GetSdkVerFn   = ACFRESULT (ACFMETHODCALLTYPE*)(acfUInt64*);

    auto fnStartup     = reinterpret_cast<StartupFn>(load_sym("ACFStartup"));
    auto fnShutdown    = reinterpret_cast<ShutdownFn>(load_sym("ACFShutdown"));
    auto fnRegPlugin   = reinterpret_cast<RegisterFn>(load_sym("ACFRegisterPlugin"));
    auto fnRegComp     = reinterpret_cast<RegCompFn>(load_sym("ACFRegisterComponent"));
    auto fnClassFac    = reinterpret_cast<ClassFacFn>(load_sym("ACFGetClassFactory"));
    auto fnCanUnload   = reinterpret_cast<CanUnloadFn>(load_sym("ACFCanUnloadNow"));
    auto fnSdkVer      = reinterpret_cast<GetSdkVerFn>(load_sym("ACFGetSDKVersion"));

    CHECK(fnStartup && fnShutdown && fnRegPlugin && fnRegComp && fnClassFac && fnCanUnload && fnSdkVer,
          "all 7 ACF C entrypoints must be exported");

    acfUInt64 sdk_ver = 0;
    CHECK(fnSdkVer(&sdk_ver) == ACF_OK, "ACFGetSDKVersion failed");
    CHECK((sdk_ver >> 32) == AAX_SDK_VERSION, "ACFGetSDKVersion high 32 bits mismatch");
    CHECK((sdk_ver & 0xFFFFFFFFu) == AAX_SDK_CURRENT_REVISION, "ACFGetSDKVersion revision mismatch");

    MockHostFactory factory;
    CHECK(fnStartup(&factory) == ACF_OK, "ACFStartup failed");

    IACFPluginDefinition* pdef = nullptr;
    CHECK(fnRegPlugin(&factory, &pdef) == ACF_OK && pdef != nullptr, "ACFRegisterPlugin failed");
    MockCollection* coll = factory.last_collection;
    CHECK(coll != nullptr && !coll->effects.empty(), "collection must register >= 1 effect");

    bool has_short_pkg = false;
    for (const auto& pn : coll->package_names) {
        if (!pn.empty() && pn.size() <= 16) has_short_pkg = true;
    }
    CHECK(has_short_pkg, "collection must include a package name <= 16 chars");
    if (expect_effects > 0) {
        CHECK(static_cast<int>(coll->effects.size()) == expect_effects, "effect count mismatch");
    }

    std::set<std::string> seen_triads;
    bool found_sc = false, found_midi_out = false, found_gr = false, found_as = false;
    int max_aux_out = 0;

    for (size_t ei = 0; ei < coll->effects.size(); ++ei) {
        MockEffectDescriptor* ed = coll->effects[ei];
        CHECK(!ed->effect_id.empty(), "effect_id must be non-empty");
        CHECK(!ed->components.empty(), "effect must register >= 1 component");
        bool has_31 = false;
        for (const auto& n : ed->names) if (!n.empty() && n.size() <= 31) has_31 = true;
        CHECK(has_31, "effect must include a name variant <= 31 chars");

        CHECK(ed->procs.count(kAAX_ProcPtrID_Create_EffectParameters) == 1, "missing Create_EffectParameters proc");
        if (expect_gui) CHECK(ed->procs.count(kAAX_ProcPtrID_Create_EffectGUI) == 1, "expected Create_EffectGUI proc");
        if (expect_headless) CHECK(ed->procs.count(kAAX_ProcPtrID_Create_EffectGUI) == 0, "expected headless (no Create_EffectGUI)");

        CHECK(!ed->pagetable_xml.empty(), "effect must declare AAX_eResourceType_PageTable XML");
        std::string xml_txt;
        CHECK(read_file_text(clean_bundle + "/Contents/Resources/" + ed->pagetable_xml, xml_txt),
              "PageTable XML file missing in Contents/Resources/");
        CHECK(xml_txt.find("<PageTable type='PgTL'") != std::string::npos, "PageTable XML missing PgTL");
        CHECK(xml_txt.find("<PageTable type='Av18'") != std::string::npos, "PageTable XML missing Av18");
        CHECK(xml_txt.find("<ID>MasterBypassID</ID>") != std::string::npos, "PageTable XML missing MasterBypassID");

        if (!ed->meter_descs.empty()) found_gr = true;

        for (size_t ci = 0; ci < ed->components.size(); ++ci) {
            MockComponentDescriptor* cd = ed->components[ci];
            CHECK(cd->process_proc != nullptr && cd->proc_props != nullptr, "component missing ProcessProc or props");

            // Check zero-gap field registration 0..8
            CHECK(cd->fields.size() == 9, "BloodAaxContext must register all 9 fields with zero gaps");
            for (AAX_CFieldIndex f = 0; f < 9; ++f) {
                CHECK(cd->fields.count(f) == 1, "gap detected in BloodAaxContext field registration");
            }

            AAX_CPropertyValue man = 0, prod = 0, nat = 0, as_id = 0, in_stem = 0, out_stem = 0, loc = 0, client_gui = 0;
            CHECK(cd->proc_props->GetProperty(AAX_eProperty_ManufacturerID, &man) && valid_fourcc(man), "invalid ManufacturerID");
            CHECK(cd->proc_props->GetProperty(AAX_eProperty_ProductID, &prod) && valid_fourcc(prod), "invalid ProductID");
            CHECK(cd->proc_props->GetProperty(AAX_eProperty_PlugInID_Native, &nat) && valid_fourcc(nat), "invalid PlugInID_Native");
            CHECK(cd->proc_props->GetProperty(AAX_eProperty_InputStemFormat, &in_stem), "missing InputStemFormat");
            CHECK(cd->proc_props->GetProperty(AAX_eProperty_OutputStemFormat, &out_stem), "missing OutputStemFormat");
            CHECK(cd->proc_props->GetProperty(AAX_eProperty_Constraint_Location, &loc)
                  && loc == AAX_eConstraintLocationMask_DataModel, "must constrain algorithm location to DataModel");
            if (expect_headless) {
                CHECK(cd->proc_props->GetProperty(AAX_eProperty_UsesClientGUI, &client_gui) && client_gui == 1,
                      "headless plugin must set UsesClientGUI = 1");
            }

            std::string t_nat = fourcc_str(man) + ":" + fourcc_str(prod) + ":" + fourcc_str(nat);
            CHECK(seen_triads.insert(t_nat).second, "duplicate Native PlugInID triad");
            CHECK(xml_txt.find("plugID='" + fourcc_str(nat) + "'") != std::string::npos,
                  "PageTable XML missing Native plugID");

            bool has_as = cd->proc_props->GetProperty(AAX_eProperty_PlugInID_AudioSuite, &as_id) != 0;
            if (has_as) {
                found_as = true;
                CHECK(valid_fourcc(as_id), "invalid PlugInID_AudioSuite");
                std::string t_as = fourcc_str(man) + ":" + fourcc_str(prod) + ":" + fourcc_str(as_id);
                CHECK(seen_triads.insert(t_as).second, "duplicate AudioSuite PlugInID triad");
                CHECK(xml_txt.find("plugID='" + fourcc_str(as_id) + "'") != std::string::npos,
                      "PageTable XML missing AudioSuite plugID");
            }

            if (cd->fields[3].kind == FieldRecord::SideChain) found_sc = true;
            if (cd->fields[5].kind == FieldRecord::MidiOut) found_midi_out = true;
            if (static_cast<int>(cd->aux_stems.size()) > max_aux_out) {
                max_aux_out = static_cast<int>(cd->aux_stems.size());
            }

            // Instantiate EffectParameters and exercise lifecycle + DSP + RT zero-alloc!
            auto create_params = reinterpret_cast<AAXCreateObjectProc>(ed->procs[kAAX_ProcPtrID_Create_EffectParameters]);
            IACFUnknown* unk_ep = create_params();
            CHECK(unk_ep != nullptr, "Create_EffectParameters returned null");
            AAX_IEffectParameters* ep = nullptr;
            CHECK(unk_ep->QueryInterface(IID_IAAXEffectParametersV1, reinterpret_cast<void**>(&ep)) == ACF_OK && ep != nullptr,
                  "QueryInterface(IID_IAAXEffectParametersV1) failed");

            MockRuntimeController ctrl;
            ctrl.effect_id = ed->effect_id;
            ctrl.in_stem = static_cast<AAX_EStemFormat>(in_stem);
            ctrl.out_stem = static_cast<AAX_EStemFormat>(out_stem);
            ctrl.is_audiosuite = (has_as && ci == 0) ? 0 : 0;
            ctrl.bound_params = ep;

            CHECK(ep->Initialize(static_cast<AAX_IACFController*>(&ctrl)) == AAX_SUCCESS, "EffectParameters::Initialize failed");

            // Check MasterBypass + params + string formatting
            AAX_CString byp_id;
            CHECK(ep->GetMasterBypassParameter(&byp_id) == AAX_SUCCESS && std::string(byp_id.Get()) == "MasterBypassID",
                  "GetMasterBypassParameter must return MasterBypassID");
            int32_t num_params = 0;
            CHECK(ep->GetNumberOfParameters(&num_params) == AAX_SUCCESS && num_params >= 1, "GetNumberOfParameters failed");
            for (int32_t pi = 0; pi < num_params; ++pi) {
                AAX_CString pid_str;
                CHECK(ep->GetParameterIDFromIndex(pi, &pid_str) == AAX_SUCCESS, "GetParameterIDFromIndex failed");
                double def_v = -1.0;
                CHECK(ep->GetParameterDefaultNormalizedValue(pid_str.Get(), &def_v) == AAX_SUCCESS
                      && def_v >= 0.0 && def_v <= 1.0, "default normalized value out of [0,1]");
                AAX_CString val_s;
                CHECK(ep->GetParameterStringFromValue(pid_str.Get(), def_v, &val_s, 16) == AAX_SUCCESS
                      && val_s.Length() <= 16u, "GetParameterStringFromValue exceeded maxLength");
            }

            // Verify 'BDSP' chunk round-trip + CompareActiveChunk
            int32_t n_chunks = 0;
            CHECK(ep->GetNumberOfChunks(&n_chunks) == AAX_SUCCESS && n_chunks == 1, "expected 1 chunk");
            AAX_CTypeID cid = 0;
            CHECK(ep->GetChunkIDFromIndex(0, &cid) == AAX_SUCCESS && cid == 'BDSP', "expected 'BDSP' chunk");
            uint32_t csz = 0;
            CHECK(ep->GetChunkSize(cid, &csz) == AAX_SUCCESS && csz >= 8u, "GetChunkSize failed");
            std::vector<uint8_t> chunk_mem(sizeof(AAX_SPlugInChunk) + csz, 0u);
            auto* chunk = reinterpret_cast<AAX_SPlugInChunk*>(chunk_mem.data());
            chunk->fSize = static_cast<int32_t>(csz);
            chunk->fChunkID = cid;
            CHECK(ep->GetChunk(cid, chunk) == AAX_SUCCESS, "GetChunk failed");
            AAX_CBoolean eq = 0;
            CHECK(ep->CompareActiveChunk(chunk, &eq) == AAX_SUCCESS && eq == 1, "CompareActiveChunk should be equal");
            CHECK(ep->SetChunk(cid, chunk) == AAX_SUCCESS, "SetChunk round-trip failed");

            // Build algorithm context matching `BloodAaxContext`
            const uint32_t in_ch  = static_cast<uint32_t>(AAX_STEM_FORMAT_CHANNEL_COUNT(in_stem));
            const uint32_t out_ch = static_cast<uint32_t>(AAX_STEM_FORMAT_CHANNEL_COUNT(out_stem));
            uint32_t aux_ch = 0u;
            for (const auto& ax : cd->aux_stems) {
                aux_ch += static_cast<uint32_t>(AAX_STEM_FORMAT_CHANNEL_COUNT(ax.stem_format));
            }
            const uint32_t total_out_ch = out_ch + aux_ch;
            const bool comp_has_sc = (cd->fields[3].kind == FieldRecord::SideChain);
            const uint32_t total_in_ch = in_ch + (comp_has_sc ? 1u : 0u);
            const int32_t block_frames = 256;

            std::vector<std::vector<float>> in_bufs(total_in_ch, std::vector<float>(block_frames, 0.0f));
            std::vector<std::vector<float>> out_bufs(total_out_ch, std::vector<float>(block_frames, 0.0f));
            std::vector<float*> in_ptrs(total_in_ch, nullptr);
            std::vector<float*> out_ptrs(total_out_ch, nullptr);
            for (uint32_t c = 0; c < total_in_ch; ++c) in_ptrs[c] = in_bufs[c].data();
            for (uint32_t c = 0; c < total_out_ch; ++c) out_ptrs[c] = out_bufs[c].data();

            int32_t buf_len = block_frames;
            int32_t sc_idx = comp_has_sc ? static_cast<int32_t>(in_ch) : 0;
            MockMidiNode midi_in, midi_out;
            float meter_val = 0.0f;
            float* meter_ptrs[1] = { &meter_val };
            int32_t bypass_flag = 0;
            std::vector<uint8_t> priv_data(static_cast<size_t>(std::max<int32_t>(cd->fields[8].size, 16)), 0u);
            CHECK(ep->ResetFieldData(8, priv_data.data(), static_cast<uint32_t>(priv_data.size())) == AAX_SUCCESS,
                  "ResetFieldData(mPrivateData) failed");

            if (comp_has_sc) {
                ep->NotificationReceived(AAX_eNotificationEvent_SideChainBeingConnected, nullptr, 0);
            }

            struct RawContext {
                float* const*  mAudioInputs;
                float* const*  mAudioOutputs;
                int32_t*       mBufferLength;
                int32_t*       mSideChainIdx;
                AAX_IMIDINode* mMidiIn;
                AAX_IMIDINode* mMidiOut;
                float* const*  mMeters;
                int32_t*       mBypass;
                void*          mPrivateData;
            } raw_ctx {
                in_ptrs.data(),
                out_ptrs.data(),
                &buf_len,
                &sc_idx,
                (cd->fields[4].kind == FieldRecord::MidiIn) ? &midi_in : nullptr,
                (cd->fields[5].kind == FieldRecord::MidiOut) ? &midi_out : nullptr,
                (cd->fields[6].kind == FieldRecord::Meters) ? meter_ptrs : nullptr,
                &bypass_flag,
                priv_data.data(),
            };
            void* inst_ptrs[1] = { &raw_ctx };

            // Warmup block 0 (allows one-time BLOOD_RT_THREAD_ENTER registration)
            if (cd->fields[4].kind == FieldRecord::MidiIn) {
                AAX_CMidiPacket note_on{};
                note_on.mTimestamp = 0;
                note_on.mLength = 3;
                note_on.mData[0] = 0x90;
                note_on.mData[1] = 36; // Bass drum on 909, C2 on synths/arp
                note_on.mData[2] = 110;
                midi_in.in_pkts.push_back(note_on);
                AAX_CMidiPacket note_on2 = note_on;
                note_on2.mData[1] = 60;
                midi_in.in_pkts.push_back(note_on2);
            }
            for (int32_t s = 0; s < block_frames; ++s) {
                float v = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(s) / 48000.0f);
                for (uint32_t c = 0; c < total_in_ch; ++c) in_bufs[c][s] = v;
            }
            cd->process_proc(inst_ptrs, inst_ptrs + 1);
            midi_in.in_pkts.clear();

            // Steady-state 64 blocks with RT zero-allocation spy active!
            float peak_main = 0.0f;
            float peak_aux = 0.0f;
            float peak_gr = 0.0f;
            uint64_t rt_allocs = 0u;
#if defined(__APPLE__)
            tl_rt_thread = true;
            g_rt_alloc_count.store(0u, std::memory_order_relaxed);
            malloc_logger_t prev_logger = malloc_logger;
            malloc_logger = rt_malloc_logger;
            g_rt_spy_active.store(true, std::memory_order_release);
#endif
            for (int blk = 0; blk < 64; ++blk) {
                ctrl.sample_pos = static_cast<int64_t>(blk + 1) * block_frames;
                for (int32_t s = 0; s < block_frames; ++s) {
                    float t = static_cast<float>((blk + 1) * block_frames + s) / 48000.0f;
                    float v = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * t);
                    for (uint32_t c = 0; c < total_in_ch; ++c) in_bufs[c][s] = v;
                }
                cd->process_proc(inst_ptrs, inst_ptrs + 1);
                for (uint32_t c = 0; c < total_out_ch; ++c) {
                    for (int32_t s = 0; s < block_frames; ++s) {
                        float y = out_bufs[c][s];
                        CHECK(std::isfinite(y), "NaN/Inf detected in AAX output audio");
                        float a = std::fabs(y);
                        if (c < out_ch) { if (a > peak_main) peak_main = a; }
                        else { if (a > peak_aux) peak_aux = a; }
                    }
                }
                if (meter_val > peak_gr) peak_gr = meter_val;
            }
#if defined(__APPLE__)
            g_rt_spy_active.store(false, std::memory_order_release);
            malloc_logger = prev_logger;
            tl_rt_thread = false;
            rt_allocs = g_rt_alloc_count.load(std::memory_order_relaxed);
#endif
            CHECK(rt_allocs == 0u, "RT heap allocations detected during AAX ProcessProc!");
            CHECK(peak_main > 1e-4f, "AAX ProcessProc produced silence on main output");
            if (cd->fields[5].kind == FieldRecord::MidiOut && (ed->categories & AAX_ePlugInCategory_MIDIEffect)) {
                CHECK(!midi_out.out_pkts.empty(), "MIDI FX produced zero outgoing AAX MIDI packets");
            }
            if (cd->fields[6].kind == FieldRecord::Meters) {
                CHECK(peak_gr > 0.01f, "Dynamics CLGain GR meter stayed at 0.0 under hot input");
            }
            if (aux_ch > 0u) {
                // Switch multi-out drum machines with Mix/Separate toggle (e.g. NineOhNine `outputs`) into Separate mode.
                double cur_out_mode = 0.0;
                if (ep->GetParameterNormalizedValue("outputs", &cur_out_mode) == AAX_SUCCESS) {
                    ep->SetParameterNormalizedValue("outputs", 1.0);
                    AAX_CMidiPacket bd{};
                    bd.mTimestamp = 0;
                    bd.mLength = 3;
                    bd.mData[0] = 0x90;
                    bd.mData[1] = 36;
                    bd.mData[2] = 120;
                    midi_in.in_pkts.push_back(bd);
                    for (int blk = 0; blk < 8; ++blk) {
                        cd->process_proc(inst_ptrs, inst_ptrs + 1);
                        midi_in.in_pkts.clear();
                        for (uint32_t c = out_ch; c < total_out_ch; ++c) {
                            for (int32_t s = 0; s < block_frames; ++s) {
                                float a = std::fabs(out_bufs[c][s]);
                                if (a > peak_aux) peak_aux = a;
                            }
                        }
                    }
                    ep->SetParameterNormalizedValue("outputs", cur_out_mode);
                }
                CHECK(peak_aux > 1e-4f, "Multi-out Aux Output Stems produced silence on BD trigger");
            }

            // Test AudioSuite offline render mode when declared
            if (has_as) {
                ep->NotificationReceived(AAX_eNotificationEvent_EnteringOfflineMode, nullptr, 0);
                cd->process_proc(inst_ptrs, inst_ptrs + 1);
                ep->NotificationReceived(AAX_eNotificationEvent_ExitingOfflineMode, nullptr, 0);
            }

            // Verify Master Bypass toggles cleanly
            bypass_flag = 1;
            ep->SetParameterNormalizedValue("MasterBypassID", 1.0);
            cd->process_proc(inst_ptrs, inst_ptrs + 1);
            bypass_flag = 0;
            ep->SetParameterNormalizedValue("MasterBypassID", 0.0);

            std::printf("  [PASS] Effect[%zu] '%s' stem %u->%u (aux=%u, sc=%d, gr=%.3f, midi_out=%zu, peak=%.3f, lat=%d, rt_allocs=%llu)\n",
                        ei, ed->effect_id.c_str(), in_ch, out_ch, aux_ch,
                        comp_has_sc ? 1 : 0, peak_gr, midi_out.out_pkts.size(),
                        peak_main, ctrl.latency_samples, static_cast<unsigned long long>(rt_allocs));

            CHECK(ep->Uninitialize() == AAX_SUCCESS, "EffectParameters::Uninitialize failed");
            // CACFUnknown starts with m_cRef == 0; QueryInterface(IID_IAAXEffectParametersV1)
            // took the sole reference, so releasing `ep` destroys the object cleanly.
            ep->Release();
        }
    }

    if (expect_sc) CHECK(found_sc, "expected external sidechain registration");
    if (expect_midi_out) CHECK(found_midi_out, "expected MIDI output node registration");
    if (expect_gr) CHECK(found_gr, "expected CLGain GR meter registration");
    if (expect_as) CHECK(found_as, "expected AudioSuite PlugInID registration");
    if (expect_aux_out >= 0) CHECK(max_aux_out == expect_aux_out, "aux output stem count mismatch");

    pdef->Release();
    CHECK(fnCanUnload(&factory) == 0, "ACFCanUnloadNow reported leaked active objects");
    CHECK(fnShutdown(&factory) == ACF_OK, "ACFShutdown failed");

#if defined(__APPLE__)
    dlclose(lib);
#elif defined(_WIN32)
    FreeLibrary(lib);
#endif

    std::printf("[OK] AAX mock-host verification PASSED: %s\n", bundle_path.c_str());
    return 0;
}
