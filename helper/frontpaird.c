// frontpaird — captures a channel pair from an input device and feeds it to the frontpair
// loopback device, which conferencing apps read as a microphone. This process holds the
// microphone TCC grant that the driver host cannot obtain (see PLUGIN.md, spike S3).
//
// The input device and frontpair run on independent clocks; a lock-free ring buffer absorbs
// the drift. Latency is irrelevant here — this is the send path to the call, not monitoring —
// so the ring is primed half full to give symmetric slack against over- and under-run.

#include <CoreAudio/AudioHardware.h>
#include <dispatch/dispatch.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

// ---- configuration: the entire config surface ----
#define kInputDeviceUID    "BuiltInMicrophoneDevice"  // TODO: iD14 device UID once known (spike S4)
#define kInputFirstChannel 0u                          // iD14 loopback is inputs 11+12 -> index 10
#define kOutputDeviceUID   "frontpair_UID"
#define kChannels          2u
#define kRingFrames        16384u                      // power of two; slack for clock drift

static float             gRing[kRingFrames * kChannels];
static _Atomic uint32_t  gWriteFrame;                  // sole writer: input callback
static _Atomic uint32_t  gReadFrame;                   // sole reader: frontpair callback
#define kRingMask (kRingFrames - 1u)

static float buffer_list_sample(const AudioBufferList* list, UInt32 frame, UInt32 channel)
{
    // Planar (one channel per buffer) and interleaved layouts both appear in the wild.
    if(list->mNumberBuffers > 1)
    {
        const AudioBuffer* b = &list->mBuffers[channel];
        return ((const float*)b->mData)[frame];
    }
    const AudioBuffer* b = &list->mBuffers[0];
    return ((const float*)b->mData)[frame * b->mNumberChannels + channel];
}

static UInt32 buffer_list_frames(const AudioBufferList* list)
{
    const AudioBuffer* b = &list->mBuffers[0];
    UInt32 channels = (list->mNumberBuffers > 1) ? 1 : b->mNumberChannels;
    return b->mDataByteSize / (UInt32)sizeof(float) / (channels ? channels : 1);
}

static OSStatus input_cb(AudioObjectID d, const AudioTimeStamp* now, const AudioBufferList* in,
                         const AudioTimeStamp* it, AudioBufferList* out, const AudioTimeStamp* ot, void* ctx)
{
    (void)d; (void)now; (void)it; (void)out; (void)ot; (void)ctx;
    UInt32 channels = (in->mNumberBuffers > 1) ? in->mNumberBuffers : in->mBuffers[0].mNumberChannels;
    UInt32 frames = buffer_list_frames(in);

    uint32_t w = atomic_load_explicit(&gWriteFrame, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&gReadFrame, memory_order_acquire);
    for(UInt32 f = 0; f < frames; ++f)
    {
        if(w - r >= kRingFrames) break;  // ring full: drop (drift overflow, brief)
        float* slot = &gRing[(w & kRingMask) * kChannels];
        for(UInt32 k = 0; k < kChannels; ++k)
        {
            UInt32 ch = kInputFirstChannel + k;
            if(ch >= channels) ch = channels - 1;  // fewer channels than asked: duplicate last
            slot[k] = buffer_list_sample(in, f, ch);
        }
        ++w;
    }
    atomic_store_explicit(&gWriteFrame, w, memory_order_release);
    return noErr;
}

static OSStatus output_cb(AudioObjectID d, const AudioTimeStamp* now, const AudioBufferList* in,
                          const AudioTimeStamp* it, AudioBufferList* out, const AudioTimeStamp* ot, void* ctx)
{
    (void)d; (void)now; (void)in; (void)it; (void)ot; (void)ctx;
    AudioBuffer* b = &out->mBuffers[0];
    UInt32 nch = b->mNumberChannels;
    float* dst = (float*)b->mData;
    UInt32 frames = b->mDataByteSize / (UInt32)sizeof(float) / (nch ? nch : 1);

    uint32_t r = atomic_load_explicit(&gReadFrame, memory_order_relaxed);
    uint32_t w = atomic_load_explicit(&gWriteFrame, memory_order_acquire);
    for(UInt32 f = 0; f < frames; ++f)
    {
        if(r == w)  // underrun: silence for the remainder of this cycle
        {
            for(; f < frames; ++f)
                for(UInt32 k = 0; k < nch; ++k) dst[f * nch + k] = 0.0f;
            break;
        }
        const float* slot = &gRing[(r & kRingMask) * kChannels];
        for(UInt32 k = 0; k < nch; ++k) dst[f * nch + k] = (k < kChannels) ? slot[k] : 0.0f;
        ++r;
    }
    atomic_store_explicit(&gReadFrame, r, memory_order_release);
    return noErr;
}

static AudioObjectID device_for_uid(const char* uid)
{
    CFStringRef s = CFStringCreateWithCString(NULL, uid, kCFStringEncodingUTF8);
    AudioObjectPropertyAddress a = { kAudioHardwarePropertyTranslateUIDToDevice,
                                     kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioObjectID dev = kAudioObjectUnknown;
    UInt32 size = sizeof(dev);
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof(CFStringRef), &s, &size, &dev);
    CFRelease(s);
    return dev;
}

int main(void)
{
    AudioObjectID input = device_for_uid(kInputDeviceUID);
    AudioObjectID output = device_for_uid(kOutputDeviceUID);
    if(input == kAudioObjectUnknown)  { fprintf(stderr, "frontpaird: input '%s' not found\n", kInputDeviceUID); return 1; }
    if(output == kAudioObjectUnknown) { fprintf(stderr, "frontpaird: output '%s' not found\n", kOutputDeviceUID); return 1; }

    // Prime the ring half full so drift has slack in both directions before the first click.
    atomic_store_explicit(&gWriteFrame, kRingFrames / 2, memory_order_relaxed);
    atomic_store_explicit(&gReadFrame, 0, memory_order_relaxed);

    AudioDeviceIOProcID inProc = NULL, outProc = NULL;
    if(AudioDeviceCreateIOProcID(input, input_cb, NULL, &inProc) != noErr ||
       AudioDeviceCreateIOProcID(output, output_cb, NULL, &outProc) != noErr)
    {
        fprintf(stderr, "frontpaird: could not create IO procs\n");
        return 1;
    }
    if(AudioDeviceStart(input, inProc) != noErr || AudioDeviceStart(output, outProc) != noErr)
    {
        fprintf(stderr, "frontpaird: could not start IO\n");
        return 1;
    }
    fprintf(stderr, "frontpaird: bridging '%s' ch%u+ -> '%s'\n", kInputDeviceUID, kInputFirstChannel, kOutputDeviceUID);

    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    int sig = 0;
    sigwait(&set, &sig);

    AudioDeviceStop(input, inProc);
    AudioDeviceStop(output, outProc);
    AudioDeviceDestroyIOProcID(input, inProc);
    AudioDeviceDestroyIOProcID(output, outProc);
    return 0;
}
