// frontpaird — captures a channel pair from the audio interface and feeds it to the frontpair
// loopback device, which conferencing apps read as a microphone. This process holds the
// microphone TCC grant that the driver host cannot obtain (see PLUGIN.md, spike S3).
//
// Clock sync: the interface and frontpair are independent devices. This process makes frontpair
// FOLLOW the interface: it matches frontpair's nominal rate to the interface's (whatever the DJ
// app sets), then measures the interface's true clock and pushes it to frontpair via a custom
// property. frontpair then ticks at the interface's rate, so the ring between this process's two
// IO callbacks never drifts — no resampling, drift absent.
//
// Runs as a LaunchAgent, so it waits for the interface rather than exiting when it is absent:
// exiting would make launchd respawn it forever.
//
//   log stream --debug --predicate 'subsystem == "dev.grattafiori.frontpair"'

#include <CoreAudio/AudioHardware.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <math.h>
#include <os/log.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

// ---- configuration: the entire config surface ----
#define kInputDeviceMatch  "Audient iD14"   // matched against device name (survives re-plugging)
#define kInputFirstChannel 10u              // iD14 loopback is inputs 11+12 -> zero-based 10
#define kOutputDeviceUID   "frontpair_UID"
#define kChannels          2u
#define kRingFrames        16384u           // power of two
#define kMinBaselineFrames 24000.0          // ~0.5s before a clock estimate is trustworthy
#define kSupportDir        "Library/Application Support/dev.grattafiori.frontpaird"

enum { kFrontpairProperty_ClockTicks = 'fpck' };  // must match the driver

static float             gRing[kRingFrames * kChannels];
static _Atomic uint32_t  gWriteFrame;
static _Atomic uint32_t  gReadFrame;
#define kRingMask (kRingFrames - 1u)

// Measured interface clock, as Float64 bits; 0 = not yet known. Computed in the input callback so
// the (sample time, host time) pair is never read torn, then published as this single value.
static _Atomic uint64_t  gTicksBits;
static _Atomic int       gResetAnchor;      // rate changed or IO restarted: re-anchor the estimate
static _Atomic double    gFollowRate;       // nominal rate frontpair is currently matched to

// Bridge state. Only ever touched on gWorkQueue.
static AudioObjectID     gInput = kAudioObjectUnknown;
static AudioObjectID     gOutput = kAudioObjectUnknown;
static AudioDeviceIOProcID gInProc, gOutProc;
static int               gBridgeRunning;

static dispatch_queue_t  gWorkQueue;        // all device work; never a HAL callback thread
static os_log_t          gLog;

