#ifndef BLOOD_VST3_C_ABI_H
#define BLOOD_VST3_C_ABI_H

/*
 * Blood DSP — Phase-2 Zero-C++ Pure-C11 VST3 3.8.1+ ABI Declarations
 *
 * Binary-compatible COM vtables for `IPluginFactory3`, `IComponent`,
 * `IAudioProcessor`, `IProcessContextRequirements`, `IEditController`,
 * `IPlugView`, `IBStream`, `IParameterChanges`, `IEventList`, and
 * MIDI 2.0 `IMidiMapping2` directly over `blood_dsp_v1_*` — zero Steinberg
 * C++ SDK linkage and zero `clap-wrapper`.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#define BLOOD_VST3_API __stdcall
#define BLOOD_VST3_EXPORT __declspec(dllexport)
#define BLOOD_K_NO_INTERFACE  ((int32_t)0x80004002L)
#define BLOOD_K_OK            ((int32_t)0x00000000L)
#define BLOOD_K_TRUE          BLOOD_K_OK
#define BLOOD_K_FALSE         ((int32_t)0x00000001L)
#define BLOOD_K_INVALID_ARG   ((int32_t)0x80070057L)
#define BLOOD_K_NOT_IMPL      ((int32_t)0x80004001L)
#define BLOOD_K_INTERNAL_ERR  ((int32_t)0x80004005L)
#else
#define BLOOD_VST3_API
#define BLOOD_VST3_EXPORT __attribute__((visibility("default")))
#define BLOOD_K_NO_INTERFACE  (-1)
#define BLOOD_K_OK            0
#define BLOOD_K_TRUE          BLOOD_K_OK
#define BLOOD_K_FALSE         1
#define BLOOD_K_INVALID_ARG   2
#define BLOOD_K_NOT_IMPL      3
#define BLOOD_K_INTERNAL_ERR  4
#endif

typedef int32_t  blood_tresult;
typedef uint8_t  blood_tuid[16];
typedef uint16_t blood_char16;

enum {
    BLOOD_VST3_EVT_NOTE_ON             = 0u,
    BLOOD_VST3_EVT_NOTE_OFF            = 1u,
    BLOOD_VST3_EVT_DATA                = 2u,
    BLOOD_VST3_EVT_POLY_PRESSURE       = 3u,
    BLOOD_VST3_EVT_LEGACY_MIDI_CC_OUT  = 65535u,
};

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

typedef struct BloodPClassInfoW {
    blood_tuid   cid;
    int32_t      cardinality;
    char         category[32];
    blood_char16 name[64];
    uint32_t     classFlags;
    char         subCategories[128];
    blood_char16 vendor[64];
    blood_char16 version[64];
    blood_char16 sdkVersion[64];
} BloodPClassInfoW;

typedef struct BloodIPluginFactoryVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *getFactoryInfo)(void *self, BloodPFactoryInfo *info);
    int32_t       (BLOOD_VST3_API *countClasses)(void *self);
    blood_tresult (BLOOD_VST3_API *getClassInfo)(void *self, int32_t index, BloodPClassInfo *info);
    blood_tresult (BLOOD_VST3_API *createInstance)(void *self, const char *cid, const char *iid, void **obj);
    blood_tresult (BLOOD_VST3_API *getClassInfo2)(void *self, int32_t index, BloodPClassInfo2 *info);
    blood_tresult (BLOOD_VST3_API *getClassInfoUnicode)(void *self, int32_t index, BloodPClassInfoW *info);
    blood_tresult (BLOOD_VST3_API *setHostContext)(void *self, void *context);
} BloodIPluginFactoryVtbl;

typedef struct BloodIBStreamVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *read)(void *self, void *buffer, int32_t numBytes, int32_t *numBytesRead);
    blood_tresult (BLOOD_VST3_API *write)(void *self, void *buffer, int32_t numBytes, int32_t *numBytesWritten);
    blood_tresult (BLOOD_VST3_API *seek)(void *self, int64_t pos, int32_t mode, int64_t *result);
    blood_tresult (BLOOD_VST3_API *tell)(void *self, int64_t *pos);
} BloodIBStreamVtbl;

typedef struct BloodIBStream {
    const BloodIBStreamVtbl *vtbl;
} BloodIBStream;

typedef struct BloodViewRect {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} BloodViewRect;

typedef struct BloodIPlugViewVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *isPlatformTypeSupported)(void *self, const char *type);
    blood_tresult (BLOOD_VST3_API *attached)(void *self, void *parent, const char *type);
    blood_tresult (BLOOD_VST3_API *removed)(void *self);
    blood_tresult (BLOOD_VST3_API *onWheel)(void *self, float distance);
    blood_tresult (BLOOD_VST3_API *onKeyDown)(void *self, blood_char16 key, int16_t keyCode, int16_t modifiers);
    blood_tresult (BLOOD_VST3_API *onKeyUp)(void *self, blood_char16 key, int16_t keyCode, int16_t modifiers);
    blood_tresult (BLOOD_VST3_API *getSize)(void *self, BloodViewRect *size);
    blood_tresult (BLOOD_VST3_API *onSize)(void *self, BloodViewRect *newSize);
    blood_tresult (BLOOD_VST3_API *onFocus)(void *self, uint8_t state);
    blood_tresult (BLOOD_VST3_API *setFrame)(void *self, void *frame);
    blood_tresult (BLOOD_VST3_API *canResize)(void *self);
    blood_tresult (BLOOD_VST3_API *checkSizeConstraint)(void *self, BloodViewRect *rect);
} BloodIPlugViewVtbl;

typedef struct BloodIComponentHandlerVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *beginEdit)(void *self, uint32_t id);
    blood_tresult (BLOOD_VST3_API *performEdit)(void *self, uint32_t id, double valueNormalized);
    blood_tresult (BLOOD_VST3_API *endEdit)(void *self, uint32_t id);
    blood_tresult (BLOOD_VST3_API *restartComponent)(void *self, int32_t flags);
} BloodIComponentHandlerVtbl;

typedef struct BloodIComponentHandler {
    const BloodIComponentHandlerVtbl *vtbl;
} BloodIComponentHandler;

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

typedef struct BloodIParamValueQueueVtbl {
    BloodFUnknownVtbl base;
    uint32_t      (BLOOD_VST3_API *getParameterId)(void *self);
    int32_t       (BLOOD_VST3_API *getPointCount)(void *self);
    blood_tresult (BLOOD_VST3_API *getPoint)(void *self, int32_t index, int32_t *sampleOffset, double *value);
    blood_tresult (BLOOD_VST3_API *addPoint)(void *self, int32_t sampleOffset, double value, int32_t *index);
} BloodIParamValueQueueVtbl;

typedef struct BloodIParamValueQueue {
    const BloodIParamValueQueueVtbl *vtbl;
} BloodIParamValueQueue;

typedef struct BloodIParameterChangesVtbl {
    BloodFUnknownVtbl base;
    int32_t                (BLOOD_VST3_API *getParameterCount)(void *self);
    BloodIParamValueQueue *(BLOOD_VST3_API *getParameterData)(void *self, int32_t index);
    BloodIParamValueQueue *(BLOOD_VST3_API *addParameterData)(void *self, const uint32_t *id, int32_t *index);
} BloodIParameterChangesVtbl;

typedef struct BloodIParameterChanges {
    const BloodIParameterChangesVtbl *vtbl;
} BloodIParameterChanges;

typedef struct BloodVst3Event {
    int32_t  busIndex;
    int32_t  sampleOffset;
    double   ppqPosition;
    uint16_t flags;
    uint16_t type;
    union {
        struct { int16_t channel; int16_t pitch; float tuning; float velocity; int32_t length; int32_t noteId; } noteOn;
        struct { int16_t channel; int16_t pitch; float velocity; int32_t noteId; float tuning; } noteOff;
        struct { uint32_t size; uint32_t type; const uint8_t *bytes; } data;
        struct { int16_t channel; int16_t pitch; float pressure; int32_t noteId; } polyPressure;
        struct { uint8_t controlNumber; int8_t channel; int8_t value; int8_t value2; } midiCCOut;
        uint8_t pad[32];
    };
} BloodVst3Event;

typedef struct BloodIEventListVtbl {
    BloodFUnknownVtbl base;
    int32_t       (BLOOD_VST3_API *getEventCount)(void *self);
    blood_tresult (BLOOD_VST3_API *getEvent)(void *self, int32_t index, BloodVst3Event *e);
    blood_tresult (BLOOD_VST3_API *addEvent)(void *self, BloodVst3Event *e);
} BloodIEventListVtbl;

typedef struct BloodIEventList {
    const BloodIEventListVtbl *vtbl;
} BloodIEventList;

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

typedef struct BloodProcessContext {
    uint32_t state;
    double   sampleRate;
    int64_t  projectTimeSamples;
    int64_t  systemTime;
    int64_t  continousTimeSamples;
    double   projectTimeMusic;
    double   barPositionMusic;
    double   cycleStartMusic;
    double   cycleEndMusic;
    double   tempo;
    int32_t  timeSigNumerator;
    int32_t  timeSigDenominator;
    struct {
        uint8_t keyNote;
        uint8_t rootNote;
        int16_t chordMask;
    } chord;
    int32_t  smpteOffsetSubframes;
    struct {
        uint32_t framesPerSecond;
        uint32_t flags;
    } frameRate;
    int32_t  samplesToNextClock;
} BloodProcessContext;

typedef struct BloodProcessData {
    int32_t                 processMode;
    int32_t                 symbolicSampleSize;
    int32_t                 numSamples;
    int32_t                 numInputs;
    int32_t                 numOutputs;
    BloodAudioBusBuffers   *inputs;
    BloodAudioBusBuffers   *outputs;
    BloodIParameterChanges *inputParameterChanges;
    BloodIParameterChanges *outputParameterChanges;
    BloodIEventList        *inputEvents;
    BloodIEventList        *outputEvents;
    BloodProcessContext    *processContext;
} BloodProcessData;

typedef struct BloodIProcessContextRequirementsVtbl {
    BloodFUnknownVtbl base;
    uint32_t (BLOOD_VST3_API *getProcessContextRequirements)(void *self);
} BloodIProcessContextRequirementsVtbl;

typedef struct BloodMidi2Controller {
    uint8_t byte1;
    uint8_t byte2;
} BloodMidi2Controller;

typedef struct BloodMidi2Assignment {
    uint32_t             pId;
    int32_t              busIndex;
    uint8_t              channel;
    BloodMidi2Controller controller;
} BloodMidi2Assignment;

typedef struct BloodMidi2AssignmentList {
    uint32_t              count;
    BloodMidi2Assignment *map;
} BloodMidi2AssignmentList;

typedef struct BloodMidi1Assignment {
    uint32_t pId;
    int32_t  busIndex;
    uint8_t  channel;
    int16_t  controller;
} BloodMidi1Assignment;

typedef struct BloodMidi1AssignmentList {
    uint32_t              count;
    BloodMidi1Assignment *map;
} BloodMidi1AssignmentList;

typedef struct BloodIMidiMapping2Vtbl {
    BloodFUnknownVtbl base;
    uint32_t      (BLOOD_VST3_API *getNumMidi2ControllerAssignments)(void *self, int32_t direction);
    blood_tresult (BLOOD_VST3_API *getMidi2ControllerAssignments)(
        void *self,
        int32_t direction,
        const BloodMidi2AssignmentList *list
    );
    uint32_t      (BLOOD_VST3_API *getNumMidi1ControllerAssignments)(void *self, int32_t direction);
    blood_tresult (BLOOD_VST3_API *getMidi1ControllerAssignments)(
        void *self,
        int32_t direction,
        const BloodMidi1AssignmentList *list
    );
} BloodIMidiMapping2Vtbl;

BLOOD_VST3_EXPORT void *BLOOD_VST3_API GetPluginFactory(void);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_VST3_C_ABI_H */
