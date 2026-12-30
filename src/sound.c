/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "sound.h"

#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "opl3.h"
#include "startup_report.h"

enum {
    RATE = 48000,
    LATENCY = RATE * 40 / 1000,
    RESYNC = RATE * 60 / 1000,
    RING = 1 << 16, /* Samples of PCM timeline. */
    EVENTS = 1 << 14,
    CHUNK = 256,
};

typedef struct {
    uint64_t sample;
    uint16_t reg;
    uint8_t value;
} OplEvent;

typedef struct {
    uint32_t address, count;           /* Programmed values. */
    uint32_t current_address, current; /* current is bytes left minus one. */
    uint8_t page, mode;
    bool masked;
} DmaChannel;

struct Sound {
    uint8_t *memory;
    uint32_t memory_size;
    SDL_AudioStream *stream;
    SDL_Mutex *lock;

    /* Shared with the audio thread. */
    opl3_chip chip;
    OplEvent events[EVENTS];
    unsigned event_head, event_tail;
    int16_t pcm[RING][2];
    uint64_t play, written;
    bool playing;
    int volume; /* Percent. */

    /* OPL host interface. */
    uint8_t opl_index[2];
    uint8_t opl_registers[512]; /* To restore the chip. */
    uint8_t timer_value[2], timer_control, timer_status;
    uint64_t timer_start[2];

    /* DSP. */
    uint8_t reset_line;
    uint8_t output[16];
    int output_count;
    uint8_t command, arguments[3];
    int argument_count, argument_needed;
    double rate;
    bool speaker, dma_active, auto_init, paused, irq_line, irq_due;
    bool stereo, is_signed; /* Of samples from memory. */
    int channel;            /* The next byte is for. */
    int16_t sample[2];
    uint32_t block, left;
    uint64_t dma_time; /* Nanoseconds when the next byte plays. */
    double dma_fraction;
    uint8_t mixer_index, mixer[256];

    DmaChannel dma[4];
    bool flip_flop;
};

static uint64_t to_samples(uint64_t now)
{
    return now / 1000 * RATE / 1000000;
}

/* Runs on SDL's audio thread. */
static void SDLCALL render(void *user, SDL_AudioStream *stream, int additional, int total)
{
    (void)total;
    Sound *s = user;
    int16_t out[CHUNK * 2];
    while (additional > 0) {
        int frames = SDL_min(CHUNK, (additional + 3) / 4);
        SDL_LockMutex(s->lock);
        uint64_t target = s->written > LATENCY ? s->written - LATENCY : 0;
        if (!s->playing || s->play > target + RESYNC || s->play + RESYNC < target) {
            s->play = target;
            s->playing = true;
        }
        for (int i = 0; i < frames; ++i) {
            while (s->event_tail != s->event_head &&
                   s->events[s->event_tail % EVENTS].sample <= s->play) {
                const OplEvent *event = &s->events[s->event_tail++ % EVENTS];
                OPL3_WriteReg(&s->chip, event->reg, event->value);
            }
            int16_t opl[2];
            OPL3_GenerateResampled(&s->chip, opl);
            int16_t *pcm = s->pcm[s->play % RING];
            for (int side = 0; side < 2; ++side) {
                int mixed = (opl[side] * 2 + pcm[side]) * s->volume / 100;
                out[2 * i + side] = (int16_t)SDL_clamp(mixed, -32768, 32767);
            }
            pcm[0] = pcm[1] = 0;
            ++s->play;
        }
        SDL_UnlockMutex(s->lock);
        if (!SDL_PutAudioStreamData(stream, out, frames * 4))
            return;
        additional -= frames * 4;
    }
}

Sound *sound_open(uint8_t *memory, uint32_t memory_size, bool muted)
{
    Sound *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->memory = memory;
    s->memory_size = memory_size;
    s->rate = 11025;
    s->volume = 100;
    for (int i = 0; i < 4; ++i)
        s->dma[i].masked = true;
    OPL3_Reset(&s->chip, RATE);
    if (muted)
        return s;

    s->lock = SDL_CreateMutex();
    if (s->lock && SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SDL_AudioSpec format = { .format = SDL_AUDIO_S16, .channels = 2, .freq = RATE };
        s->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, render, s);
    }
    if (s->stream) {
        SDL_ResumeAudioStreamDevice(s->stream);
        report_audio(SDL_GetAudioStreamDevice(s->stream));
    } else {
        SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "No sound: %s", SDL_GetError());
    }
    return s;
}

void sound_close(Sound *s)
{
    if (!s)
        return;
    if (s->stream)
        SDL_DestroyAudioStream(s->stream);
    if (s->lock)
        SDL_DestroyMutex(s->lock);
    free(s);
}

