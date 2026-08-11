// readcheck — read a device's input by UID and report signal level. Points at frontpair to
// verify the helper pipeline, or at the iD14 to confirm its loopback carries the master.
// Usage: readcheck [device-uid] [seconds]   (defaults: frontpair_UID, 5)
#include <CoreAudio/AudioHardware.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static _Atomic unsigned long gNonzero = 0, gTotal = 0;
static _Atomic unsigned gPeakMicro = 0;

static OSStatus cb(AudioObjectID d, const AudioTimeStamp* n, const AudioBufferList* in,
                   const AudioTimeStamp* it, AudioBufferList* out, const AudioTimeStamp* ot, void* c)
{
    (void)d; (void)n; (void)it; (void)out; (void)ot; (void)c;
    for(UInt32 b = 0; b < in->mNumberBuffers; ++b)
    {
        const float* s = (const float*)in->mBuffers[b].mData;
        UInt32 count = in->mBuffers[b].mDataByteSize / sizeof(float);
        for(UInt32 k = 0; k < count; ++k)
        {
            float m = s[k] < 0 ? -s[k] : s[k];
            if(m > 0.0f) atomic_fetch_add(&gNonzero, 1);
            unsigned micro = (unsigned)(m * 1e6f);
            unsigned prev = atomic_load(&gPeakMicro);
            while(micro > prev && !atomic_compare_exchange_weak(&gPeakMicro, &prev, micro)) {}
        }
        atomic_fetch_add(&gTotal, count);
    }
    return noErr;
}

int main(int argc, char** argv)
{
    const char* uid = argc > 1 ? argv[1] : "frontpair_UID";
    int seconds = argc > 2 ? atoi(argv[2]) : 5;

    CFStringRef s = CFStringCreateWithCString(NULL, uid, kCFStringEncodingUTF8);
    AudioObjectPropertyAddress a = { kAudioHardwarePropertyTranslateUIDToDevice,
                                     kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioObjectID dev = kAudioObjectUnknown;
    UInt32 size = sizeof(dev);
    OSStatus st = AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof(CFStringRef), &s, &size, &dev);
    CFRelease(s);
    if(st != noErr || dev == kAudioObjectUnknown) { printf("FAIL: '%s' not found\n", uid); return 1; }

    AudioDeviceIOProcID proc = NULL;
    if(AudioDeviceCreateIOProcID(dev, cb, NULL, &proc) != noErr || !proc) { printf("FAIL: CreateIOProcID\n"); return 1; }
    if(AudioDeviceStart(dev, proc) != noErr) { printf("FAIL: Start\n"); return 1; }
    printf("reading '%s' (device %u) for %ds...\n", uid, dev, seconds);
    sleep(seconds);
    AudioDeviceStop(dev, proc);
    AudioDeviceDestroyIOProcID(dev, proc);

    unsigned long tot = atomic_load(&gTotal), nz = atomic_load(&gNonzero);
    unsigned peak = atomic_load(&gPeakMicro);
    printf("samples=%lu nonzero=%lu peak=%u.%06u\n", tot, nz, peak / 1000000, peak % 1000000);
    printf("%s\n", nz > 0 ? "SIGNAL PRESENT" : "SILENT");
    return 0;
}
