// Cut 6 verification: prove frontpair still loops output back to input after the strip.
// Writes a 440 Hz sine to frontpair's output and measures whether it reappears on its input.
#include <CoreAudio/AudioHardware.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>

static _Atomic unsigned long gInNonzero = 0, gInTotal = 0;
static _Atomic unsigned gInPeakMicro = 0;
static double gPhase = 0.0;

static OSStatus cb(AudioObjectID d, const AudioTimeStamp* n, const AudioBufferList* in,
                   const AudioTimeStamp* it, AudioBufferList* out, const AudioTimeStamp* ot, void* c)
{
    (void)d; (void)n; (void)it; (void)ot; (void)c;
    // write sine to every output channel
    if (out) {
        for (UInt32 b = 0; b < out->mNumberBuffers; ++b) {
            float* s = (float*)out->mBuffers[b].mData;
            UInt32 ch = out->mBuffers[b].mNumberChannels;
            UInt32 frames = out->mBuffers[b].mDataByteSize / sizeof(float) / (ch ? ch : 1);
            double ph = gPhase;
            for (UInt32 f = 0; f < frames; ++f) {
                float v = 0.2f * (float)sin(ph);
                ph += 2.0 * M_PI * 440.0 / 48000.0;
                for (UInt32 k = 0; k < ch; ++k) s[f*ch+k] = v;
            }
            gPhase = fmod(ph, 2.0*M_PI);
        }
    }
    // measure input (the looped-back signal)
    for (UInt32 b = 0; b < in->mNumberBuffers; ++b) {
        const float* s = (const float*)in->mBuffers[b].mData;
        UInt32 count = in->mBuffers[b].mDataByteSize / sizeof(float);
        for (UInt32 k = 0; k < count; ++k) {
            float m = s[k] < 0 ? -s[k] : s[k];
            if (m > 0.0f) atomic_fetch_add(&gInNonzero, 1);
            unsigned micro = (unsigned)(m * 1e6f);
            unsigned prev = atomic_load(&gInPeakMicro);
            while (micro > prev && !atomic_compare_exchange_weak(&gInPeakMicro, &prev, micro)) {}
        }
        atomic_fetch_add(&gInTotal, count);
    }
    return noErr;
}

int main(void)
{
    CFStringRef uid = CFSTR("frontpair_UID");
    AudioObjectPropertyAddress a = { kAudioHardwarePropertyTranslateUIDToDevice,
                                     kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioObjectID dev = kAudioObjectUnknown;
    UInt32 size = sizeof(dev);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof(CFStringRef), &uid, &size, &dev) != noErr
        || dev == kAudioObjectUnknown) {
        printf("FAIL: frontpair not found\n");
        return 1;
    }
    AudioDeviceIOProcID proc = NULL;
    if (AudioDeviceCreateIOProcID(dev, cb, NULL, &proc) != noErr || !proc) { printf("FAIL: CreateIOProcID\n"); return 1; }
    if (AudioDeviceStart(dev, proc) != noErr) { printf("FAIL: Start\n"); return 1; }
    printf("device %u started, looping 3s...\n", dev);
    sleep(3);
    AudioDeviceStop(dev, proc);
    AudioDeviceDestroyIOProcID(dev, proc);

    unsigned long tot = atomic_load(&gInTotal), nz = atomic_load(&gInNonzero);
    unsigned peak = atomic_load(&gInPeakMicro);
    printf("input: samples=%lu nonzero=%lu peak=%u.%06u\n", tot, nz, peak/1000000, peak%1000000);
    printf("%s\n", (nz > tot/2 && peak > 50000) ? "LOOPBACK PASS: output reappeared on input"
                                                 : "LOOPBACK FAIL: input did not reflect output");
    return 0;
}