void sound_pause(Sound *s, bool paused)
{
    if (!s->stream)
        return;
    if (paused)
        SDL_PauseAudioStreamDevice(s->stream);
    else
        SDL_ResumeAudioStreamDevice(s->stream);
}

void sound_volume(Sound *s, int percent)
{
    if (s->lock)
        SDL_LockMutex(s->lock);
    s->volume = percent;
    if (s->lock)
        SDL_UnlockMutex(s->lock);
}

/* Starts the chip again with the current registers. Held notes begin anew. */
static void restore_chip(Sound *s)
{
    OPL3_Reset(&s->chip, RATE);
    OPL3_WriteReg(&s->chip, 0x105, s->opl_registers[0x105]);
    OPL3_WriteReg(&s->chip, 0x104, s->opl_registers[0x104]);
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < 512; ++i) {
            /* B0h to BDh start notes, so they come last. */
            bool key = (i & 0xf0) == 0xb0;
            if (key == pass && i != 0x104 && i != 0x105 && (i & 0xff) >= 8)
                OPL3_WriteReg(&s->chip, (uint16_t)i, s->opl_registers[i]);
        }
    }
    s->event_tail = s->event_head;
    memset(s->pcm, 0, sizeof s->pcm);
    s->playing = false;
}

void sound_state(Sound *s, State *state)
{
    STATE_IO(state, s->opl_index);
    STATE_IO(state, s->opl_registers);
    STATE_IO(state, s->timer_value);
    STATE_IO(state, s->timer_control);
    STATE_IO(state, s->timer_status);
    STATE_IO(state, s->timer_start);
    STATE_IO(state, s->reset_line);
    STATE_IO(state, s->output);
    STATE_IO(state, s->output_count);
    STATE_IO(state, s->command);
    STATE_IO(state, s->arguments);
    STATE_IO(state, s->argument_count);
    STATE_IO(state, s->argument_needed);
    STATE_IO(state, s->rate);
    STATE_IO(state, s->speaker);
    STATE_IO(state, s->dma_active);
    STATE_IO(state, s->auto_init);
    STATE_IO(state, s->paused);
    STATE_IO(state, s->irq_line);
    STATE_IO(state, s->irq_due);
    STATE_IO(state, s->stereo);
    STATE_IO(state, s->is_signed);
    STATE_IO(state, s->channel);
    STATE_IO(state, s->sample);
    STATE_IO(state, s->block);
    STATE_IO(state, s->left);
    STATE_IO(state, s->dma_time);
    STATE_IO(state, s->dma_fraction);
    STATE_IO(state, s->mixer_index);
    STATE_IO(state, s->mixer);
    STATE_IO(state, s->dma);
    STATE_IO(state, s->flip_flop);
    if (!state->loading)
        return;
    if (s->lock)
        SDL_LockMutex(s->lock);
    restore_chip(s);
    if (s->lock)
        SDL_UnlockMutex(s->lock);
}

static int dma_register(unsigned port, bool *page)
{
    *page = true;
    switch (port) {
    case 0x87: return 0;
    case 0x83: return 1;
    case 0x81: return 2;
    case 0x82: return 3;
    }
    *page = false;
    return port < 8 ? (int)(port / 2) : -1;
}

bool sound_owns_port(unsigned port)
{
    bool page;
    return (port >= 0x220 && port < 0x230) || (port >= 0x388 && port < 0x38c) || port <= 0x0f ||
           dma_register(port, &page) >= 0;
}

/* The game detects the chip by running its timers. */
static uint8_t opl_status(Sound *s, uint64_t now)
{
    for (int i = 0; i < 2; ++i) {
        uint64_t period = (256u - s->timer_value[i]) * (i ? 320000ull : 80000ull);
        bool running = s->timer_control >> i & 1, masked = s->timer_control >> (6 - i) & 1;
        if (running && !masked && now - s->timer_start[i] >= period)
            s->timer_status |= (uint8_t)(0x80 | 0x40 >> i);
    }
    return s->timer_status;
}

static void opl_write(Sound *s, int bank, uint8_t value, uint64_t now)
{
    uint8_t index = s->opl_index[bank];
    if (!bank && (index == 2 || index == 3)) {
        s->timer_value[index - 2] = value;
    } else if (!bank && index == 4) {
        if (value & 0x80) {
            s->timer_status = 0;
            return;
        }
        for (int i = 0; i < 2; ++i) {
            if (value >> i & 1 && !(s->timer_control >> i & 1))
                s->timer_start[i] = now;
        }
        s->timer_control = value;
    }
    s->opl_registers[bank << 8 | index] = value;
    if (!s->stream)
        return;
    SDL_LockMutex(s->lock);
    if (s->event_head - s->event_tail < EVENTS)
        s->events[s->event_head++ % EVENTS] = (OplEvent){
            to_samples(now), (uint16_t)(bank << 8 | index), value };
    SDL_UnlockMutex(s->lock);
}

