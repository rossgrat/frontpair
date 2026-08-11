// S2/S3 probe: proves an AudioServerPlugIn can act as a HAL client despite the prohibition in
// AudioServerPlugIn.h. Delete once capture.c supersedes it.

#include "probe.h"

#include <CoreAudio/AudioHardware.h>
#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <sys/syslog.h>

// Stand-in for the iD14 until the hardware is present; swap the UID for S4.
#ifndef kProbe_Target_UID
#define kProbe_Target_UID "BuiltInMicrophoneDevice"
#endif

#define Log(fmt, ...) syslog(LOG_NOTICE, "frontpair_probe: " fmt, ##__VA_ARGS__)

static void log_cfstring(const char* label, AudioObjectID device, CFStringRef value)
{
    char buffer[256] = "<none>";
    if(value != NULL)
    {
        CFStringGetCString(value, buffer, sizeof(buffer), kCFStringEncodingUTF8);
        CFRelease(value);
    }
    Log("  device %u %s = %s", device, label, buffer);
}

static CFStringRef copy_string_property(AudioObjectID device, AudioObjectPropertySelector selector)
{
    AudioObjectPropertyAddress address = { selector, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    CFStringRef value = NULL;
    UInt32 size = sizeof(CFStringRef);
    if(AudioObjectGetPropertyData(device, &address, 0, NULL, &size, &value) != noErr)
    {
        return NULL;
    }
    return value;
}

static UInt32 input_channel_count(AudioObjectID device)
{
    AudioObjectPropertyAddress address = { kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeInput, kAudioObjectPropertyElementMain };
    UInt32 size = 0;
    if(AudioObjectGetPropertyDataSize(device, &address, 0, NULL, &size) != noErr || size == 0)
    {
        return 0;
    }

    AudioBufferList* buffers = malloc(size);
    if(buffers == NULL)
    {
        return 0;
    }

    UInt32 channels = 0;
    if(AudioObjectGetPropertyData(device, &address, 0, NULL, &size, buffers) == noErr)
    {
        for(UInt32 i = 0; i < buffers->mNumberBuffers; ++i)
        {
            channels += buffers->mBuffers[i].mNumberChannels;
        }
    }
    free(buffers);
    return channels;
}

static void enumerate(void)
{
    AudioObjectPropertyAddress address = { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };

    UInt32 size = 0;
    OSStatus status = AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &address, 0, NULL, &size);
    if(status != noErr)
    {
        Log("FAIL: device list size query returned %d", (int)status);
        return;
    }

    UInt32 count = size / (UInt32)sizeof(AudioObjectID);
    AudioObjectID* devices = malloc(size);
    if(devices == NULL)
    {
        return;
    }

    status = AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, NULL, &size, devices);
    if(status != noErr)
    {
        Log("FAIL: device list query returned %d", (int)status);
        free(devices);
        return;
    }

    Log("PASS: HAL client API reachable from plug-in, %u devices", count);
    for(UInt32 i = 0; i < count; ++i)
    {
        log_cfstring("uid", devices[i], copy_string_property(devices[i], kAudioDevicePropertyDeviceUID));
        log_cfstring("name", devices[i], copy_string_property(devices[i], kAudioObjectPropertyName));
        Log("  device %u inputs = %u", devices[i], input_channel_count(devices[i]));
    }
    free(devices);
}

static _Atomic UInt64 gProbe_Frames = 0;
static _Atomic UInt32 gProbe_Callbacks = 0;
static _Atomic UInt32 gProbe_PeakMilli = 0;

