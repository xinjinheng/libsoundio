/*
 * Copyright (c) 2015 Andrew Kelley
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#include <soundio/soundio.h>
#include <soundio/soundio_effects.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <pthread.h>
#include <termios.h>
#include <unistd.h>

struct SoundIoRingBuffer *ring_buffer = NULL;
struct SoundIoEffectsProcessor *effects_processor = NULL;
struct SoundIoEffectsParams current_effects_params;

// Thread for handling keyboard input
pthread_t input_thread;
pthread_mutex_t params_mutex;

bool quit_flag = false;

static enum SoundIoFormat prioritized_formats[] = {
    SoundIoFormatFloat32NE,
    SoundIoFormatFloat32FE,
    SoundIoFormatS32NE,
    SoundIoFormatS32FE,
    SoundIoFormatS24NE,
    SoundIoFormatS24FE,
    SoundIoFormatS16NE,
    SoundIoFormatS16FE,
    SoundIoFormatFloat64NE,
    SoundIoFormatFloat64FE,
    SoundIoFormatU32NE,
    SoundIoFormatU32FE,
    SoundIoFormatU24NE,
    SoundIoFormatU24FE,
    SoundIoFormatU16NE,
    SoundIoFormatU16FE,
    SoundIoFormatS8,
    SoundIoFormatU8,
    SoundIoFormatInvalid,
};

static int prioritized_sample_rates[] = {
    48000,
    44100,
    96000,
    24000,
    0,
};

__attribute__ ((cold))
__attribute__ ((noreturn))
__attribute__ ((format (printf, 1, 2)))
static void panic(const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    vfprintf(stderr, format, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    abort();
}

static int min_int(int a, int b) {
    return (a < b) ? a : b;
}

// Read a float sample from channel area
static float read_sample(enum SoundIoFormat format, const struct SoundIoChannelArea *area, int frame) {
    const char *ptr = area->ptr + frame * area->step;
    
    switch (format) {
        case SoundIoFormatS8:
            return (*(int8_t *)ptr) / 128.0f;
        case SoundIoFormatU8:
            return ((*(uint8_t *)ptr) - 128) / 128.0f;
        case SoundIoFormatS16LE:
            return (*(int16_t *)ptr) / 32768.0f;
        case SoundIoFormatS16BE:
            return (soundio_swap_int16(*(int16_t *)ptr)) / 32768.0f;
        case SoundIoFormatU16LE:
            return ((*(uint16_t *)ptr) - 32768) / 32768.0f;
        case SoundIoFormatU16BE:
            return ((soundio_swap_uint16(*(uint16_t *)ptr)) - 32768) / 32768.0f;
        case SoundIoFormatS24LE:
            return (*(int32_t *)ptr) / 2147483648.0f;
        case SoundIoFormatS24BE:
            return (soundio_swap_int32(*(int32_t *)ptr)) / 2147483648.0f;
        case SoundIoFormatU24LE:
            return ((*(uint32_t *)ptr) - 2147483648) / 2147483648.0f;
        case SoundIoFormatU24BE:
            return ((soundio_swap_uint32(*(uint32_t *)ptr)) - 2147483648) / 2147483648.0f;
        case SoundIoFormatS32LE:
            return (*(int32_t *)ptr) / 2147483648.0f;
        case SoundIoFormatS32BE:
            return (soundio_swap_int32(*(int32_t *)ptr)) / 2147483648.0f;
        case SoundIoFormatU32LE:
            return ((*(uint32_t *)ptr) - 2147483648) / 2147483648.0f;
        case SoundIoFormatU32BE:
            return ((soundio_swap_uint32(*(uint32_t *)ptr)) - 2147483648) / 2147483648.0f;
        case SoundIoFormatFloat32LE:
            return *(float *)ptr;
        case SoundIoFormatFloat32BE:
            return soundio_swap_float(*(float *)ptr);
        case SoundIoFormatFloat64LE:
            return (float)(*(double *)ptr);
        case SoundIoFormatFloat64BE:
            return (float)(soundio_swap_double(*(double *)ptr));
        default:
            return 0.0f;
    }
}

// Write a float sample to channel area
static void write_sample(enum SoundIoFormat format, const struct SoundIoChannelArea *area, int frame, float sample) {
    char *ptr = area->ptr + frame * area->step;
    
    switch (format) {
        case SoundIoFormatS8:
            *(int8_t *)ptr = (int8_t)(sample * 128.0f);
            break;
        case SoundIoFormatU8:
            *(uint8_t *)ptr = (uint8_t)(sample * 128.0f + 128.0f);
            break;
        case SoundIoFormatS16LE:
            *(int16_t *)ptr = (int16_t)(sample * 32768.0f);
            break;
        case SoundIoFormatS16BE:
            *(int16_t *)ptr = soundio_swap_int16((int16_t)(sample * 32768.0f));
            break;
        case SoundIoFormatU16LE:
            *(uint16_t *)ptr = (uint16_t)(sample * 32768.0f + 32768.0f);
            break;
        case SoundIoFormatU16BE:
            *(uint16_t *)ptr = soundio_swap_uint16((uint16_t)(sample * 32768.0f + 32768.0f));
            break;
        case SoundIoFormatS24LE:
            *(int32_t *)ptr = (int32_t)(sample * 2147483648.0f);
            break;
        case SoundIoFormatS24BE:
            *(int32_t *)ptr = soundio_swap_int32((int32_t)(sample * 2147483648.0f));
            break;
        case SoundIoFormatU24LE:
            *(uint32_t *)ptr = (uint32_t)(sample * 2147483648.0f + 2147483648.0f);
            break;
        case SoundIoFormatU24BE:
            *(uint32_t *)ptr = soundio_swap_uint32((uint32_t)(sample * 2147483648.0f + 2147483648.0f));
            break;
        case SoundIoFormatS32LE:
            *(int32_t *)ptr = (int32_t)(sample * 2147483648.0f);
            break;
        case SoundIoFormatS32BE:
            *(int32_t *)ptr = soundio_swap_int32((int32_t)(sample * 2147483648.0f));
            break;
        case SoundIoFormatU32LE:
            *(uint32_t *)ptr = (uint32_t)(sample * 2147483648.0f + 2147483648.0f);
            break;
        case SoundIoFormatU32BE:
            *(uint32_t *)ptr = soundio_swap_uint32((uint32_t)(sample * 2147483648.0f + 2147483648.0f));
            break;
        case SoundIoFormatFloat32LE:
            *(float *)ptr = sample;
            break;
        case SoundIoFormatFloat32BE:
            *(float *)ptr = soundio_swap_float(sample);
            break;
        case SoundIoFormatFloat64LE:
            *(double *)ptr = sample;
            break;
        case SoundIoFormatFloat64BE:
            *(double *)ptr = soundio_swap_double(sample);
            break;
        default:
            break;
    }
}

static void read_callback(struct SoundIoInStream *instream, int frame_count_min, int frame_count_max) {
    struct SoundIoChannelArea *areas;
    int err;
    char *write_ptr = soundio_ring_buffer_write_ptr(ring_buffer);
    int free_bytes = soundio_ring_buffer_free_count(ring_buffer);
    int free_count = free_bytes / instream->bytes_per_frame;

    if (frame_count_min > free_count)
        panic("ring buffer overflow");

    int write_frames = min_int(free_count, frame_count_max);
    int frames_left = write_frames;

    for (;;) {
        int frame_count = frames_left;

        if ((err = soundio_instream_begin_read(instream, &areas, &frame_count)))
            panic("begin read error: %s", soundio_strerror(err));

        if (!frame_count)
            break;

        if (!areas) {
            // Due to an overflow there is a hole. Fill the ring buffer with
            // silence for the size of the hole.
            memset(write_ptr, 0, frame_count * instream->bytes_per_frame);
            fprintf(stderr, "Dropped %d frames due to internal overflow\n", frame_count);
        } else {
            for (int frame = 0; frame < frame_count; frame += 1) {
                for (int ch = 0; ch < instream->layout.channel_count; ch += 1) {
                    memcpy(write_ptr, areas[ch].ptr, instream->bytes_per_sample);
                    areas[ch].ptr += areas[ch].step;
                    write_ptr += instream->bytes_per_sample;
                }
            }
        }

        if ((err = soundio_instream_end_read(instream)))
            panic("end read error: %s", soundio_strerror(err));

        frames_left -= frame_count;
        if (frames_left <= 0)
            break;
    }

    int advance_bytes = write_frames * instream->bytes_per_frame;
    soundio_ring_buffer_advance_write_ptr(ring_buffer, advance_bytes);
}

static void write_callback(struct SoundIoOutStream *outstream, int frame_count_min, int frame_count_max) {
    struct SoundIoChannelArea *areas;
    int frames_left;
    int frame_count;
    int err;

    char *read_ptr = soundio_ring_buffer_read_ptr(ring_buffer);
    int fill_bytes = soundio_ring_buffer_fill_count(ring_buffer);
    int fill_count = fill_bytes / outstream->bytes_per_frame;

    if (frame_count_min > fill_count) {
        // Ring buffer does not have enough data, fill with zeroes.
        frames_left = frame_count_min;
        for (;;) {
            frame_count = frames_left;
            if (frame_count <= 0)
              return;
            if ((err = soundio_outstream_begin_write(outstream, &areas, &frame_count)))
                panic("begin write error: %s", soundio_strerror(err));
            if (frame_count <= 0)
                return;
            for (int frame = 0; frame < frame_count; frame += 1) {
                for (int ch = 0; ch < outstream->layout.channel_count; ch += 1) {
                    memset(areas[ch].ptr, 0, outstream->bytes_per_sample);
                    areas[ch].ptr += areas[ch].step;
                }
            }
            if ((err = soundio_outstream_end_write(outstream)))
                panic("end write error: %s", soundio_strerror(err));
            frames_left -= frame_count;
        }
    }

    int read_count = min_int(frame_count_max, fill_count);
    frames_left = read_count;

    // Create temporary buffer for effects processing
    struct SoundIoChannelArea in_areas[SOUNDIO_MAX_CHANNELS];
    struct SoundIoChannelArea out_areas[SOUNDIO_MAX_CHANNELS];
    float temp_buffer[SOUNDIO_MAX_CHANNELS * read_count];

    // Initialize input channel areas
    for (int ch = 0; ch < outstream->layout.channel_count; ch++) {
        in_areas[ch].ptr = (char *)&temp_buffer[ch * read_count];
        in_areas[ch].step = sizeof(float);
    }

    // Initialize output channel areas
    for (int ch = 0; ch < outstream->layout.channel_count; ch++) {
        out_areas[ch].ptr = (char *)&temp_buffer[ch * read_count];
        out_areas[ch].step = sizeof(float);
    }

    // Read data from ring buffer to temporary buffer
    for (int frame = 0; frame < read_count; frame++) {
        for (int ch = 0; ch < outstream->layout.channel_count; ch++) {
            memcpy(in_areas[ch].ptr + frame * in_areas[ch].step, read_ptr, outstream->bytes_per_sample);
            read_ptr += outstream->bytes_per_sample;
        }
    }

    // Update effects parameters
    pthread_mutex_lock(&params_mutex);
    soundio_effects_processor_set_params(effects_processor, &current_effects_params);
    pthread_mutex_unlock(&params_mutex);

    // Process audio with effects
    soundio_effects_processor_process(effects_processor, outstream->format, in_areas, read_count);

    // Write processed data to output
    read_ptr = soundio_ring_buffer_read_ptr(ring_buffer); // Reset read pointer
    while (frames_left > 0) {
        int frame_count = frames_left;

        if ((err = soundio_outstream_begin_write(outstream, &areas, &frame_count)))
            panic("begin write error: %s", soundio_strerror(err));

        if (frame_count <= 0)
            break;

        for (int frame = 0; frame < frame_count; frame += 1) {
            for (int ch = 0; ch < outstream->layout.channel_count; ch += 1) {
                memcpy(areas[ch].ptr, out_areas[ch].ptr + frame * out_areas[ch].step, outstream->bytes_per_sample);
                areas[ch].ptr += areas[ch].step;
            }
        }

        if ((err = soundio_outstream_end_write(outstream)))
            panic("end write error: %s", soundio_strerror(err));

        frames_left -= frame_count;
    }

    soundio_ring_buffer_advance_read_ptr(ring_buffer, read_count * outstream->bytes_per_frame);
}

static void underflow_callback(struct SoundIoOutStream *outstream) {
    static int count = 0;
    fprintf(stderr, "underflow %d\n", ++count);
}

// Print help information
static void print_help() {
    printf("\nAudio Effect Processor\n");
    printf("======================\n");
    printf("Controls:\n");
    printf("  q            - Quit\n");
    printf("  s            - Save parameters to file\n");
    printf("  l            - Load parameters from file\n");
    printf("  v +/-        - Increase/decrease volume (0-200%%)\n");
    printf("  b +/-        - Increase/decrease bass (-12 to +12 dB)\n");
    printf("  m +/-        - Increase/decrease midrange (-12 to +12 dB)\n");
    printf("  t +/-        - Increase/decrease treble (-12 to +12 dB)\n");
    printf("  r +/-        - Increase/decrease reverb depth (0-100%%)\n");
    printf("  d +/-        - Increase/decrease reverb decay time (0.1-5.0s)\n");
    printf("  ?            - Show this help\n");
    printf("\n");
}

// Print current parameters
static void print_parameters() {
    printf("\rCurrent Parameters:\n");
    printf("Volume: %.0f%%  Bass: %.1fdB  Mid: %.1fdB  Treble: %.1fdB  Reverb Depth: %.0f%%  Reverb Decay: %.1fs  ",
           current_effects_params.volume * 100.0f,
           current_effects_params.eq_gain[SoundIoEffectsEqBandLow],
           current_effects_params.eq_gain[SoundIoEffectsEqBandMid],
           current_effects_params.eq_gain[SoundIoEffectsEqBandHigh],
           current_effects_params.reverb_depth * 100.0f,
           current_effects_params.reverb_decay_time);
    fflush(stdout);
}

// Keyboard input handling thread
static void *input_handler(void *arg) {
    struct termios oldt, newt;
    tcgetattr(STDIN_FILENO, &oldt);
    newt = oldt;
    newt.c_lflag &= ~(ICANON | ECHO);
    tcsetattr(STDIN_FILENO, TCSANOW, &newt);

    print_help();
    print_parameters();

    while (!quit_flag) {
        char c = getchar();

        pthread_mutex_lock(&params_mutex);

        switch (c) {
            case 'q':
                quit_flag = true;
                break;
            case 's':
                soundio_effects_processor_save_params(effects_processor, "effects_params.cfg");
                printf("\nParameters saved to effects_params.cfg\n");
                print_parameters();
                break;
            case 'l':
                soundio_effects_processor_load_params(effects_processor, "effects_params.cfg");
                soundio_effects_processor_get_params(effects_processor, &current_effects_params);
                printf("\nParameters loaded from effects_params.cfg\n");
                print_parameters();
                break;
            case 'v':
                c = getchar();
                if (c == '+') current_effects_params.volume += 0.1f;
                else if (c == '-') current_effects_params.volume -= 0.1f;
                current_effects_params.volume = soundio_float_clamp(0.0f, current_effects_params.volume, 2.0f);
                print_parameters();
                break;
            case 'b':
                c = getchar();
                if (c == '+') current_effects_params.eq_gain[SoundIoEffectsEqBandLow] += 1.0f;
                else if (c == '-') current_effects_params.eq_gain[SoundIoEffectsEqBandLow] -= 1.0f;
                current_effects_params.eq_gain[SoundIoEffectsEqBandLow] = soundio_float_clamp(-12.0f, current_effects_params.eq_gain[SoundIoEffectsEqBandLow], 12.0f);
                print_parameters();
                break;
            case 'm':
                c = getchar();
                if (c == '+') current_effects_params.eq_gain[SoundIoEffectsEqBandMid] += 1.0f;
                else if (c == '-') current_effects_params.eq_gain[SoundIoEffectsEqBandMid] -= 1.0f;
                current_effects_params.eq_gain[SoundIoEffectsEqBandMid] = soundio_float_clamp(-12.0f, current_effects_params.eq_gain[SoundIoEffectsEqBandMid], 12.0f);
                print_parameters();
                break;
            case 't':
                c = getchar();
                if (c == '+') current_effects_params.eq_gain[SoundIoEffectsEqBandHigh] += 1.0f;
                else if (c == '-') current_effects_params.eq_gain[SoundIoEffectsEqBandHigh] -= 1.0f;
                current_effects_params.eq_gain[SoundIoEffectsEqBandHigh] = soundio_float_clamp(-12.0f, current_effects_params.eq_gain[SoundIoEffectsEqBandHigh], 12.0f);
                print_parameters();
                break;
            case 'r':
                c = getchar();
                if (c == '+') current_effects_params.reverb_depth += 0.1f;
                else if (c == '-') current_effects_params.reverb_depth -= 0.1f;
                current_effects_params.reverb_depth = soundio_float_clamp(0.0f, current_effects_params.reverb_depth, 1.0f);
                print_parameters();
                break;
            case 'd':
                c = getchar();
                if (c == '+') current_effects_params.reverb_decay_time += 0.1f;
                else if (c == '-') current_effects_params.reverb_decay_time -= 0.1f;
                current_effects_params.reverb_decay_time = soundio_float_clamp(0.1f, current_effects_params.reverb_decay_time, 5.0f);
                print_parameters();
                break;
            case '?':
                print_help();
                print_parameters();
                break;
        }

        pthread_mutex_unlock(&params_mutex);
    }

    // Restore terminal settings
    tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
    return NULL;
}

static int usage(char *exe) {
    fprintf(stderr, "Usage: %s [options]\n"
            "Options:\n"
            "  [--backend dummy|alsa|pulseaudio|jack|coreaudio|wasapi]\n"
            "  [--in-device id]\n"
            "  [--in-raw]\n"
            "  [--out-device id]\n"
            "  [--out-raw]\n"
            "  [--latency seconds]\n"
            , exe);
    return 1;
}

int main(int argc, char **argv) {
    char *exe = argv[0];
    enum SoundIoBackend backend = SoundIoBackendNone;
    char *in_device_id = NULL;
    char *out_device_id = NULL;
    bool in_raw = false;
    bool out_raw = false;

    double latency = 0.2; // seconds

    for (int i = 1; i < argc; i += 1) {
        char *arg = argv[i];
        if (arg[0] == '-' && arg[1] == '-') {
            if (strcmp(arg, "--in-raw") == 0) {
                in_raw = true;
            } else if (strcmp(arg, "--out-raw") == 0) {
                out_raw = true;
            } else if (++i >= argc) {
                return usage(exe);
            } else if (strcmp(arg, "--backend") == 0) {
                if (strcmp("dummy", argv[i]) == 0) {
                    backend = SoundIoBackendDummy;
                } else if (strcmp("alsa", argv[i]) == 0) {
                    backend = SoundIoBackendAlsa;
                } else if (strcmp("pulseaudio", argv[i]) == 0) {
                    backend = SoundIoBackendPulseAudio;
                } else if (strcmp("jack", argv[i]) == 0) {
                    backend = SoundIoBackendJack;
                } else if (strcmp("coreaudio", argv[i]) == 0) {
                    backend = SoundIoBackendCoreAudio;
                } else if (strcmp("wasapi", argv[i]) == 0) {
                    backend = SoundIoBackendWasapi;
                } else {
                    fprintf(stderr, "Invalid backend: %s\n", argv[i]);
                    return 1;
                }
            } else if (strcmp(arg, "--in-device") == 0) {
                in_device_id = argv[i];
            } else if (strcmp(arg, "--out-device") == 0) {
                out_device_id = argv[i];
            } else if (strcmp(arg, "--latency") == 0) {
                latency = atof(argv[i]);
            } else {
                return usage(exe);
            }
        } else {
            return usage(exe);
        }
    }

    // Initialize mutex for thread-safe parameter access
    if (pthread_mutex_init(&params_mutex, NULL) != 0) {
        panic("Failed to initialize mutex");
    }

    // Initialize current effects parameters
    current_effects_params = soundio_effects_default_params;

    struct SoundIo *soundio = soundio_create();
    if (!soundio)
        panic("out of memory");

    int err = (backend == SoundIoBackendNone) ?
        soundio_connect(soundio) : soundio_connect_backend(soundio, backend);
    if (err)
        panic("error connecting: %s", soundio_strerror(err));

    soundio_flush_events(soundio);

    int default_out_device_index = soundio_default_output_device_index(soundio);
    if (default_out_device_index < 0)
        panic("no output device found");

    int default_in_device_index = soundio_default_input_device_index(soundio);
    if (default_in_device_index < 0)
        panic("no input device found");

    int in_device_index = default_in_device_index;
    if (in_device_id) {
        bool found = false;
        for (int i = 0; i < soundio_input_device_count(soundio); i += 1) {
            struct SoundIoDevice *device = soundio_get_input_device(soundio, i);
            if (device->is_raw == in_raw && strcmp(device->id, in_device_id) == 0) {
                in_device_index = i;
                found = true;
                soundio_device_unref(device);
                break;
            }
            soundio_device_unref(device);
        }
        if (!found)
            panic("invalid input device id: %s", in_device_id);
    }

    int out_device_index = default_out_device_index;
    if (out_device_id) {
        bool found = false;
        for (int i = 0; i < soundio_output_device_count(soundio); i += 1) {
            struct SoundIoDevice *device = soundio_get_output_device(soundio, i);
            if (device->is_raw == out_raw && strcmp(device->id, out_device_id) == 0) {
                out_device_index = i;
                found = true;
                soundio_device_unref(device);
                break;
            }
            soundio_device_unref(device);
        }
        if (!found)
            panic("invalid output device id: %s", out_device_id);
    }

    struct SoundIoDevice *out_device = soundio_get_output_device(soundio, out_device_index);
    if (!out_device)
        panic("could not get output device: out of memory");

    struct SoundIoDevice *in_device = soundio_get_input_device(soundio, in_device_index);
    if (!in_device)
        panic("could not get input device: out of memory");

    // Find common format
    enum SoundIoFormat format = SoundIoFormatInvalid;
    for (int i = 0; prioritized_formats[i] != SoundIoFormatInvalid; i++) {
        if (soundio_device_supports_format(out_device, prioritized_formats[i]) &&
            soundio_device_supports_format(in_device, prioritized_formats[i])) {
            format = prioritized_formats[i];
            break;
        }
    }

    if (format == SoundIoFormatInvalid)
        panic("no common audio format found");

    // Find common sample rate
    int sample_rate = 0;
    for (int i = 0; prioritized_sample_rates[i] != 0; i++) {
        if (soundio_device_supports_sample_rate(out_device, prioritized_sample_rates[i]) &&
            soundio_device_supports_sample_rate(in_device, prioritized_sample_rates[i])) {
            sample_rate = prioritized_sample_rates[i];
            break;
        }
    }

    if (sample_rate == 0)
        panic("no common sample rate found");

    // Find common channel layout
    const struct SoundIoChannelLayout *layout = NULL;
    for (int i = 0; i < out_device->layout_count; i++) {
        const struct SoundIoChannelLayout *available_layout = &out_device->layouts[i];
        if (soundio_device_supports_layout(in_device, available_layout)) {
            layout = available_layout;
            break;
        }
    }

    if (!layout)
        panic("no common channel layout found");

    // Create effects processor
    effects_processor = soundio_effects_processor_create(sample_rate, layout->channel_count);
    if (!effects_processor)
        panic("could not create effects processor: out of memory");

    // Create ring buffer
    int ring_buffer_capacity_frames = (int)(latency * sample_rate * 2);
    ring_buffer = soundio_ring_buffer_create(soundio, ring_buffer_capacity_frames * soundio_get_bytes_per_frame(format, layout->channel_count));
    if (!ring_buffer)
        panic("could not create ring buffer: out of memory");

    // Create and configure input stream
    struct SoundIoInStream *instream = soundio_instream_create(in_device);
    if (!instream)
        panic("could not create input stream: out of memory");

    instream->format = format;
    instream->layout = *layout;
    instream->sample_rate = sample_rate;
    instream->read_callback = read_callback;
    instream->software_latency = latency;

    if ((err = soundio_instream_open(instream)))
        panic("could not open input stream: %s", soundio_strerror(err));

    // Create and configure output stream
    struct SoundIoOutStream *outstream = soundio_outstream_create(out_device);
    if (!outstream)
        panic("could not create output stream: out of memory");

    outstream->format = format;
    outstream->layout = *layout;
    outstream->sample_rate = sample_rate;
    outstream->write_callback = write_callback;
    outstream->underflow_callback = underflow_callback;
    outstream->software_latency = latency;

    if ((err = soundio_outstream_open(outstream)))
        panic("could not open output stream: %s", soundio_strerror(err));

    // Start input thread for keyboard control
    if (pthread_create(&input_thread, NULL, input_handler, NULL) != 0) {
        panic("Failed to create input thread");
    }

    // Start audio streams
    if ((err = soundio_outstream_start(outstream)))
        panic("could not start output stream: %s", soundio_strerror(err));

    if ((err = soundio_instream_start(instream)))
        panic("could not start input stream: %s", soundio_strerror(err));

    // Wait for quit signal
    while (!quit_flag) {
        soundio_wait_events(soundio);
    }

    // Cleanup
    soundio_instream_destroy(instream);
    soundio_outstream_destroy(outstream);
    soundio_effects_processor_destroy(effects_processor);
    soundio_ring_buffer_destroy(ring_buffer);
    soundio_device_unref(in_device);
    soundio_device_unref(out_device);
    soundio_destroy(soundio);
    pthread_mutex_destroy(&params_mutex);
    pthread_join(input_thread, NULL);

    printf("\nExiting...\n");
    return 0;
}