static void dsp_output(Sound *s, uint8_t value)
{
    if (s->output_count < (int)sizeof s->output)
        s->output[s->output_count++] = value;
}

/* The mode has the bits of the Sound Blaster 16. */
static void dsp_start(Sound *s, uint32_t length, bool auto_init, uint8_t mode, uint64_t now)
{
    s->stereo = mode & 0x20;
    s->is_signed = mode & 0x10;
    s->channel = 0;
    s->block = s->left = length;
    s->auto_init = auto_init;
    s->paused = false;
    if (!s->dma_active)
        s->dma_time = now;
    s->dma_active = true;
}

static void dsp_command(Sound *s, uint64_t now)
{
    const uint8_t *a = s->arguments;
    uint32_t length = (uint32_t)(a[0] | a[1] << 8) + 1;
    switch (s->command) {
    case 0x10: { /* Direct output. */
        SDL_LockMutex(s->lock);
        int16_t *pcm = s->pcm[to_samples(now) % RING];
        pcm[0] = pcm[1] = (int16_t)((a[0] - 128) * 128);
        SDL_UnlockMutex(s->lock);
        break;
    }
    case 0x14: case 0x15: case 0x91:
        dsp_start(s, length, false, 0, now);
        break;
    case 0x1c: case 0x90:
        dsp_start(s, s->block, true, 0, now);
        break;
    case 0xc0: case 0xc2: case 0xc4: case 0xc6: /* 8 bits on a Sound Blaster 16. */
        dsp_start(s, (uint32_t)(a[1] | a[2] << 8) + 1, s->command & 4, a[0], now);
        break;
    case 0x40:
        s->rate = 1000000.0 / (256 - a[0]);
        break;
    case 0x41: case 0x42:
        s->rate = a[0] << 8 | a[1];
        break;
    case 0x48:
        s->block = length;
        break;
    case 0xd0:
        s->paused = true;
        break;
    case 0xd1: case 0xd3:
        s->speaker = s->command == 0xd1;
        break;
    case 0xd4:
        if (s->paused)
            s->dma_time = now;
        s->paused = false;
        break;
    case 0xd8:
        dsp_output(s, s->speaker ? 0xff : 0);
        break;
    case 0xda:
        s->auto_init = false;
        break;
    case 0xe0:
        dsp_output(s, (uint8_t)~a[0]);
        break;
    case 0xe1:
        dsp_output(s, 3);
        dsp_output(s, 2);
        break;
    case 0xf2:
        s->irq_due = true;
        break;
    }
}

static int dsp_argument_count(uint8_t command)
{
    if (command >= 0xb0 && command <= 0xcf)
        return 3;
    switch (command) {
    case 0x10: case 0x40: case 0xe0: case 0xe4:
        return 1;
    case 0x14: case 0x15: case 0x16: case 0x17: case 0x41: case 0x42: case 0x48:
    case 0x74: case 0x75: case 0x76: case 0x77: case 0x80:
        return 2;
    }
    return 0;
}

static void dsp_write(Sound *s, uint8_t value, uint64_t now)
{
    if (s->argument_needed) {
        s->arguments[s->argument_count++] = value;
    } else {
        s->command = value;
        s->argument_count = 0;
        s->argument_needed = dsp_argument_count(value);
    }
    if (s->argument_count == s->argument_needed) {
        s->argument_needed = 0;
        dsp_command(s, now);
    }
}

static void dma_write(Sound *s, unsigned port, uint8_t value)
{
    bool page;
    int number = dma_register(port, &page);
    if (number >= 0) {
        DmaChannel *channel = &s->dma[number];
        if (page) {
            channel->page = value;
            return;
        }
        uint32_t *target = port & 1 ? &channel->count : &channel->address;
        *target = s->flip_flop ? (*target & 0xff) | (uint32_t)value << 8 : (*target & 0xff00) | value;
        s->flip_flop = !s->flip_flop;
        channel->current_address = channel->address;
        channel->current = channel->count;
        return;
    }
    switch (port) {
    case 0x0a:
        s->dma[value & 3].masked = value & 4;
        break;
    case 0x0b:
        s->dma[value & 3].mode = value;
        break;
    case 0x0c:
        s->flip_flop = false;
        break;
    case 0x0d:
        s->flip_flop = false;
        for (int i = 0; i < 4; ++i)
            s->dma[i].masked = true;
        break;
    case 0x0f:
        for (int i = 0; i < 4; ++i)
            s->dma[i].masked = value >> i & 1;
        break;
    }
}

