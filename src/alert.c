#include "alert.h"

#include <SDL.h>

enum { RATE = 48000, DURATION = RATE * 160 / 1000, COOLDOWN = 650 };
static SDL_AudioDeviceID device;
static Sint16 chime[DURATION];
static Uint32 last_played;
static int played;

int alert_open(void)
{
    if (device) return 1;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) return 0;
    SDL_AudioSpec format = {.freq = RATE, .format = AUDIO_S16SYS, .channels = 1, .samples = 512};
    device = SDL_OpenAudioDevice(NULL, 0, &format, NULL, 0);
    if (!device) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return 0;
    }

    /* A quiet two-note chime with smooth attack and decay. */
    const float tau = 6.283185307f;
    for (int i = 0; i < DURATION; i++) {
        float t = (float)i / RATE;
        float first = t / 0.10f, second = (t - 0.048f) / 0.11f;
        float value = 0;
        if (first < 1)
            value += 0.055f * SDL_sinf(tau * 659.25f * t) * SDL_sinf(3.141592654f * first);
        if (second > 0 && second < 1)
            value += 0.045f * SDL_sinf(tau * 783.99f * (t - 0.048f)) * SDL_sinf(3.141592654f * second);
        chime[i] = (Sint16)(value * 32767);
    }
    SDL_PauseAudioDevice(device, 0);
    return 1;
}

void alert_play(void)
{
    Uint32 now = SDL_GetTicks();
    if (!device || (played && now - last_played < COOLDOWN) || SDL_GetQueuedAudioSize(device)) return;
    if (!SDL_QueueAudio(device, chime, sizeof chime)) {
        played = 1;
        last_played = now;
    }
}

void alert_silence(void)
{
    if (device) SDL_ClearQueuedAudio(device);
    played = 0;
}

void alert_close(void)
{
    if (!device) return;
    SDL_CloseAudioDevice(device);
    device = 0;
    played = 0;
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}
