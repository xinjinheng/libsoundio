/*
 * Copyright (c) 2015 Andrew Kelley
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#include <soundio/soundio.h>

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <signal.h>

#include "log.h"
#include "resource.h"

#define MODULE_NAME "sio_microphone"

// 全局资源变量用于信号处理
static struct SoundIo *global_soundio = NULL;
static struct SoundIoDevice *global_device = NULL;
static struct SoundIoInStream *global_instream = NULL;
static struct SoundIoOutStream *global_outstream = NULL;

struct SoundIoRingBuffer *ring_buffer = NULL;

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
    log_vfatal(MODULE_NAME, format, ap);
    va_end(ap);
    abort();
}

static void signal_handler(int signal) {
    log_info(MODULE_NAME, "Received signal %d, shutting down gracefully...", signal);
    
    if (global_outstream) {
        int err = soundio_outstream_pause(global_outstream, true);
        if (err) {
            log_error(MODULE_NAME, "Error pausing output stream: %s", soundio_strerror(err));
        }
        soundio_outstream_destroy_auto(global_outstream);
        global_outstream = NULL;
    }
    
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
    
    if (ring_buffer) {
        soundio_ring_buffer_destroy(ring_buffer);
        ring_buffer = NULL;
    }
    
    exit(EXIT_SUCCESS);
}

// 后端断开连接回调
static void on_backend_disconnect(struct SoundIo *soundio) {
    log_error(MODULE_NAME, "Backend disconnected unexpectedly");
    signal_handler(SIGTERM);
}

static int min_int(int a, int b) {
    return (a < b) ? a : b;
}

static void read_callback(struct SoundIoInStream *instream, int frame_count_min, int frame_count_max) {
    // 参数合法性检查
    if (!instream) {
        log_error(MODULE_NAME, "read_callback called with NULL instream pointer");
        return;
    }

    if (!ring_buffer) {
        log_error(MODULE_NAME, "read_callback called with NULL ring buffer");
        return;
    }

    if (frame_count_min <= 0 || frame_count_max < frame_count_min) {
        log_error(MODULE_NAME, "read_callback called with invalid frame count range: min=%d, max=%d", frame_count_min, frame_count_max);
        return;
    }

    struct SoundIoChannelArea *areas;
    int err;
    char *write_ptr = soundio_ring_buffer_write_ptr(ring_buffer);
    int free_bytes = soundio_ring_buffer_free_count(ring_buffer);
    int free_count = free_bytes / instream->bytes_per_frame;

    if (frame_count_min > free_count) {
        log_error(MODULE_NAME, "Ring buffer overflow: frame_count_min=%d > free_count=%d", frame_count_min, free_count);
        panic("ring buffer overflow");
    }

    int write_frames = min_int(free_count, frame_count_max);
    int frames_left = write_frames;

    for (;;) {
        int frame_count = frames_left;

        if ((err = soundio_instream_begin_read(instream, &areas, &frame_count))) {
            log_error(MODULE_NAME, "Begin read error: %s", soundio_strerror(err));
            panic("begin read error: %s", soundio_strerror(err));
        }

        if (!frame_count)
            break;

        if (!areas) {
            // Due to an overflow there is a hole. Fill the ring buffer with
            // silence for the size of the hole.
            log_warn(MODULE_NAME, "Dropped %d frames due to internal overflow", frame_count);
            memset(write_ptr, 0, frame_count * instream->bytes_per_frame);
        } else {
            // 检查通道区域有效性
            for (int ch = 0; ch < instream->layout.channel_count; ch += 1) {
                if (!areas[ch].ptr) {
                    log_error(MODULE_NAME, "NULL pointer detected in channel area for channel %d", ch);
                    panic("Invalid channel area");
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
            panic("end read error: %s", soundio_strerror(err));
        }

        frames_left -= frame_count;
        if (frames_left <= 0)
            break;
    }

    int advance_bytes = write_frames * instream->bytes_per_frame;
    soundio_ring_buffer_advance_write_ptr(ring_buffer, advance_bytes);
}

static void write_callback(struct SoundIoOutStream *outstream, int frame_count_min, int frame_count_max) {
    // 参数合法性检查
    if (!outstream) {
        log_error(MODULE_NAME, "write_callback called with NULL outstream pointer");
        return;
    }

    if (!ring_buffer) {
        log_error(MODULE_NAME, "write_callback called with NULL ring buffer");
        return;
    }

    if (frame_count_min <= 0 || frame_count_max < frame_count_min) {
        log_error(MODULE_NAME, "write_callback called with invalid frame count range: min=%d, max=%d", frame_count_min, frame_count_max);
        return;
    }

    struct SoundIoChannelArea *areas;
    int frames_left;
    int frame_count;
    int err;

    char *read_ptr = soundio_ring_buffer_read_ptr(ring_buffer);
    int fill_bytes = soundio_ring_buffer_fill_count(ring_buffer);
    int fill_count = fill_bytes / outstream->bytes_per_frame;

    if (frame_count_min > fill_count) {
        // Ring buffer does not have enough data, fill with zeroes.
        log_warn(MODULE_NAME, "Ring buffer underflow: frame_count_min=%d > fill_count=%d, filling with silence", frame_count_min, fill_count);
        frames_left = frame_count_min;
        for (;;) {
            frame_count = frames_left;
            if (frame_count <= 0)
              return;
            if ((err = soundio_outstream_begin_write(outstream, &areas, &frame_count))) {
                log_error(MODULE_NAME, "Begin write error: %s", soundio_strerror(err));
                panic("begin write error: %s", soundio_strerror(err));
            }
            if (frame_count <= 0)
                return;
            
            // 检查通道区域有效性
            for (int ch = 0; ch < outstream->layout.channel_count; ch += 1) {
                if (!areas[ch].ptr) {
                    log_error(MODULE_NAME, "NULL pointer detected in channel area for channel %d", ch);
                    panic("Invalid channel area");
                }
            }

            for (int frame = 0; frame < frame_count; frame += 1) {
                for (int ch = 0; ch < outstream->layout.channel_count; ch += 1) {
                    memset(areas[ch].ptr, 0, outstream->bytes_per_sample);
                    areas[ch].ptr += areas[ch].step;
                }
            }
            if ((err = soundio_outstream_end_write(outstream))) {
                log_error(MODULE_NAME, "End write error: %s", soundio_strerror(err));
                panic("end write error: %s", soundio_strerror(err));
            }
            frames_left -= frame_count;
        }
    }

    int read_count = min_int(frame_count_max, fill_count);
    frames_left = read_count;

    log_debug(MODULE_NAME, "Writing %d frames from ring buffer", read_count);

    while (frames_left > 0) {
        int frame_count = frames_left;

        if ((err = soundio_outstream_begin_write(outstream, &areas, &frame_count))) {
            log_error(MODULE_NAME, "Begin write error: %s", soundio_strerror(err));
            panic("begin write error: %s", soundio_strerror(err));
        }

        if (frame_count <= 0)
            break;
        
        // 检查通道区域有效性
        for (int ch = 0; ch < outstream->layout.channel_count; ch += 1) {
            if (!areas[ch].ptr) {
                log_error(MODULE_NAME, "NULL pointer detected in channel area for channel %d", ch);
                panic("Invalid channel area");
            }
        }

        for (int frame = 0; frame < frame_count; frame += 1) {
            for (int ch = 0; ch < outstream->layout.channel_count; ch += 1) {
                memcpy(areas[ch].ptr, read_ptr, outstream->bytes_per_sample);
                areas[ch].ptr += areas[ch].step;
                read_ptr += outstream->bytes_per_sample;
            }
        }

        if ((err = soundio_outstream_end_write(outstream))) {
            log_error(MODULE_NAME, "End write error: %s", soundio_strerror(err));
            panic("end write error: %s", soundio_strerror(err));
        }

        frames_left -= frame_count;
    }

    soundio_ring_buffer_advance_read_ptr(ring_buffer, read_count * outstream->bytes_per_frame);
}

static void underflow_callback(struct SoundIoOutStream *outstream) {
    static int count = 0;
    log_warn(MODULE_NAME, "Underflow %d", ++count);
}

static int usage(char *exe) {
    log_error(MODULE_NAME, "Usage: %s [options]\n"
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

    double microphone_latency = 0.2; // seconds

    // 初始化日志系统
    log_set_level(LOG_LEVEL_DEBUG);

    // 初始化资源跟踪
    resource_init();

    // 注册信号处理
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    signal(SIGBREAK, signal_handler);

    log_info(MODULE_NAME, "sio_microphone starting...");

    for (int i = 1; i < argc; i += 1) {
        char *arg = argv[i];
        if (arg[0] == '-' && arg[1] == '-') {
            if (strcmp(arg, "--in-raw") == 0) {
                in_raw = true;
                log_info(MODULE_NAME, "Enabled raw input mode");
            } else if (strcmp(arg, "--out-raw") == 0) {
                out_raw = true;
                log_info(MODULE_NAME, "Enabled raw output mode");
            } else if (++i >= argc) {
                log_error(MODULE_NAME, "Missing argument for option %s", arg);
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
                    return 1;
                }
                log_info(MODULE_NAME, "Selected backend: %s", argv[i]);
            } else if (strcmp(arg, "--in-device") == 0) {
                in_device_id = argv[i];
                log_info(MODULE_NAME, "Selected input device: %s", in_device_id);
            } else if (strcmp(arg, "--out-device") == 0) {
                out_device_id = argv[i];
                log_info(MODULE_NAME, "Selected output device: %s", out_device_id);
            } else if (strcmp(arg, "--latency") == 0) {
                microphone_latency = atof(argv[i]);
                log_info(MODULE_NAME, "Set latency to %.3f seconds", microphone_latency);
            } else {
                log_error(MODULE_NAME, "Unknown option: %s", arg);
                return usage(exe);
            }
        } else {
            log_error(MODULE_NAME, "Invalid argument format: %s", arg);
            return usage(exe);
        }
    }
    global_soundio = soundio_create();
    if (!global_soundio) {
        log_fatal(MODULE_NAME, "Out of memory creating SoundIo instance");
        panic("out of memory");
    }

    global_soundio->on_backend_disconnect = on_backend_disconnect;

    int err = (backend == SoundIoBackendNone) ?
        soundio_connect(global_soundio) : soundio_connect_backend(global_soundio, backend);
    if (err) {
        log_fatal(MODULE_NAME, "Error connecting: %s", soundio_strerror(err));
        panic("error connecting: %s", soundio_strerror(err));
    }

    log_info(MODULE_NAME, "Successfully connected to backend");

    while (true) {
        int err = soundio_flush_events(global_soundio);
        if (err) {
            log_error(MODULE_NAME, "Error flushing events: %s", soundio_strerror(err));
            break;
        }
    }

    log_info(MODULE_NAME, "Searching for default output device...");
    int default_out_device_index = soundio_default_output_device_index(global_soundio);
    if (default_out_device_index < 0) {
        log_fatal(MODULE_NAME, "No output device found");
        panic("no output device found");
    }

    log_info(MODULE_NAME, "Searching for default input device...");
    int default_in_device_index = soundio_default_input_device_index(global_soundio);
    if (default_in_device_index < 0) {
        log_fatal(MODULE_NAME, "No input device found");
        panic("no input device found");
    }

    int in_device_index = default_in_device_index;
    if (in_device_id) {
        log_info(MODULE_NAME, "Looking for specified input device: %s", in_device_id);
        bool found = false;
        for (int i = 0; i < soundio_input_device_count(global_soundio); i += 1) {
            struct SoundIoDevice *device = soundio_get_input_device(global_soundio, i);
            if (device->is_raw == in_raw && strcmp(device->id, in_device_id) == 0) {
                in_device_index = i;
                found = true;
                soundio_device_unref(device);
                break;
            }
            soundio_device_unref(device);
        }
        if (!found) {
            log_fatal(MODULE_NAME, "Invalid input device id: %s", in_device_id);
            panic("invalid input device id: %s", in_device_id);
        }
    }

    int out_device_index = default_out_device_index;
    if (out_device_id) {
        log_info(MODULE_NAME, "Looking for specified output device: %s", out_device_id);
        bool found = false;
        for (int i = 0; i < soundio_output_device_count(global_soundio); i += 1) {
            struct SoundIoDevice *device = soundio_get_output_device(global_soundio, i);
            if (device->is_raw == out_raw && strcmp(device->id, out_device_id) == 0) {
                out_device_index = i;
                found = true;
                soundio_device_unref(device);
                break;
            }
            soundio_device_unref(device);
        }
        if (!found) {
            log_fatal(MODULE_NAME, "Invalid output device id: %s", out_device_id);
            panic("invalid output device id: %s", out_device_id);
        }
    }

    log_info(MODULE_NAME, "Acquiring output device...");
    global_device = soundio_get_output_device(global_soundio, out_device_index);
    if (!global_device) {
        log_fatal(MODULE_NAME, "Could not get output device: out of memory");
        panic("could not get output device: out of memory");
    }

    log_info(MODULE_NAME, "Acquiring input device...");
    struct SoundIoDevice *in_device = soundio_get_input_device(global_soundio, in_device_index);
    if (!in_device) {
        log_fatal(MODULE_NAME, "Could not get input device: out of memory");
        panic("could not get input device: out of memory");
    }

    log_info(MODULE_NAME, "Input device: %s", in_device->name);
    log_info(MODULE_NAME, "Output device: %s", global_device->name);

    soundio_device_sort_channel_layouts(global_device);
    const struct SoundIoChannelLayout *layout = soundio_best_matching_channel_layout(
            global_device->layouts, global_device->layout_count,
            in_device->layouts, in_device->layout_count);

    if (!layout) {
        log_fatal(MODULE_NAME, "Channel layouts not compatible between input and output devices");
        panic("channel layouts not compatible");
    }

    log_info(MODULE_NAME, "Selected channel layout: %s", layout->name);

    int *sample_rate;
    for (sample_rate = prioritized_sample_rates; *sample_rate; sample_rate += 1) {
        if (soundio_device_supports_sample_rate(in_device, *sample_rate) &&
            soundio_device_supports_sample_rate(global_device, *sample_rate))
        {
            break;
        }
    }
    if (!*sample_rate) {
        log_fatal(MODULE_NAME, "Incompatible sample rates between input and output devices");
        panic("incompatible sample rates");
    }

    log_info(MODULE_NAME, "Selected sample rate: %d Hz", *sample_rate);

    enum SoundIoFormat *fmt;
    for (fmt = prioritized_formats; *fmt != SoundIoFormatInvalid; fmt += 1) {
        if (soundio_device_supports_format(in_device, *fmt) &&
            soundio_device_supports_format(global_device, *fmt))
        {
            break;
        }
    }
    if (*fmt == SoundIoFormatInvalid) {
        log_fatal(MODULE_NAME, "Incompatible sample formats between input and output devices");
        panic("incompatible sample formats");
    }

    log_info(MODULE_NAME, "Selected sample format: %s", soundio_format_string(*fmt));

    global_instream = soundio_instream_create(in_device);
    if (!global_instream) {
        log_fatal(MODULE_NAME, "Out of memory creating input stream");
        panic("out of memory");
    }
    global_instream->format = *fmt;
    global_instream->sample_rate = *sample_rate;
    global_instream->layout = *layout;
    global_instream->software_latency = microphone_latency;
    global_instream->read_callback = read_callback;

    log_info(MODULE_NAME, "Created input stream with latency %.3f seconds", microphone_latency);

    if ((err = soundio_instream_open(global_instream))) {
        log_fatal(MODULE_NAME, "Failed to open input stream: %s", soundio_strerror(err));
        panic("unable to open input stream: %s", soundio_strerror(err));
    }
    log_info(MODULE_NAME, "Successfully opened input stream");

    global_outstream = soundio_outstream_create(global_device);
    if (!global_outstream) {
        log_fatal(MODULE_NAME, "Out of memory creating output stream");
        panic("out of memory");
    }
    global_outstream->format = *fmt;
    global_outstream->sample_rate = *sample_rate;
    global_outstream->layout = *layout;
    global_outstream->software_latency = microphone_latency;
    global_outstream->write_callback = write_callback;
    global_outstream->underflow_callback = underflow_callback;

    log_info(MODULE_NAME, "Created output stream with latency %.3f seconds", microphone_latency);

    if ((err = soundio_outstream_open(global_outstream))) {
        log_fatal(MODULE_NAME, "Failed to open output stream: %s", soundio_strerror(err));
        panic("unable to open output stream: %s", soundio_strerror(err));
    }
    log_info(MODULE_NAME, "Successfully opened output stream");

    int capacity = microphone_latency * 2 * global_instream->sample_rate * global_instream->bytes_per_frame;
    ring_buffer = soundio_ring_buffer_create(global_soundio, capacity);
    if (!ring_buffer) {
        log_fatal(MODULE_NAME, "Unable to create ring buffer: out of memory");
        panic("unable to create ring buffer: out of memory");
    }

    log_info(MODULE_NAME, "Created ring buffer with capacity %d bytes", capacity);
    char *buf = soundio_ring_buffer_write_ptr(ring_buffer);
    int fill_count = microphone_latency * global_outstream->sample_rate * global_outstream->bytes_per_frame;
    memset(buf, 0, fill_count);
    soundio_ring_buffer_advance_write_ptr(ring_buffer, fill_count);
    log_debug(MODULE_NAME, "Pre-filled ring buffer with %d bytes of silence", fill_count);

    if ((err = soundio_instream_start(global_instream))) {
        log_fatal(MODULE_NAME, "Unable to start input device: %s", soundio_strerror(err));
        panic("unable to start input device: %s", soundio_strerror(err));
    }
    log_info(MODULE_NAME, "Successfully started input stream");

    if ((err = soundio_outstream_start(global_outstream))) {
        log_fatal(MODULE_NAME, "Unable to start output device: %s", soundio_strerror(err));
        panic("unable to start output device: %s", soundio_strerror(err));
    }
    log_info(MODULE_NAME, "Successfully started output stream");
    log_info(MODULE_NAME, "sio_microphone is now running, press Ctrl+C to exit");

    while (true) {
        int err = soundio_wait_events(global_soundio);
        if (err) {
            log_error(MODULE_NAME, "Error waiting for events: %s", soundio_strerror(err));
            break;
        }
    }

    // 资源清理会由信号处理函数自动完成
    log_info(MODULE_NAME, "Shutdown completed successfully");
    return EXIT_SUCCESS;
}