static const AudioObjectPropertyAddress kRateAddr =
    { kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
static const AudioObjectPropertyAddress kDeviceListAddr =
    { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };

// ---- audio ----

// Both interleaved (one buffer, N channels) and planar (N buffers) layouts occur; walk the list
// rather than assuming either.
static UInt32 total_channels(const AudioBufferList* list)
{
    UInt32 n = 0;
    for(UInt32 b = 0; b < list->mNumberBuffers; ++b) n += list->mBuffers[b].mNumberChannels;
    return n;
}

static UInt32 frame_count(const AudioBufferList* list)
{
    const AudioBuffer* b = &list->mBuffers[0];
    UInt32 nch = b->mNumberChannels ? b->mNumberChannels : 1;
    return b->mDataByteSize / (UInt32)sizeof(float) / nch;
}

static float sample_at(const AudioBufferList* list, UInt32 frame, UInt32 channel)
{
    UInt32 base = 0;
    for(UInt32 b = 0; b < list->mNumberBuffers; ++b)
    {
        UInt32 nch = list->mBuffers[b].mNumberChannels;
        if(channel < base + nch)
            return ((const float*)list->mBuffers[b].mData)[frame * nch + (channel - base)];
        base += nch;
    }
    return 0.0f;
}

static OSStatus input_cb(AudioObjectID d, const AudioTimeStamp* now, const AudioBufferList* in,
                         const AudioTimeStamp* it, AudioBufferList* out, const AudioTimeStamp* ot, void* ctx)
{
    (void)d; (void)now; (void)out; (void)ot; (void)ctx;
    if(in->mNumberBuffers == 0) return noErr;

    UInt32 channels = total_channels(in);
    UInt32 frames = frame_count(in);

    uint32_t w = atomic_load_explicit(&gWriteFrame, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&gReadFrame, memory_order_acquire);
    for(UInt32 f = 0; f < frames; ++f)
    {
        if(w - r >= kRingFrames) break;  // ring full: drop (drift overflow, transient)
        float* slot = &gRing[(w & kRingMask) * kChannels];
        for(UInt32 k = 0; k < kChannels; ++k)
        {
            UInt32 ch = kInputFirstChannel + k;
            slot[k] = (ch < channels) ? sample_at(in, f, ch) : 0.0f;
        }
        ++w;
    }
    atomic_store_explicit(&gWriteFrame, w, memory_order_release);

    // Clock estimate. Only this thread touches the anchor, so the pair is always consistent. A long
    // baseline from a fixed anchor converges hard: for a crystal the rate is constant.
    static int anchored = 0;
    static double anchorSample = 0.0, prevSample = -1.0;
    static uint64_t anchorHost = 0;

    if(it == NULL || !(it->mFlags & kAudioTimeStampHostTimeValid) || !(it->mFlags & kAudioTimeStampSampleTimeValid))
        return noErr;

    if(atomic_exchange_explicit(&gResetAnchor, 0, memory_order_relaxed)) anchored = 0;
    if(prevSample >= 0.0 && it->mSampleTime < prevSample) anchored = 0;  // IO restarted
    prevSample = it->mSampleTime;

    if(!anchored)
    {
        anchorSample = it->mSampleTime;
        anchorHost = it->mHostTime;
        anchored = 1;
        return noErr;
    }

    double dFrames = it->mSampleTime - anchorSample;
    if(dFrames >= kMinBaselineFrames)
    {
        double ticks = (double)(it->mHostTime - anchorHost) / dFrames;
        uint64_t bits;
        memcpy(&bits, &ticks, sizeof(bits));
        atomic_store_explicit(&gTicksBits, bits, memory_order_relaxed);
    }
    return noErr;
}

static OSStatus output_cb(AudioObjectID d, const AudioTimeStamp* now, const AudioBufferList* in,
                          const AudioTimeStamp* it, AudioBufferList* out, const AudioTimeStamp* ot, void* ctx)
{
    (void)d; (void)now; (void)in; (void)it; (void)ot; (void)ctx;
    if(out->mNumberBuffers == 0) return noErr;

    AudioBuffer* b = &out->mBuffers[0];
    UInt32 nch = b->mNumberChannels ? b->mNumberChannels : 1;
    float* dst = (float*)b->mData;
    UInt32 frames = b->mDataByteSize / (UInt32)sizeof(float) / nch;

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

// ---- devices ----

static double get_nominal_rate(AudioObjectID dev)
{
    Float64 r = 0; UInt32 s = sizeof(r);
    if(AudioObjectGetPropertyData(dev, &kRateAddr, 0, NULL, &s, &r) != noErr) return 0.0;
    return r;
}

// Match frontpair to whatever rate the interface is running; the DJ app owns the interface rate.
// The set is asynchronous, so wait for it to apply — always called on gWorkQueue, never a HAL thread.
static void follow_rate(void)
{
    double rate = get_nominal_rate(gInput);
    if(rate <= 0.0) return;
    atomic_store_explicit(&gFollowRate, rate, memory_order_relaxed);
    if(get_nominal_rate(gOutput) == rate) return;

    AudioObjectSetPropertyData(gOutput, &kRateAddr, 0, NULL, sizeof(rate), &rate);
    for(int i = 0; i < 40 && get_nominal_rate(gOutput) != rate; ++i) usleep(50 * 1000);  // up to ~2s
    os_log(gLog, "matched frontpair to %{public}.0f Hz", rate);
}

static OSStatus rate_listener(AudioObjectID dev, UInt32 n, const AudioObjectPropertyAddress* addrs, void* ctx)
{
    (void)dev; (void)n; (void)addrs; (void)ctx;
    atomic_store_explicit(&gResetAnchor, 1, memory_order_relaxed);
    dispatch_async(gWorkQueue, ^{ if(gBridgeRunning) follow_rate(); });
    return noErr;
}

// Publish the measured clock to frontpair, rejecting estimates that are wildly off the nominal
// rate (which mean the anchor spans a discontinuity).
static void push_clock(void)
{
    if(!gBridgeRunning) return;

    uint64_t bits = atomic_load_explicit(&gTicksBits, memory_order_relaxed);
    if(bits == 0) return;
    double ticks;
    memcpy(&ticks, &bits, sizeof(ticks));
    if(!(ticks > 0.0)) return;

    static mach_timebase_info_data_t tb;
    if(tb.denom == 0) mach_timebase_info(&tb);
    double hz = 1e9 * tb.denom / (ticks * tb.numer);
    double target = atomic_load_explicit(&gFollowRate, memory_order_relaxed);
    if(target > 0.0 && fabs(hz - target) / target > 0.02)
    {
        atomic_store_explicit(&gResetAnchor, 1, memory_order_relaxed);
        return;
    }

    CFNumberRef number = CFNumberCreate(NULL, kCFNumberFloat64Type, &ticks);
    if(number == NULL) return;
    AudioObjectPropertyAddress a = { kFrontpairProperty_ClockTicks, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    CFPropertyListRef plist = number;
    AudioObjectSetPropertyData(gOutput, &a, 0, NULL, sizeof(CFPropertyListRef), &plist);
    CFRelease(number);

    static int tick = 0;
    if(++tick % 20 == 0)  // ~every 5s: a steady fill means no drift
    {
        int32_t fill = (int32_t)(atomic_load_explicit(&gWriteFrame, memory_order_relaxed)
                               - atomic_load_explicit(&gReadFrame, memory_order_relaxed));
        os_log_debug(gLog, "interface %{public}.3f Hz, ring fill %{public}d frames (target %{public}u)",
                     hz, fill, kRingFrames / 2);
    }
}

static AudioObjectID device_by_name(const char* needle)
{
    UInt32 size = 0;
    if(AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &kDeviceListAddr, 0, NULL, &size) != noErr) return kAudioObjectUnknown;
    AudioObjectID* devs = malloc(size);
    if(devs == NULL) return kAudioObjectUnknown;
    if(AudioObjectGetPropertyData(kAudioObjectSystemObject, &kDeviceListAddr, 0, NULL, &size, devs) != noErr)
    {
        free(devs);
        return kAudioObjectUnknown;
    }

    UInt32 count = size / (UInt32)sizeof(AudioObjectID);
    AudioObjectID found = kAudioObjectUnknown;
    for(UInt32 i = 0; i < count && found == kAudioObjectUnknown; ++i)
    {
        AudioObjectPropertyAddress na = { kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
        CFStringRef name = NULL; UInt32 ns = sizeof(CFStringRef);
        if(AudioObjectGetPropertyData(devs[i], &na, 0, NULL, &ns, &name) == noErr && name != NULL)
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
    if(s == NULL) return kAudioObjectUnknown;
    AudioObjectPropertyAddress a = { kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioObjectID dev = kAudioObjectUnknown; UInt32 size = sizeof(dev);
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof(CFStringRef), &s, &size, &dev);
    CFRelease(s);
    return dev;
}

// ---- bridge lifecycle (gWorkQueue only) ----

static void stop_bridge(void)
{
    if(!gBridgeRunning) return;
    AudioObjectRemovePropertyListener(gInput, &kRateAddr, rate_listener, NULL);
    AudioDeviceStop(gInput, gInProc);
    AudioDeviceStop(gOutput, gOutProc);
    AudioDeviceDestroyIOProcID(gInput, gInProc);
    AudioDeviceDestroyIOProcID(gOutput, gOutProc);
    gInProc = gOutProc = NULL;
    gBridgeRunning = 0;
    gInput = gOutput = kAudioObjectUnknown;
    os_log(gLog, "bridge stopped");
}

static void start_bridge(void)
{
    if(gBridgeRunning) return;

    AudioObjectID in = device_by_name(kInputDeviceMatch);
    AudioObjectID out = device_for_uid(kOutputDeviceUID);
    if(in == kAudioObjectUnknown || out == kAudioObjectUnknown) return;  // wait for it to appear

    gInput = in;
    gOutput = out;
    follow_rate();

    atomic_store_explicit(&gTicksBits, 0, memory_order_relaxed);
    atomic_store_explicit(&gResetAnchor, 1, memory_order_relaxed);
    memset(gRing, 0, sizeof(gRing));
    atomic_store_explicit(&gReadFrame, 0, memory_order_relaxed);
    atomic_store_explicit(&gWriteFrame, kRingFrames / 2, memory_order_relaxed);  // prime for drift slack

    if(AudioDeviceCreateIOProcID(gInput, input_cb, NULL, &gInProc) != noErr ||
       AudioDeviceCreateIOProcID(gOutput, output_cb, NULL, &gOutProc) != noErr)
    {
        os_log_error(gLog, "could not create IO procs");
        if(gInProc) { AudioDeviceDestroyIOProcID(gInput, gInProc); gInProc = NULL; }
        if(gOutProc) { AudioDeviceDestroyIOProcID(gOutput, gOutProc); gOutProc = NULL; }
        return;
    }
    if(AudioDeviceStart(gInput, gInProc) != noErr || AudioDeviceStart(gOutput, gOutProc) != noErr)
    {
        os_log_error(gLog, "could not start IO");
        AudioDeviceStop(gInput, gInProc);
        AudioDeviceStop(gOutput, gOutProc);
        AudioDeviceDestroyIOProcID(gInput, gInProc);
        AudioDeviceDestroyIOProcID(gOutput, gOutProc);
        gInProc = gOutProc = NULL;
        return;
    }

    AudioObjectAddPropertyListener(gInput, &kRateAddr, rate_listener, NULL);
    gBridgeRunning = 1;
    os_log(gLog, "bridging '%{public}s' ch%{public}u+ -> '%{public}s' at %{public}.0f Hz, clock-slaved",
           kInputDeviceMatch, kInputFirstChannel, kOutputDeviceUID,
           atomic_load_explicit(&gFollowRate, memory_order_relaxed));
}

static OSStatus devices_changed(AudioObjectID dev, UInt32 n, const AudioObjectPropertyAddress* addrs, void* ctx)
{
    (void)dev; (void)n; (void)addrs; (void)ctx;
    dispatch_async(gWorkQueue, ^{
        AudioObjectID in = device_by_name(kInputDeviceMatch);
        if(in == kAudioObjectUnknown) stop_bridge();
        else if(gBridgeRunning && in != gInput) { stop_bridge(); start_bridge(); }  // re-plugged
        else start_bridge();
    });
    return noErr;
}

// ---- startup ----

// Two copies would both drive frontpair's output. The lock lives under the user's Application
// Support, not /tmp, which is world-writable: anything there can be squatted or symlinked.
static int claim_single_instance(void)
{
    const char* home = getenv("HOME");
    if(home == NULL) return 1;  // can't tell; assume we are alone rather than refuse to start

    char dir[PATH_MAX], path[PATH_MAX];
    if(snprintf(dir, sizeof(dir), "%s/%s", home, kSupportDir) >= (int)sizeof(dir)) return 1;
    mkdir(dir, 0700);
    if(snprintf(path, sizeof(path), "%s/lock", dir) >= (int)sizeof(path)) return 1;

    int fd = open(path, O_CREAT | O_RDWR | O_NOFOLLOW, 0600);
    if(fd < 0) return 1;
    return flock(fd, LOCK_EX | LOCK_NB) == 0;  // fd stays open for the process lifetime
}

int main(void)
{
    gLog = os_log_create("dev.grattafiori.frontpair", "helper");
    if(!claim_single_instance())
    {
        os_log(gLog, "already running");
        return 0;
    }

    gWorkQueue = dispatch_queue_create("dev.grattafiori.frontpaird.work", DISPATCH_QUEUE_SERIAL);

    // Watch the device list so the bridge follows the interface being unplugged and returning,
    // rather than exiting and leaving launchd to respawn us forever.
    AudioObjectAddPropertyListener(kAudioObjectSystemObject, &kDeviceListAddr, devices_changed, NULL);
    dispatch_async(gWorkQueue, ^{
        start_bridge();
        if(!gBridgeRunning) os_log(gLog, "waiting for '%{public}s'", kInputDeviceMatch);
    });

    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, gWorkQueue);
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC), 250 * NSEC_PER_MSEC, 50 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(timer, ^{ push_clock(); });
    dispatch_resume(timer);

    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    int sig = 0;
    sigwait(&set, &sig);

    dispatch_source_cancel(timer);
    AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &kDeviceListAddr, devices_changed, NULL);
    dispatch_sync(gWorkQueue, ^{ stop_bridge(); });
    os_log(gLog, "exiting on signal %{public}d", sig);
    return 0;
}
