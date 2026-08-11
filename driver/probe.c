// S2/S3 probe: proves an AudioServerPlugIn can act as a HAL client despite the prohibition in
// AudioServerPlugIn.h. Delete once capture.c supersedes it.

#include "probe.h"

#include <CoreAudio/AudioHardware.h>
#include <dispatch/dispatch.h>
#include <sys/syslog.h>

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
            Log("probe finished");
        });
    });
}
