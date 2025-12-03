/*
 * Copyright (c) 2015 Andrew Kelley
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#include <soundio/soundio.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <errno.h>
#include <unistd.h>
#include <signal.h>

#include "log.h"
#include "resource.h"

#define MODULE_NAME "sio_record"

// 全局资源变量用于信号处理
static struct SoundIo *global_soundio = NULL;
static struct SoundIoDevice *global_device = NULL;
static struct SoundIoInStream *global_instream = NULL;

struct RecordContext {
    struct SoundIoRingBuffer *ring_buffer;
};

static void signal_handler(int signal) {
    log_info(MODULE_NAME, "Received signal %d, shutting down gracefully...", signal);
    
    if (global_instream) {
        int err = soundio_instream_pause(global_instream, true);
        if (err) {
            log_error(MODULE_NAME, "Error pausing input stream: %s", soundio_strerror(err));
        }
        soundio_instream_destroy_auto(global_instream);
        global_instream = NULL;
    }
    
    if (global_device) {
        soundio_device_unref_auto(global_device);
        global_device = NULL;
    }
    
    if (global_soundio) {
        soundio_destroy_auto(global_soundio);
        global_soundio = NULL;
    }
    
    exit(EXIT_SUCCESS);
}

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

static int min_int(int a, int b) {
    return (a < b) ? a : b;
}

static void read_callback(struct SoundIoInStream *instream, int frame_count_min, int frame_count_max) {
    // 参数合法性检查
    if (!instream) {
        log_error(MODULE_NAME, "read_callback called with NULL instream pointer");
        return;
    }

    struct RecordContext *rc = instream->userdata;
    if (!rc || !rc->ring_buffer) {
        log_error(MODULE_NAME, "read_callback called with invalid userdata or NULL ring buffer");
        return;
    }

    if (frame_count_min <= 0 || frame_count_max < frame_count_min) {
        log_error(MODULE_NAME, "read_callback called with invalid frame count range: min=%d, max=%d", frame_count_min, frame_count_max);
        return;
    }

    struct SoundIoChannelArea *areas;
    int err;

    char *write_ptr = soundio_ring_buffer_write_ptr(rc->ring_buffer);
    int free_bytes = soundio_ring_buffer_free_count(rc->ring_buffer);
    int free_count = free_bytes / instream->bytes_per_frame;

    if (free_count < frame_count_min) {
        log_error(MODULE_NAME, "Ring buffer overflow: free_count=%d < frame_count_min=%d", free_count, frame_count_min);
        handle_error("Ring buffer overflow");
        return;
    }

    int write_frames = min_int(free_count, frame_count_max);
    int frames_left = write_frames;

    for (;;) {
        int frame_count = frames_left;

        if ((err = soundio_instream_begin_read(instream, &areas, &frame_count))) {
            log_error(MODULE_NAME, "Begin read error: %s", soundio_strerror(err));
            handle_error("Begin read failed");
            return;
        }

        if (!frame_count)
            break;

        if (!areas) {
            // Due to an overflow there is a hole. Fill the ring buffer with
            // silence for the size of the hole.
            log_warn(MODULE_NAME, "Ring buffer hole detected, filling with silence for %d frames", frame_count);
            memset(write_ptr, 0, frame_count * instream->bytes_per_frame);
        } else {
            // 检查通道区域有效性
            for (int ch = 0; ch < instream->layout.channel_count; ch += 1) {
                if (!areas[ch].ptr) {
                    log_error(MODULE_NAME, "NULL pointer detected in channel area for channel %d", ch);
                    handle_error("Invalid channel area");
                    return;
                }
            }

            for (int frame = 0; frame < frame_count; frame += 1) {
                for (int ch = 0; ch < instream->layout.channel_count; ch += 1) {
                    memcpy(write_ptr, areas[ch].ptr, instream->bytes_per_sample);
                    areas[ch].ptr += areas[ch].step;
                    write_ptr += instream->bytes_per_sample;
                }
            }
        }

        if ((err = soundio_instream_end_read(instream))) {
            log_error(MODULE_NAME, "End read error: %s", soundio_strerror(err));
            handle_error("End read failed");
            return;
        }

        frames_left -= frame_count;
        if (frames_left <= 0)
            break;
    }

    int advance_bytes = write_frames * instream->bytes_per_frame;
    soundio_ring_buffer_advance_write_ptr(rc->ring_buffer, advance_bytes);
    log_debug(MODULE_NAME, "Successfully read %d frames, advanced ring buffer by %d bytes", write_frames, advance_bytes);
}

static void overflow_callback(struct SoundIoInStream *instream) {
    static int count = 0;
    log_warn(MODULE_NAME, "Input stream overflow %d", ++count);
}

static int usage(char *exe) {
    log_error(MODULE_NAME, "Usage: %s [options] outfile\n"
            "Options:\n"
            "  [--backend dummy|alsa|pulseaudio|jack|coreaudio|wasapi]\n"
            "  [--device id]\n"
            "  [--raw]\n"
            , exe);
    return EXIT_FAILURE;
}

// 后端断开连接回调
static void on_backend_disconnect(struct SoundIo *soundio) {
    log_error(MODULE_NAME, "Backend disconnected unexpectedly");
    signal_handler(SIGTERM);
}

int main(int argc, char **argv) {
    // 初始化日志系统
    log_set_level(LOG_LEVEL_DEBUG);
    log_info(MODULE_NAME, "Starting sio_record application");

    // 初始化资源跟踪
    resource_init();

    // 注册信号处理
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    char *exe = argv[0];
    enum SoundIoBackend backend = SoundIoBackendNone;
    char *device_id = NULL;
    bool is_raw = false;
    char *outfile = NULL;
    for (int i = 1; i < argc; i += 1) {
        char *arg = argv[i];
        if (arg[0] == '-' && arg[1] == '-') {
            if (strcmp(arg, "--raw") == 0) {
                is_raw = true;
                log_info(MODULE_NAME, "Raw output format enabled");
            } else if (++i >= argc) {
                log_error(MODULE_NAME, "Missing parameter for option: %s", arg);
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
                    log_error(MODULE_NAME, "Invalid backend: %s", argv[i]);
                    return usage(exe);
                }
                log_info(MODULE_NAME, "Selected backend: %s", argv[i]);
            } else if (strcmp(arg, "--device") == 0) {
                device_id = argv[i];
                log_info(MODULE_NAME, "Selected device ID: %s", device_id);
            } else {
                log_error(MODULE_NAME, "Unknown option: %s", arg);
                return usage(exe);
            }
        } else {
            if (outfile) {
                log_error(MODULE_NAME, "Multiple output files specified");
                return usage(exe);
            }
            outfile = arg;
            log_info(MODULE_NAME, "Output file: %s", outfile);
        }
    }

    if (!outfile) {
        log_error(MODULE_NAME, "Missing output file");
        return usage(exe);
    }

    struct RecordContext rc;

    struct SoundIo *soundio = soundio_create_auto();
    if (!soundio) {
        log_fatal(MODULE_NAME, "Out of memory while creating SoundIo instance");
        handle_fatal_error("Failed to create SoundIo instance");
    }

    global_soundio = soundio;
    soundio->on_backend_disconnect = on_backend_disconnect;

    int err;
    if (backend == SoundIoBackendNone) {
        log_info(MODULE_NAME, "Connecting to default audio backend");
        if ((err = soundio_connect(soundio))) {
            log_fatal(MODULE_NAME, "Connect failed: %s", soundio_strerror(err));
            handle_fatal_error("Failed to connect to audio backend");
        }
    } else {
        log_info(MODULE_NAME, "Connecting to specified audio backend");
        if ((err = soundio_connect_backend(soundio, backend))) {
            log_fatal(MODULE_NAME, "Connect failed: %s", soundio_strerror(err));
            handle_fatal_error("Failed to connect to audio backend");
        }
    }

    log_info(MODULE_NAME, "Connected to backend: %s", soundio_backend_name(soundio->current_backend));

    if ((err = soundio_flush_events(soundio))) {
        log_error(MODULE_NAME, "Failed to flush events: %s", soundio_strerror(err));
        handle_error("Event flush failed");
    }

    struct SoundIoDevice *selected_device = NULL;
    log_info(MODULE_NAME, "Searching for input device...");
    
    if (device_id) {
        for (int i = 0; i < soundio_input_device_count(soundio); i += 1) {
            struct SoundIoDevice *device = soundio_get_input_device_auto(soundio, i);
            if (device->is_raw == is_raw && strcmp(device->id, device_id) == 0) {
                selected_device = device;
                break;
            }
        }
        if (!selected_device) {
            log_fatal(MODULE_NAME, "Invalid device id: %s", device_id);
            handle_fatal_error("Failed to get specified input device");
        }
        log_info(MODULE_NAME, "Using specified input device: %s", selected_device->name);
    } else {
        int default_device_index = soundio_default_input_device_index(soundio);
        if (default_device_index < 0) {
            log_fatal(MODULE_NAME, "No input device found");
            handle_fatal_error("No input devices available");
        }
        selected_device = soundio_get_input_device_auto(soundio, default_device_index);
        if (!selected_device) {
            log_fatal(MODULE_NAME, "Cannot get default input device");
            handle_fatal_error("Failed to get default input device");
        }
        log_info(MODULE_NAME, "Using default input device: %s", selected_device->name);
    }

    global_device = selected_device;

    if (selected_device->probe_error) {
        log_fatal(MODULE_NAME, "Cannot probe device: %s", soundio_strerror(selected_device->probe_error));
        handle_fatal_error("Device probe failed");
    }

    soundio_device_sort_channel_layouts(selected_device);

    int sample_rate = 0;
    int *sample_rate_ptr;
    for (sample_rate_ptr = prioritized_sample_rates; *sample_rate_ptr; sample_rate_ptr += 1) {
        if (soundio_device_supports_sample_rate(selected_device, *sample_rate_ptr)) {
            sample_rate = *sample_rate_ptr;
            break;
        }
    }
    if (!sample_rate)
        sample_rate = selected_device->sample_rates[0].max;
    log_info(MODULE_NAME, "Selected sample rate: %d Hz", sample_rate);

    enum SoundIoFormat fmt = SoundIoFormatInvalid;
    enum SoundIoFormat *fmt_ptr;
    for (fmt_ptr = prioritized_formats; *fmt_ptr != SoundIoFormatInvalid; fmt_ptr += 1) {
        if (soundio_device_supports_format(selected_device, *fmt_ptr)) {
            fmt = *fmt_ptr;
            break;
        }
    }
    if (fmt == SoundIoFormatInvalid) {
        fmt = selected_device->formats[0];
        log_warn(MODULE_NAME, "No prioritized format supported, falling back to: %s", soundio_format_string(fmt));
    } else {
        log_info(MODULE_NAME, "Selected format: %s", soundio_format_string(fmt));
    }

    FILE *out_f = fopen(outfile, "wb");
    if (!out_f) {
        log_fatal(MODULE_NAME, "Unable to open %s: %s", outfile, strerror(errno));
        handle_fatal_error("Failed to open output file");
    }

    struct SoundIoInStream *instream = soundio_instream_create_auto(selected_device);
    if (!instream) {
        log_fatal(MODULE_NAME, "Out of memory while creating input stream");
        handle_fatal_error("Failed to create input stream");
    }
    
    global_instream = instream;
    instream->format = fmt;
    instream->sample_rate = sample_rate;
    instream->read_callback = read_callback;
    instream->overflow_callback = overflow_callback;
    instream->userdata = &rc;

    if ((err = soundio_instream_open(instream))) {
        log_fatal(MODULE_NAME, "Unable to open input stream: %s", soundio_strerror(err));
        handle_fatal_error("Failed to open input stream");
    }

    log_info(MODULE_NAME, "Stream opened successfully: %s %dHz %s interleaved",
            instream->layout.name, sample_rate, soundio_format_string(fmt));

    const int ring_buffer_duration_seconds = 30;
    int capacity = ring_buffer_duration_seconds * instream->sample_rate * instream->bytes_per_frame;
    rc.ring_buffer = soundio_ring_buffer_create(soundio, capacity);
    if (!rc.ring_buffer) {
        log_fatal(MODULE_NAME, "Out of memory while creating ring buffer");
        handle_fatal_error("Failed to create ring buffer");
    }
    log_info(MODULE_NAME, "Created ring buffer with capacity: %d bytes (%.1f seconds)", capacity, ring_buffer_duration_seconds);

    if ((err = soundio_instream_start(instream))) {
        log_fatal(MODULE_NAME, "Unable to start input device: %s", soundio_strerror(err));
        handle_fatal_error("Failed to start input stream");
    }
    log_info(MODULE_NAME, "Input stream started successfully, recording...");

    // Note: in this example, if you send SIGINT (by pressing Ctrl+C for example)
    // you will lose up to 1 second of recorded audio data. In non-example code,
    // consider a better shutdown strategy.
    for (;;) {
        if ((err = soundio_flush_events(soundio))) {
            log_error(MODULE_NAME, "Failed to flush events: %s", soundio_strerror(err));
            handle_error("Event flush failed");
            break;
        }
        sleep(1);
        int fill_bytes = soundio_ring_buffer_fill_count(rc.ring_buffer);
        if (fill_bytes > 0) {
            char *read_buf = soundio_ring_buffer_read_ptr(rc.ring_buffer);
            size_t amt = fwrite(read_buf, 1, fill_bytes, out_f);
            if ((int)amt != fill_bytes) {
                log_fatal(MODULE_NAME, "Write error: %s", strerror(errno));
                handle_fatal_error("Failed to write to output file");
            }
            soundio_ring_buffer_advance_read_ptr(rc.ring_buffer, fill_bytes);
             log_debug(MODULE_NAME, "Wrote %d bytes to output file", fill_bytes);
         }
    }

    // 清理资源
    fclose(out_f);
    soundio_ring_buffer_destroy(rc.ring_buffer);
    
    log_info(MODULE_NAME, "Shutdown completed successfully");
    return EXIT_SUCCESS;
}
