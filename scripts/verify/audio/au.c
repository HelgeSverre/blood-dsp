#include "scene.h"
#include <AudioToolbox/AudioToolbox.h>
static OSStatus supply(void *ref, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus,
                       UInt32 frames, AudioBufferList *buffers) {
    assert(frames == (unsigned)block.frames && buffers->mNumberBuffers == 2);
    for (int c = 0; c < 2; c++) {
        AudioBuffer *b = &buffers->mBuffers[c];
        b->mDataByteSize = frames * sizeof(float);
        if (b->mData)
            memcpy(b->mData, block.in[c], b->mDataByteSize);
        else
            b->mData = block.in[c];
    }
    return noErr;
}
void render_au(void *lib) {
    AudioComponentFactoryFunction fn = (AudioComponentFactoryFunction)symbol(lib, "BloodDirectAuv2Factory");
    AudioComponentDescription desc = {block.inputs ? kAudioUnitType_Effect : kAudioUnitType_MusicDevice,
                                      block.inputs ? 'Gain' : 'Post', 'BlDs', 0, 0};
    assert(fn);
    AudioComponent comp = AudioComponentRegister(&desc, CFSTR("Blood DSP: Render check"), 0x20000, fn);
    AudioUnit au = NULL;
    assert(comp && AudioComponentInstanceNew(comp, &au) == noErr);
    AURenderCallbackStruct cb = {supply, NULL};
    if (block.inputs)
        assert(AudioUnitSetProperty(au, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb,
                                    sizeof(cb)) == noErr);
    for (int scope = kAudioUnitScope_Input; scope <= kAudioUnitScope_Output; scope++) {
        if (!block.inputs && scope == kAudioUnitScope_Input)
            continue;
        AudioStreamBasicDescription fmt;
        UInt32 size = sizeof(fmt);
        assert(AudioUnitGetProperty(au, kAudioUnitProperty_StreamFormat, scope, 0, &fmt, &size) == noErr);
        fmt.mSampleRate = 48000;
        assert(AudioUnitSetProperty(au, kAudioUnitProperty_StreamFormat, scope, 0, &fmt, size) == noErr);
    }
    assert(AudioUnitInitialize(au) == noErr);
    while (next_block()) {
        for (int i = 0; i < block.count; i++) {
            BloodEventV1 ev = block.events[i];
            if (!block.inputs) {
                uint8_t msg[3];
                encode_note(ev, msg);
                assert(MusicDeviceMIDIEvent(au, msg[0], msg[1], msg[2], ev.sample_offset) == noErr);
                continue;
            }
            AudioUnitParameterEvent point = {.scope = kAudioUnitScope_Global,
                                             .parameter = ev.target_id,
                                             .eventType = kParameterEvent_Immediate};
            point.eventValues.immediate.bufferOffset = ev.sample_offset;
            point.eventValues.immediate.value = ev.value;
            assert(AudioUnitScheduleParameters(au, &point, 1) == noErr);
        }
        struct {
            AudioBufferList list;
            AudioBuffer second;
        } abl;
        abl.list.mNumberBuffers = 2;
        for (int c = 0; c < 2; c++)
            abl.list.mBuffers[c] = (AudioBuffer){1, (UInt32)(block.frames * sizeof(float)), block.out[c]};
        AudioTimeStamp ts = {.mFlags = kAudioTimeStampSampleTimeValid, .mSampleTime = block.time};
        AudioUnitRenderActionFlags flags = 0;
        assert(AudioUnitRender(au, &flags, &ts, 0, block.frames, &abl.list) == noErr);
        save_block();
    }
    AudioUnitUninitialize(au);
    AudioComponentInstanceDispose(au);
}
