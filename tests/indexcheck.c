// indexcheck — unit tests for the helper's buffer-list indexing, which must handle interleaved,
// planar, and mixed layouts. Includes the helper source directly so it tests the real code.
#define main frontpaird_main
#include "../helper/frontpaird.c"
#undef main

#include <assert.h>

static int failures;

static void expect(const char* what, double got, double want)
{
    if(got != want)
    {
        fprintf(stderr, "FAIL %-40s got %g want %g\n", what, got, want);
        ++failures;
    }
}

// One buffer holding every channel, sample-interleaved.
static void test_interleaved(void)
{
    enum { kFrames = 4, kCh = 12 };
    float data[kFrames * kCh];
    for(int f = 0; f < kFrames; ++f)
        for(int c = 0; c < kCh; ++c) data[f * kCh + c] = (float)(f * 100 + c);

    char storage[sizeof(AudioBufferList)] = {0};
    AudioBufferList* list = (AudioBufferList*)storage;
    list->mNumberBuffers = 1;
    list->mBuffers[0].mNumberChannels = kCh;
    list->mBuffers[0].mDataByteSize = sizeof(data);
    list->mBuffers[0].mData = data;

    expect("interleaved total_channels", total_channels(list), kCh);
    expect("interleaved frame_count", frame_count(list), kFrames);
    expect("interleaved ch10 f0", sample_at(list, 0, 10), 10);
    expect("interleaved ch11 f3", sample_at(list, 3, 11), 311);
    expect("interleaved ch0 f2", sample_at(list, 2, 0), 200);
}

// One buffer per channel.
static void test_planar(void)
{
    enum { kFrames = 4, kCh = 12 };
    float data[kCh][kFrames];
    for(int c = 0; c < kCh; ++c)
        for(int f = 0; f < kFrames; ++f) data[c][f] = (float)(f * 100 + c);

    char storage[sizeof(AudioBufferList) + (kCh - 1) * sizeof(AudioBuffer)] = {0};
    AudioBufferList* list = (AudioBufferList*)storage;
    list->mNumberBuffers = kCh;
    for(int c = 0; c < kCh; ++c)
    {
        list->mBuffers[c].mNumberChannels = 1;
        list->mBuffers[c].mDataByteSize = sizeof(data[c]);
        list->mBuffers[c].mData = data[c];
    }

    expect("planar total_channels", total_channels(list), kCh);
    expect("planar frame_count", frame_count(list), kFrames);
    expect("planar ch10 f0", sample_at(list, 0, 10), 10);
    expect("planar ch11 f3", sample_at(list, 3, 11), 311);
}

// Several buffers, each carrying a group of channels — the layout the old code got wrong.
static void test_mixed(void)
{
    enum { kFrames = 4, kGroups = 2, kPerGroup = 6 };
    float data[kGroups][kFrames * kPerGroup];
    for(int g = 0; g < kGroups; ++g)
        for(int f = 0; f < kFrames; ++f)
            for(int c = 0; c < kPerGroup; ++c)
                data[g][f * kPerGroup + c] = (float)(f * 100 + g * kPerGroup + c);

    char storage[sizeof(AudioBufferList) + (kGroups - 1) * sizeof(AudioBuffer)] = {0};
    AudioBufferList* list = (AudioBufferList*)storage;
    list->mNumberBuffers = kGroups;
    for(int g = 0; g < kGroups; ++g)
    {
        list->mBuffers[g].mNumberChannels = kPerGroup;
        list->mBuffers[g].mDataByteSize = sizeof(data[g]);
        list->mBuffers[g].mData = data[g];
    }

    expect("mixed total_channels", total_channels(list), kGroups * kPerGroup);
    expect("mixed frame_count", frame_count(list), kFrames);
    expect("mixed ch10 f0", sample_at(list, 0, 10), 10);   // group 1, offset 4
    expect("mixed ch11 f3", sample_at(list, 3, 11), 311);
    expect("mixed ch5 f1", sample_at(list, 1, 5), 105);     // last channel of group 0
    expect("mixed ch6 f1", sample_at(list, 1, 6), 106);     // first channel of group 1
    expect("mixed out-of-range", sample_at(list, 0, 99), 0);
}

int main(void)
{
    test_interleaved();
    test_planar();
    test_mixed();
    printf("%s: buffer-list indexing\n", failures ? "FAIL" : "PASS");
    return failures != 0;
}
