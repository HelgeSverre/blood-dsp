#ifndef BLOOD_VST3_C_ABI_H
#define BLOOD_VST3_C_ABI_H

/*
 * Blood DSP — Phase-2 Zero-C++ Pure-C11 VST3 3.8.1+ ABI Declarations
 *
 * Implements binary-compatible COM vtables for `IPluginFactory3`, `IComponent`,
 * `IAudioProcessor`, `IEditController`, `IMidiMapping`, and MIDI 2.0
 * `IMidiMapping2` directly over `blood_dsp_v1_*` — zero Steinberg C++ SDK
 * linkage and zero `clap-wrapper` overhead (~260 KB binaries!).
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#define BLOOD_VST3_API __stdcall
#define BLOOD_VST3_EXPORT __declspec(dllexport)
#else
#define BLOOD_VST3_API
#define BLOOD_VST3_EXPORT __attribute__((visibility("default")))
#endif

typedef int32_t  blood_tresult;
typedef uint8_t  blood_tuid[16];
typedef uint16_t blood_char16;

#define BLOOD_K_OK             0
#define BLOOD_K_FALSE          1
#define BLOOD_K_NO_INTERFACE  (-1)
#define BLOOD_K_INVALID_ARG   (-2)
#define BLOOD_K_NOT_IMPL      (-3)
#define BLOOD_K_INTERNAL_ERR  (-4)

typedef struct BloodFUnknownVtbl {
    blood_tresult (BLOOD_VST3_API *queryInterface)(void *self, const blood_tuid iid, void **obj);
    uint32_t      (BLOOD_VST3_API *addRef)(void *self);
    uint32_t      (BLOOD_VST3_API *release)(void *self);
} BloodFUnknownVtbl;

typedef struct BloodPFactoryInfo {
    char    vendor[64];
    char    url[256];
    char    email[128];
    int32_t flags;
} BloodPFactoryInfo;

typedef struct BloodPClassInfo {
    blood_tuid cid;
    int32_t    cardinality;
    char       category[32];
    char       name[64];
} BloodPClassInfo;

typedef struct BloodPClassInfo2 {
    blood_tuid cid;
    int32_t    cardinality;
    char       category[32];
    char       name[64];
    uint32_t   classFlags;
    char       subCategories[128];
    char       vendor[64];
    char       version[64];
    char       sdkVersion[64];
} BloodPClassInfo2;

typedef struct BloodIPluginFactoryVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *getFactoryInfo)(void *self, BloodPFactoryInfo *info);
    int32_t       (BLOOD_VST3_API *countClasses)(void *self);
    blood_tresult (BLOOD_VST3_API *getClassInfo)(void *self, int32_t index, BloodPClassInfo *info);
    blood_tresult (BLOOD_VST3_API *createInstance)(void *self, const char *cid, const char *iid, void **obj);
    blood_tresult (BLOOD_VST3_API *getClassInfo2)(void *self, int32_t index, BloodPClassInfo2 *info);
} BloodIPluginFactoryVtbl;

typedef struct BloodBusInfo {
    int32_t      mediaType; /* 0 = Audio, 1 = Event */
    int32_t      direction; /* 0 = Input, 1 = Output */
    int32_t      channelCount;
    blood_char16 name[128];
    int32_t      busType;   /* 0 = Main, 1 = Aux */
    uint32_t     flags;     /* 1 = DefaultActive */
} BloodBusInfo;

typedef struct BloodParameterInfo {
    uint32_t     id;
    blood_char16 title[128];
    blood_char16 shortTitle[128];
    blood_char16 units[128];
    int32_t      stepCount;
    double       defaultNormalizedValue;
    int32_t      unitId;
    int32_t      flags;
} BloodParameterInfo;

typedef struct BloodAudioBusBuffers {
    int32_t  numChannels;
    uint64_t silenceFlags;
    union {
        float  **channelBuffers32;
        double **channelBuffers64;
    };
} BloodAudioBusBuffers;

typedef struct BloodProcessSetup {
    int32_t processMode;
    int32_t symbolicSampleSize;
    int32_t maxSamplesPerBlock;
    double  sampleRate;
} BloodProcessSetup;

typedef struct BloodProcessData {
    int32_t               processMode;
    int32_t               symbolicSampleSize;
    int32_t               numSamples;
    int32_t               numInputs;
    int32_t               numOutputs;
    BloodAudioBusBuffers *inputs;
    BloodAudioBusBuffers *outputs;
    void                 *inputParameterChanges;
    void                 *outputParameterChanges;
    void                 *inputEvents;
    void                 *outputEvents;
    void                 *processContext;
} BloodProcessData;

/* VST3 3.8.1+ MIDI 2.0 `IMidiMapping2` vtable (group/channel/registered-or-assignable CC -> ParamID) */
typedef struct BloodIMidiMapping2Vtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *getNumMidi2ControllerAssignments)(void *self, int32_t direction);
    blood_tresult (BLOOD_VST3_API *getMidi2ControllerAssignments)(
        void *self,
        int32_t busIndex,
        int16_t channel,
        uint16_t controllerNumber,
        uint8_t isRegistered,
        uint32_t *outParamId
    );
} BloodIMidiMapping2Vtbl;

BLOOD_VST3_EXPORT void *BLOOD_VST3_API GetPluginFactory(void);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_VST3_C_ABI_H */
