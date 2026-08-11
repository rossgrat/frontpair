// frontpaird — captures a channel pair from the audio interface and feeds it to the frontpair
// loopback device, which conferencing apps read as a microphone. This process holds the
// microphone TCC grant that the driver host cannot obtain (see PLUGIN.md, spike S3).
//
// Clock sync: the interface and frontpair are independent devices. This process measures the
// interface's true clock from its input timestamps and pushes it to frontpair (via a custom
// property), so frontpair ticks at the interface's rate. Both of this process's IO callbacks then
// advance on that one clock, so the ring between them never drifts — no resampling, drift absent.

#include <CoreAudio/AudioHardware.h>
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// ---- configuration: the entire config surface ----
#define kInputDeviceMatch  "Audient iD14"   // matched against device name (survives re-plugging)
#define kInputFirstChannel 10u              // iD14 loopback is inputs 11+12 -> zero-based 10
#define kOutputDeviceUID   "frontpair_UID"
#define kChannels          2u
#define kRingFrames        16384u           // power of two
#define kSampleRate        48000.0

enum { kFrontpairProperty_ClockTicks = 'fpck' };  // must match the driver

static float             gRing[kRingFrames * kChannels];
static _Atomic uint32_t  gWriteFrame;
static _Atomic uint32_t  gReadFrame;
#define kRingMask (kRingFrames - 1u)

// interface clock, sampled in the input callback and consumed by the pusher
static _Atomic double    gLatestSampleTime;
static _Atomic uint64_t  gLatestHostTime;

static float buffer_list_sample(const AudioBufferList* list, UInt32 frame, UInt32 channel)
{
    if(list->mNumberBuffers > 1)
        return ((const float*)list->mBuffers[channel].mData)[frame];
    const AudioBuffer* b = &list->mBuffers[0];
    return ((const float*)b->mData)[frame * b->mNumberChannels + channel];
}