static OSStatus capture_callback(AudioObjectID device, const AudioTimeStamp* now, const AudioBufferList* inputData, const AudioTimeStamp* inputTime, AudioBufferList* outputData, const AudioTimeStamp* outputTime, void* context)
{
    (void)device; (void)now; (void)inputTime; (void)outputData; (void)outputTime; (void)context;

    Float32 peak = 0.0f;
    UInt64 frames = 0;
    for(UInt32 i = 0; i < inputData->mNumberBuffers; ++i)
    {
        const AudioBuffer* buffer = &inputData->mBuffers[i];
        const Float32* samples = (const Float32*)buffer->mData;
        UInt32 count = buffer->mDataByteSize / (UInt32)sizeof(Float32);
        if(buffer->mNumberChannels > 0)
        {
            frames = count / buffer->mNumberChannels;
        }
        for(UInt32 s = 0; s < count; ++s)
        {
            Float32 magnitude = samples[s] < 0.0f ? -samples[s] : samples[s];
            if(magnitude > peak)
            {
                peak = magnitude;
            }
        }
    }

    // Realtime thread: accumulate only, never log or allocate here.
    UInt32 peakMilli = (UInt32)(peak * 1000.0f);
    UInt32 previous = atomic_load(&gProbe_PeakMilli);
    while(peakMilli > previous && !atomic_compare_exchange_weak(&gProbe_PeakMilli, &previous, peakMilli))
    {
    }
    atomic_fetch_add(&gProbe_Frames, frames);
    atomic_fetch_add(&gProbe_Callbacks, 1);
    return noErr;
}

static AudioObjectID device_for_uid(CFStringRef uid)
{
    AudioObjectPropertyAddress address = { kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioObjectID device = kAudioObjectUnknown;
    UInt32 size = sizeof(device);
    if(AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, sizeof(CFStringRef), &uid, &size, &device) != noErr)
    {
        return kAudioObjectUnknown;
    }
    return device;
}

static void capture_test(dispatch_queue_t queue)
{
    AudioObjectID device = device_for_uid(CFSTR(kProbe_Target_UID));
    if(device == kAudioObjectUnknown)
    {
        Log("capture: target %s not present, skipping", kProbe_Target_UID);
        return;
    }

    Float64 sampleRate = 0.0;
    AudioObjectPropertyAddress rateAddress = { kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    UInt32 rateSize = sizeof(sampleRate);
    AudioObjectGetPropertyData(device, &rateAddress, 0, NULL, &rateSize, &sampleRate);
    Log("capture: target %s is device %u at %.0f Hz, %u inputs", kProbe_Target_UID, device, sampleRate, input_channel_count(device));

    AudioDeviceIOProcID procID = NULL;
    OSStatus status = AudioDeviceCreateIOProcID(device, capture_callback, NULL, &procID);
    if(status != noErr || procID == NULL)
    {
        Log("capture: FAIL CreateIOProcID returned %d", (int)status);
        return;
    }

    status = AudioDeviceStart(device, procID);
    if(status != noErr)
    {
        Log("capture: FAIL AudioDeviceStart returned %d", (int)status);
        AudioDeviceDestroyIOProcID(device, procID);
        return;
    }
    Log("capture: started, sampling for 10s");

    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC), queue, ^{
        AudioDeviceStop(device, procID);
        AudioDeviceDestroyIOProcID(device, procID);

        UInt32 callbacks = atomic_load(&gProbe_Callbacks);
        UInt64 frames = atomic_load(&gProbe_Frames);
        UInt32 peakMilli = atomic_load(&gProbe_PeakMilli);

        if(callbacks == 0)
        {
            Log("capture: FAIL no callbacks fired");
        }
        else if(peakMilli == 0)
        {
            Log("capture: SILENT %u callbacks, %llu frames, peak 0.000 (started but no signal, suspect TCC)", callbacks, frames);
        }
        else
        {
            Log("capture: PASS %u callbacks, %llu frames, peak %u.%03u", callbacks, frames, peakMilli / 1000, peakMilli % 1000);
        }
    });
}

void frontpair_ProbeHAL(void)
{
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        dispatch_queue_t queue = dispatch_queue_create("dev.grattafiori.frontpair.probe", DISPATCH_QUEUE_SERIAL);
        // Deferred so Initialize returns before any client call: a blocked HAL call during
        // coreaudiod startup would wedge system audio rather than just fail.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), queue, ^{
            Log("probe starting");
            enumerate();
            capture_test(queue);
        });
    });
}
