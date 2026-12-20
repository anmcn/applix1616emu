/* Sound: the 8-bit DAC (latch at $600081) feeds a 4052 analogue multiplexer
 * that switches it onto one of four holding capacitors (hardware manual,
 * "Analogue input / output"). Bits 5-4 of the multiplexer latch ($600181)
 * choose the output and bit 6 inhibits the switch.
 *
 * From the schematics: output 0 is the right audio channel, output 1 the
 * left, and outputs 2 and 3 are the user port analogue outputs AO0 and AO1
 * (not audible, so not mixed).
 *
 * Model: four held levels; selecting an output (or writing the DAC while one
 * is selected) sets it to the DAC value; capacitor decay is ignored. Each
 * audio channel is averaged over the output sample period and DC-blocked,
 * as 48 kHz stereo.
 *
 * Sinks: an SDL audio queue (window mode) and/or a WAV file (--wav).
 */
#include <stdio.h>
#include <string.h>

#include <SDL.h>

#include "emu.h"

#define RATE 48000
#define CHUNK 512 /* stereo frames */

enum { RIGHT = 0, LEFT = 1 }; /* multiplexer outputs 0 and 1 */

static bool active;
static u8 held[4], dac, amux;
static double level[2], acc[2], prev_x[2], prev_y[2];
static double last_t, next_edge, period;
static int16_t buf[CHUNK * 2]; /* interleaved left, right */
static int nbuf;               /* frames */
static FILE *wav;
static u32 wav_frames;
static SDL_AudioDeviceID dev;

static void wav_header(FILE *f, u32 frames)
{
    u32 bytes = frames * 4, v32;
    u16 v16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f);
    v32 = 36 + bytes; fwrite(&v32, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f);
    v32 = 16; fwrite(&v32, 4, 1, f);
    v16 = 1; fwrite(&v16, 2, 1, f);          /* PCM */
    v16 = 2; fwrite(&v16, 2, 1, f);          /* stereo */
    v32 = RATE; fwrite(&v32, 4, 1, f);
    v32 = RATE * 4; fwrite(&v32, 4, 1, f);
    v16 = 4; fwrite(&v16, 2, 1, f);
    v16 = 16; fwrite(&v16, 2, 1, f);
    fwrite("data", 1, 4, f);
    fwrite(&bytes, 4, 1, f);
}

static void flush(void)
{
    if (!nbuf) return;
    if (wav) {
        fwrite(buf, 4, (size_t)nbuf, wav);
        wav_frames += (u32)nbuf;
    }
    if (dev) {
        /* If the queue holds more than 250 ms the host is not keeping up; drop it to bound latency. */
        if (SDL_GetQueuedAudioSize(dev) > RATE / 4 * 4) SDL_ClearQueuedAudio(dev);
        SDL_QueueAudio(dev, buf, (Uint32)nbuf * 4);
    }
    nbuf = 0;
}

static int16_t filter(int ch, double x)
{
    double y = x - prev_x[ch] + 0.995 * prev_y[ch]; /* remove the DC level */
    prev_x[ch] = x;
    prev_y[ch] = y;
    double s = y / 128.0 * 0.8 * 32767.0;
    if (s > 32767) s = 32767;
    if (s < -32768) s = -32768;
    return (int16_t)s;
}

static void integrate(double t_end)
{
    while (last_t < t_end) {
        double seg = t_end < next_edge ? t_end : next_edge;
        acc[0] += level[0] * (seg - last_t);
        acc[1] += level[1] * (seg - last_t);
        last_t = seg;
        if (seg >= next_edge) {
            buf[nbuf * 2] = filter(0, acc[0] / period);     /* left */
            buf[nbuf * 2 + 1] = filter(1, acc[1] / period); /* right */
            acc[0] = acc[1] = 0;
            next_edge += period;
            if (++nbuf == CHUNK) flush();
        }
    }
}

/* Index 0 is the left channel, 1 the right, matching the interleaved output. */
static void recompute(void)
{
    level[0] = held[LEFT];
    level[1] = held[RIGHT];
}

bool audio_init(bool use_sdl, const char *wav_path)
{
    active = false;
    if (use_sdl) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) {
            SDL_AudioSpec want = { .freq = RATE, .format = AUDIO_S16SYS, .channels = 2, .samples = 1024 };
            dev = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
            if (dev) SDL_PauseAudioDevice(dev, 0);
            else fprintf(stderr, "audio: %s (no sound)\n", SDL_GetError());
        } else {
            fprintf(stderr, "audio: %s (no sound)\n", SDL_GetError());
        }
    }
    if (wav_path) {
        wav = fopen(wav_path, "wb");
        if (!wav) { perror(wav_path); return false; }
        wav_header(wav, 0);
    }
    if (!dev && !wav) return true;
    active = true;
    period = (double)CPU_HZ / RATE;
    next_edge = period;
    memset(held, 0x80, sizeof held);
    dac = 0x80;
    amux = 0;
    recompute();
    prev_x[0] = level[0];
    prev_x[1] = level[1];
    return true;
}

void audio_advance(u64 now)
{
    if (active) integrate((double)now);
}

void audio_dac(u8 v)
{
    if (!active) return;
    integrate((double)emu_now());
    dac = v;
    if (!(amux & 0x40)) held[(amux >> 4) & 3] = v;
    recompute();
}

void audio_mux(u8 v)
{
    if (!active) return;
    integrate((double)emu_now());
    amux = v;
    if (!(amux & 0x40)) held[(amux >> 4) & 3] = dac; /* the capacitor charges to the DAC output */
    recompute();
}

void audio_shutdown(void)
{
    if (active) {
        flush();
        if (wav) { wav_header(wav, wav_frames); fclose(wav); wav = NULL; }
        if (dev) { SDL_CloseAudioDevice(dev); dev = 0; }
    }
    active = false;
}
