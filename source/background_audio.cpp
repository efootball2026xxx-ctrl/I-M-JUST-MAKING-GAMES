#include <stdint.h>
#include <stdio.h>

#include <audio/audio.h>
#include <sys/event_queue.h>
#include <sys/thread.h>

#include "background_audio.h"

#define PCM_PATH "/dev_hdd0/game/PONG00001/USRDIR/BACKGROUND.PCM"
#define AUDIO_CHANNELS 2
#define AUDIO_PORT_BLOCKS AUDIO_BLOCK_8

volatile int g_audio_running = 1;

static void fill_audio_block(float *buffer, FILE *pcm)
{
    unsigned char bytes[AUDIO_BLOCK_SAMPLES * AUDIO_CHANNELS * 2];
    const size_t needed = sizeof(bytes);
    size_t got = fread(bytes, 1, needed, pcm);
    unsigned int i;

    if (got < needed) {
        clearerr(pcm);
        if (fseek(pcm, 0, SEEK_SET) == 0)
            got += fread(bytes + got, 1, needed - got, pcm);
    }

    /* Convert little-endian signed 16-bit samples to the audio API's floats. */
    for (i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
        const size_t offset = i * AUDIO_CHANNELS * 2;
        if (offset + 3 < got) {
            const int16_t left = (int16_t)(
                (uint16_t)bytes[offset] | ((uint16_t)bytes[offset + 1] << 8)
            );
            const int16_t right = (int16_t)(
                (uint16_t)bytes[offset + 2] | ((uint16_t)bytes[offset + 3] << 8)
            );
            buffer[i * AUDIO_CHANNELS] = (float)left / 32768.0f;
            buffer[i * AUDIO_CHANNELS + 1] = (float)right / 32768.0f;
        } else {
            buffer[i * AUDIO_CHANNELS] = 0.0f;
            buffer[i * AUDIO_CHANNELS + 1] = 0.0f;
        }
    }
}

static float *audio_block_address(const audioPortConfig *config, u32 block)
{
    float *start = (float *)(uintptr_t)config->audioDataStart;
    return start + (size_t)config->channelCount * AUDIO_BLOCK_SAMPLES * block;
}

void background_audio_thread(void *unused)
{
    (void)unused;
    FILE *pcm = fopen(PCM_PATH, "rb");
    if (!pcm)
        return;

    bool initialized = false;
    bool opened = false;
    bool queue_created = false;
    bool queue_bound = false;
    bool started = false;
    u32 port = 0;
    sys_event_queue_t queue;
    sys_ipc_key_t queue_key;
    audioPortConfig config;
    audioPortParam params = {};

    if (audioInit() != 0)
        goto cleanup;
    initialized = true;

    params.numChannels = AUDIO_PORT_2CH;
    params.numBlocks = AUDIO_PORT_BLOCKS;
    params.attrib = AUDIO_PORT_INITLEVEL;
    params.level = 0.55f;
    if (audioPortOpen(&params, &port) != 0)
        goto cleanup;
    opened = true;

    if (audioGetPortConfig(port, &config) != 0)
        goto cleanup;
    if (audioCreateNotifyEventQueue(&queue, &queue_key) != 0)
        goto cleanup;
    queue_created = true;
    if (audioSetNotifyEventQueue(queue_key) != 0)
        goto cleanup;
    queue_bound = true;
    sysEventQueueDrain(queue);

    /* Prime every hardware block before playback begins. */
    for (u32 block = 0; block < config.numBlocks; ++block)
        fill_audio_block(audio_block_address(&config, block), pcm);

    if (audioPortStart(port) != 0)
        goto cleanup;
    started = true;

    while (g_audio_running) {
        sys_event_t event;
        if (sysEventQueueReceive(queue, &event, 20000) != 0)
            continue;

        if (audioGetPortConfig(port, &config) != 0)
            continue;

        /* readIndex is the address of the audio server's current block index. */
        volatile u64 *read_index =
            (volatile u64 *)(uintptr_t)config.readIndex;
        const u64 current = *read_index;
        const u32 next = (u32)((current + 1) % config.numBlocks);
        fill_audio_block(audio_block_address(&config, next), pcm);
    }

cleanup:
    if (started)
        audioPortStop(port);
    if (queue_bound)
        audioRemoveNotifyEventQueue(queue_key);
    if (opened)
        audioPortClose(port);
    if (queue_created)
        sysEventQueueDestroy(queue, 0);
    if (initialized)
        audioQuit();
    fclose(pcm);
}
