#include <cplug.h>
#include "filter.h"
void cplug_libraryLoad(void) {}
void cplug_libraryUnload(void) {}
void *cplug_createPlugin(CplugHostContext *ctx) { return calloc(1, sizeof(Filter)); }
void cplug_destroyPlugin(void *p) { free(p); }
uint32_t cplug_getNumInputBusses(void *p) { return 1; }
uint32_t cplug_getNumOutputBusses(void *p) { return 1; }
uint32_t cplug_getInputBusChannelCount(void *p, uint32_t i) { return 2; }
uint32_t cplug_getOutputBusChannelCount(void *p, uint32_t i) { return 2; }
void cplug_getInputBusName(void *p, uint32_t i, char *buf, size_t n) { *buf = 0; }
void cplug_getOutputBusName(void *p, uint32_t i, char *buf, size_t n) { *buf = 0; }
uint32_t cplug_getLatencyInSamples(void *p) { return 0; }
uint32_t cplug_getTailInSamples(void *p) { return 0; }
void cplug_setSampleRateAndBlockSize(void *p, double sr, uint32_t n) {}
void cplug_process(void *p, CplugProcessContext *ctx) {
    float **in = ctx->getAudioInput(ctx, 0), **out = ctx->getAudioOutput(ctx, 0);
    filter(p, in[0], in[1], out[0], out[1], ctx->numFrames);
}
uint32_t cplug_getNumParameters(void *p) { return 0; }
uint32_t cplug_getParameterID(void *p, uint32_t i) { return 0; }
uint32_t cplug_getParameterFlags(void *p, uint32_t i) { return 0; }
void cplug_getParameterRange(void *p, uint32_t i, double *a, double *b) {}
void cplug_getParameterName(void *p, uint32_t i, char *v, size_t n) {}
double cplug_getParameterValue(void *p, uint32_t i) { return 0; }
double cplug_getDefaultParameterValue(void *p, uint32_t i) { return 0; }
void cplug_setParameterValue(void *p, uint32_t i, double v) {}
double cplug_denormaliseParameterValue(void *p, uint32_t i, double v) { return v; }
double cplug_normaliseParameterValue(void *p, uint32_t i, double v) { return v; }
double cplug_parameterStringToValue(void *p, uint32_t i, const char *s) { return 0; }
void cplug_parameterValueToString(void *p, uint32_t i, char *s, size_t n, double v) {}
void cplug_saveState(void *p, const void *ctx, cplug_writeProc writer) {}
void cplug_loadState(void *p, const void *ctx, cplug_readProc reader) {}

// CPLUG references host_gui during init. The offline host never opens a view.
void *cplug_createGUI(void *p) { return NULL; }
void cplug_destroyGUI(void *g) {}
void cplug_setParent(void *g, void *parent) {}
void cplug_setVisible(void *g, bool v) {}
void cplug_setScaleFactor(void *g, float s) {}
void cplug_getSize(void *g, uint32_t *w, uint32_t *h) {}
void cplug_checkSize(void *g, uint32_t *w, uint32_t *h) {}
bool cplug_setSize(void *g, uint32_t w, uint32_t h) { return false; }
