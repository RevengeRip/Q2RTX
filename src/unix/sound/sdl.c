/*
Copyright (C) 2007-2008 Andrey Nazarov

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

//
// snd_sdl.c
//

#include "shared/shared.h"
#include "common/zone.h"
#include "client/sound/dma.h"
#include <SDL3/SDL.h>

static SDL_AudioStream *audio_stream;
static SDL_AudioDeviceID audio_device;

// called by SDL when the audio device needs more data; feeds the
// DMA ring buffer into the audio stream
static void Filler(void *userdata, SDL_AudioStream *stream, int additional_amount, int total_amount)
{
    int len = min(additional_amount, dma.samples << 1);
    int size = dma.samples << 1;
    int pos = dma.samplepos << 1;
    int wrapped = pos + len - size;

    if (len <= 0)
        return;

    if (wrapped < 0) {
        SDL_PutAudioStreamData(stream, dma.buffer + pos, len);
        dma.samplepos += len >> 1;
    } else {
        int remaining = size - pos;
        SDL_PutAudioStreamData(stream, dma.buffer + pos, remaining);
        SDL_PutAudioStreamData(stream, dma.buffer, wrapped);
        dma.samplepos = wrapped >> 1;
    }
}

static void Shutdown(void)
{
    Com_Printf("Shutting down SDL audio.\n");

    if (audio_stream) {
        // destroying the stream also closes the bound audio device
        SDL_DestroyAudioStream(audio_stream);
        audio_stream = NULL;
    }
    audio_device = 0;

    SDL_QuitSubSystem(SDL_INIT_AUDIO);

    Z_Freep((void**)&dma.buffer);
}

static sndinitstat_t Init(void)
{
    SDL_AudioSpec desired;
    int freq;

    switch (s_khz->integer) {
    case 48:
        freq = 48000;
        break;
    case 44:
        freq = 44100;
        break;
    case 22:
        freq = 22050;
        break;
    default:
        freq = 11025;
        break;
    }

    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        Com_EPrintf("Couldn't initialize SDL audio: %s\n", SDL_GetError());
        return SIS_FAILURE;
    }

    memset(&desired, 0, sizeof(desired));
    desired.format = SDL_AUDIO_S16LE;
    desired.channels = 2;
    desired.freq = freq;

    // open the default playback device and create an audio stream on it;
    // the get callback is attached below, once the DMA buffer is ready
    audio_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                             &desired, NULL, NULL);
    if (!audio_stream) {
        Com_EPrintf("Couldn't open SDL audio: %s\n", SDL_GetError());
        goto fail1;
    }

    audio_device = SDL_GetAudioStreamDevice(audio_stream);

    dma.speed = desired.freq;
    dma.channels = desired.channels;
    dma.samples = 0x8000 * desired.channels;
    dma.submission_chunk = 1;
    dma.samplebits = 16;
    dma.buffer = Z_Mallocz(dma.samples * 2);
    dma.samplepos = 0;

    if (!SDL_SetAudioStreamGetCallback(audio_stream, Filler, NULL)) {
        Com_EPrintf("Couldn't set SDL audio callback: %s\n", SDL_GetError());
        goto fail2;
    }

    Com_Printf("Using SDL audio driver: %s\n", SDL_GetCurrentAudioDriver());

    return SIS_SUCCESS;

fail2:
    SDL_DestroyAudioStream(audio_stream);
    audio_stream = NULL;
fail1:
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return SIS_FAILURE;
}

static void BeginPainting(void)
{
    // blocks until any running audio callback has finished,
    // so the DMA buffer isn't modified while it is being read
    if (audio_stream)
        SDL_LockAudioStream(audio_stream);
}

static void Submit(void)
{
    if (audio_stream)
        SDL_UnlockAudioStream(audio_stream);
}

static void Activate(bool active)
{
    if (!audio_device)
        return;

    if (active) {
        SDL_ResumeAudioDevice(audio_device);
    } else {
        SDL_PauseAudioDevice(audio_device);
    }
}

const snddma_driver_t snddma_sdl = {
    .name = "sdl",
    .init = Init,
    .shutdown = Shutdown,
    .begin_painting = BeginPainting,
    .submit = Submit,
    .activate = Activate,
};