#ifndef GAME1_BACKGROUND_AUDIO_H
#define GAME1_BACKGROUND_AUDIO_H

#include <sys/thread.h>

extern volatile int g_audio_running;
void background_audio_thread(void *unused);

#endif