void sound_write(Sound *s, unsigned port, uint8_t value, uint64_t now)
{
    if (port < 0x100) {
        dma_write(s, port, value);
        return;
    }
    if (port >= 0x388)
        port -= 0x388;
    else if ((port & 15) == 8 || (port & 15) == 9)
        port = port & 1;
    else
        port &= 15;
    switch (port) {
    case 0: case 2:
        s->opl_index[port / 2] = value;
        break;
    case 1: case 3:
        opl_write(s, (int)port / 2, value, now);
        break;
    case 4:
        s->mixer_index = value;
        break;
    case 5:
        s->mixer[s->mixer_index] = value;
        break;
    case 6:
        if (s->reset_line && !value) {
            s->output_count = 0;
            s->argument_needed = 0;
            s->dma_active = s->irq_line = s->irq_due = false;
            dsp_output(s, 0xaa);
        }
        s->reset_line = value;
        break;
    case 12:
        dsp_write(s, value, now);
        break;
    }
}

unsigned sound_read(Sound *s, unsigned port, uint64_t now)
{
    bool page;
    int number = dma_register(port, &page);
    if (port < 0x100) {
        if (port == 8)
            return 0;
        if (number < 0 || page)
            return 0xff;
        const DmaChannel *channel = &s->dma[number];
        uint32_t value = port & 1 ? channel->current : channel->current_address;
        s->flip_flop = !s->flip_flop;
        return s->flip_flop ? value & 0xff : value >> 8 & 0xff;
    }
    if (port >= 0x388)
        return port == 0x388 ? opl_status(s, now) : 0;
    switch (port & 15) {
    case 0: case 8:
        return opl_status(s, now);
    case 5:
        if (s->mixer_index == 0x82) /* Reason of the interrupt. */
            return s->irq_line;
        return s->mixer[s->mixer_index];
    case 10: {
        if (!s->output_count)
            return 0xff;
        uint8_t value = s->output[0];
        memmove(s->output, s->output + 1, (size_t)--s->output_count);
        return value;
    }
    case 12:
        return 0x7f; /* Ready for a command. */
    case 14:
        s->irq_line = false;
        return s->output_count ? 0xff : 0x7f;
    }
    return 0xff;
}

bool sound_update(Sound *s, uint64_t now)
{
    if (s->lock)
        SDL_LockMutex(s->lock);
    s->written = to_samples(now);
    DmaChannel *channel = &s->dma[1];
    double step = 1e9 / s->rate;
    /* The next byte is usually in the future, so do not subtract. */
    if (s->dma_active && !s->paused && now > s->dma_time + 200000000)
        s->dma_time = now; /* The guest was stopped. */
    while (s->dma_active && !s->paused && !channel->masked && s->dma_time <= now) {
        uint32_t address = (uint32_t)channel->page << 16 | (channel->current_address & 0xffff);
        uint8_t byte = address < s->memory_size ? s->memory[address] : 128;
        int16_t value = (int16_t)((s->is_signed ? (int8_t)byte : byte - 128) * 128);
        s->sample[s->channel] = value;
        if (!s->stereo)
            s->sample[1] = value;
        if (s->stereo && !s->channel) {
            s->channel = 1;
        } else {
            s->channel = 0;
            uint64_t first = to_samples(s->dma_time);
            s->dma_fraction += step;
            uint64_t whole = (uint64_t)s->dma_fraction;
            s->dma_fraction -= (double)whole;
            s->dma_time += whole;
            uint64_t last = to_samples(s->dma_time);
            for (uint64_t i = first; i < last; ++i)
                memcpy(s->pcm[i % RING], s->sample, sizeof s->sample);
        }

        channel->current_address = (channel->current_address + 1) & 0xffff;
        if (channel->current-- == 0) {
            if (channel->mode & 0x10) {
                channel->current_address = channel->address;
                channel->current = channel->count;
            } else {
                channel->current = 0xffff;
                channel->masked = true;
            }
        }
        if (--s->left == 0) {
            s->irq_due = true;
            s->left = s->block;
            if (!s->auto_init)
                s->dma_active = false;
            break; /* Let the guest see each block's interrupt. */
        }
    }
    if (s->lock)
        SDL_UnlockMutex(s->lock);

    bool raise = s->irq_due;
    s->irq_due = false;
    if (raise)
        s->irq_line = true;
    return raise;
}