static OSStatus input_cb(AudioObjectID d, const AudioTimeStamp* now, const AudioBufferList* in,
                         const AudioTimeStamp* it, AudioBufferList* out, const AudioTimeStamp* ot, void* ctx)
{
    (void)d; (void)now; (void)out; (void)ot; (void)ctx;
    UInt32 channels = (in->mNumberBuffers > 1) ? in->mNumberBuffers : in->mBuffers[0].mNumberChannels;
    UInt32 frames = in->mBuffers[0].mDataByteSize / (UInt32)sizeof(float) / ((in->mNumberBuffers > 1) ? 1 : channels);

    uint32_t w = atomic_load_explicit(&gWriteFrame, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&gReadFrame, memory_order_acquire);
    for(UInt32 f = 0; f < frames; ++f)
    {
        if(w - r >= kRingFrames) break;  // ring full: drop (drift overflow, transient)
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

    if(it != NULL && (it->mFlags & kAudioTimeStampHostTimeValid) && (it->mFlags & kAudioTimeStampSampleTimeValid))
    {
        atomic_store_explicit(&gLatestSampleTime, it->mSampleTime, memory_order_relaxed);
        atomic_store_explicit(&gLatestHostTime, it->mHostTime, memory_order_relaxed);
    }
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
        if(r == w)  // underrun: silence for the remainder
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

// Push the interface's measured host-ticks-per-frame to frontpair. Long baseline from a fixed
// anchor: for a crystal the rate is constant, so this converges to a rock-steady estimate.
static void push_clock(AudioObjectID frontpair)
{
    static int anchored = 0;
    static double anchorSample = 0;
    static uint64_t anchorHost = 0;

    double sample = atomic_load_explicit(&gLatestSampleTime, memory_order_relaxed);
    uint64_t host = atomic_load_explicit(&gLatestHostTime, memory_order_relaxed);
    if(host == 0) return;  // no input yet

    if(!anchored) { anchorSample = sample; anchorHost = host; anchored = 1; return; }

    double dFrames = sample - anchorSample;
    double dHost = (double)(host - anchorHost);
    if(dFrames < 24000.0) return;  // need ~0.5s of baseline before trusting the estimate

    double ticksPerFrame = dHost / dFrames;
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberFloat64Type, &ticksPerFrame);
    AudioObjectPropertyAddress a = { kFrontpairProperty_ClockTicks, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    CFPropertyListRef plist = number;
    AudioObjectSetPropertyData(frontpair, &a, 0, NULL, sizeof(CFPropertyListRef), &plist);
    CFRelease(number);

    // Bring-up diagnostic (~every 5s): measured rate and ring fill. A steady fill = no drift.
    static int tick = 0;
    if(++tick % 20 == 0)
    {
        static mach_timebase_info_data_t tb;
        if(tb.denom == 0) mach_timebase_info(&tb);
        double hz = dFrames * 1e9 * tb.denom / (dHost * tb.numer);
        int32_t fill = (int32_t)(atomic_load_explicit(&gWriteFrame, memory_order_relaxed)
                               - atomic_load_explicit(&gReadFrame, memory_order_relaxed));
        fprintf(stderr, "frontpaird: iD14 measured %.3f Hz, ring fill %d frames (target %u)\n",
                hz, fill, kRingFrames / 2);
    }
}

static AudioObjectID device_by_name(const char* needle)
{
    AudioObjectPropertyAddress la = { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    UInt32 size = 0;
    if(AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &la, 0, NULL, &size) != noErr) return kAudioObjectUnknown;
    UInt32 count = size / (UInt32)sizeof(AudioObjectID);
    AudioObjectID* devs = malloc(size);
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &la, 0, NULL, &size, devs);
    AudioObjectID found = kAudioObjectUnknown;
    for(UInt32 i = 0; i < count && found == kAudioObjectUnknown; ++i)
    {
        AudioObjectPropertyAddress na = { kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
        CFStringRef name = NULL; UInt32 ns = sizeof(name);
        if(AudioObjectGetPropertyData(devs[i], &na, 0, NULL, &ns, &name) == noErr && name)
        {
            char buf[256]; buf[0] = 0;
            CFStringGetCString(name, buf, sizeof(buf), kCFStringEncodingUTF8);
            CFRelease(name);
            if(strstr(buf, needle)) found = devs[i];
        }
    }
    free(devs);
    return found;
}

static AudioObjectID device_for_uid(const char* uid)
{
    CFStringRef s = CFStringCreateWithCString(NULL, uid, kCFStringEncodingUTF8);
    AudioObjectPropertyAddress a = { kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioObjectID dev = kAudioObjectUnknown; UInt32 size = sizeof(dev);
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof(CFStringRef), &s, &size, &dev);
    CFRelease(s);
    return dev;
}

static void set_nominal_rate(AudioObjectID dev, double rate)
{
    // The change is asynchronous, so request it then wait for it to actually apply before starting
    // IO — otherwise we might bridge at the old rate and drift hard.
    AudioObjectPropertyAddress a = { kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioObjectSetPropertyData(dev, &a, 0, NULL, sizeof(rate), &rate);
    for(int i = 0; i < 40; ++i)  // up to ~2s
    {
        Float64 now = 0; UInt32 size = sizeof(now);
        if(AudioObjectGetPropertyData(dev, &a, 0, NULL, &size, &now) == noErr && now == rate) return;
        usleep(50 * 1000);
    }
    fprintf(stderr, "frontpaird: warning: interface did not confirm %.0f Hz\n", rate);
}

int main(void)
{
    AudioObjectID input = device_by_name(kInputDeviceMatch);
    AudioObjectID output = device_for_uid(kOutputDeviceUID);
    if(input == kAudioObjectUnknown)  { fprintf(stderr, "frontpaird: input matching '%s' not found\n", kInputDeviceMatch); return 1; }
    if(output == kAudioObjectUnknown) { fprintf(stderr, "frontpaird: output '%s' not found\n", kOutputDeviceUID); return 1; }

    set_nominal_rate(input, kSampleRate);  // both ends must share the nominal rate; slaving handles the ppm drift

    atomic_store_explicit(&gWriteFrame, kRingFrames / 2, memory_order_relaxed);  // prime half full for drift slack
    atomic_store_explicit(&gReadFrame, 0, memory_order_relaxed);

    AudioDeviceIOProcID inProc = NULL, outProc = NULL;
    if(AudioDeviceCreateIOProcID(input, input_cb, NULL, &inProc) != noErr ||
       AudioDeviceCreateIOProcID(output, output_cb, NULL, &outProc) != noErr)
    { fprintf(stderr, "frontpaird: could not create IO procs\n"); return 1; }
    if(AudioDeviceStart(input, inProc) != noErr || AudioDeviceStart(output, outProc) != noErr)
    { fprintf(stderr, "frontpaird: could not start IO\n"); return 1; }
    fprintf(stderr, "frontpaird: bridging '%s' ch%u+ -> '%s', clock-slaved\n", kInputDeviceMatch, kInputFirstChannel, kOutputDeviceUID);

    dispatch_queue_t q = dispatch_queue_create("dev.grattafiori.frontpaird.clock", DISPATCH_QUEUE_SERIAL);
    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, q);
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC), 250 * NSEC_PER_MSEC, 50 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(timer, ^{ push_clock(output); });
    dispatch_resume(timer);

    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    int sig = 0;
    sigwait(&set, &sig);

    dispatch_source_cancel(timer);
    AudioDeviceStop(input, inProc);
    AudioDeviceStop(output, outProc);
    AudioDeviceDestroyIOProcID(input, inProc);
    AudioDeviceDestroyIOProcID(output, outProc);
    return 0;
}
