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
#include <stdint.h>
#include <math.h>
#include <signal.h>
#include "log.h"
#include "resource.h"

#define MODULE_NAME "sio_sine"

// 全局资源用于信号处理
static struct SoundIo *global_soundio = NULL;
static struct SoundIoOutStream *global_outstream = NULL;
static struct SoundIoDevice *global_device = NULL;

static void signal_handler(int signum) {
    log_info(MODULE_NAME, "Received signal %d, performing graceful shutdown...", signum);
    want_pause = true;
    
    // 优雅关闭流
    if (global_outstream) {
        int err = soundio_outstream_pause(global_outstream, true);
        handle_error(err, MODULE_NAME, "Error pausing stream during shutdown");
        soundio_outstream_destroy_auto(global_outstream);
    }
    
    if (global_device) {
        soundio_device_unref_auto(global_device);
    }
    
    if (global_soundio) {
        soundio_destroy_auto(global_soundio);
    }
    
    exit(EXIT_SUCCESS);
}

static int usage(char *exe) {
    log_error(MODULE_NAME, "Usage: %s [options]\n"
            "Options:\n"
            "  [--backend dummy|alsa|pulseaudio|jack|coreaudio|wasapi]\n"
            "  [--device id]\n"
            "  [--raw]\n"
            "  [--name stream_name]\n"
            "  [--latency seconds]\n"
            "  [--sample-rate hz]\n"
            , exe);
    return EXIT_FAILURE;
}

static void write_sample_s16ne(char *ptr, double sample) {
    int16_t *buf = (int16_t *)ptr;
    double range = (double)INT16_MAX - (double)INT16_MIN;
    double val = sample * range / 2.0;
    *buf = val;
}

static void write_sample_s32ne(char *ptr, double sample) {
    int32_t *buf = (int32_t *)ptr;
    double range = (double)INT32_MAX - (double)INT32_MIN;
    double val = sample * range / 2.0;
    *buf = val;
}

static void write_sample_float32ne(char *ptr, double sample) {
    float *buf = (float *)ptr;
    *buf = sample;
}

static void write_sample_float64ne(char *ptr, double sample) {
    double *buf = (double *)ptr;
    *buf = sample;
}

static void (*write_sample)(char *ptr, double sample);
static const double PI = 3.14159265358979323846264338328;
static double seconds_offset = 0.0;
static volatile bool want_pause = false;
static void write_callback(struct SoundIoOutStream *outstream, int frame_count_min, int frame_count_max) {
    // 参数合法性检查
    if (!outstream) {
        log_error(MODULE_NAME, "write_callback called with NULL outstream pointer");
        return;
    }

    if (frame_count_min < 0 || frame_count_max < frame_count_min) {
        log_error(MODULE_NAME, "Invalid frame count parameters: min=%d, max=%d", frame_count_min, frame_count_max);
        return;
    }

    if (!write_sample) {
        log_error(MODULE_NAME, "write_sample function not initialized");
        return;
    }

    double float_sample_rate = outstream->sample_rate;
    if (float_sample_rate <= 0) {
        log_error(MODULE_NAME, "Invalid sample rate: %f", float_sample_rate);
        return;
    }

    double seconds_per_frame = 1.0 / float_sample_rate;
    struct SoundIoChannelArea *areas;
    int err;

    int frames_left = frame_count_max;

    for (;;) {
        int frame_count = frames_left;
        err = soundio_outstream_begin_write(outstream, &areas, &frame_count);
        if (err) {
            if (err == SoundIoErrorUnderflow) {
                log_warn(MODULE_NAME, "Stream underflow occurred");
                return;
            } else if (err == SoundIoErrorStreaming) {
                log_error(MODULE_NAME, "Unrecoverable streaming error: %s", soundio_strerror(err));
                // 触发优雅退出
                want_pause = true;
                return;
            } else {
                handle_error(err, MODULE_NAME, "Error beginning write operation");
                return;
            }
        }

        if (!frame_count)
            break;

        const struct SoundIoChannelLayout *layout = &outstream->layout;
        if (!layout || layout->channel_count <= 0) {
            log_error(MODULE_NAME, "Invalid channel layout: %p, channel_count=%d", layout, layout ? layout->channel_count : 0);
            return;
        }

        if (!areas) {
            log_error(MODULE_NAME, "Received NULL channel areas pointer");
            return;
        }

        double pitch = 440.0;
        double radians_per_second = pitch * 2.0 * PI;
        for (int frame = 0; frame < frame_count; frame += 1) {
            double sample = sin((seconds_offset + frame * seconds_per_frame) * radians_per_second);
            for (int channel = 0; channel < layout->channel_count; channel += 1) {
                if (!areas[channel].ptr) {
                    log_error(MODULE_NAME, "NULL pointer for channel %d buffer", channel);
                    continue;
                }
                write_sample(areas[channel].ptr, sample);
                areas[channel].ptr += areas[channel].step;
            }
        }
        seconds_offset = fmod(seconds_offset + seconds_per_frame * frame_count, 1.0);

        err = soundio_outstream_end_write(outstream);
        if (err) {
            if (err == SoundIoErrorUnderflow) {
                log_warn(MODULE_NAME, "Stream underflow occurred during end_write");
                return;
            } else {
                handle_error(err, MODULE_NAME, "Error ending write operation");
                return;
            }
        }

        frames_left -= frame_count;
        if (frames_left <= 0)
            break;
    }

    err = soundio_outstream_pause(outstream, want_pause);
    handle_error(err, MODULE_NAME, "Error pausing stream");
}

static void underflow_callback(struct SoundIoOutStream *outstream) {
    static int count = 0;
    count++;
    log_warn(MODULE_NAME, "Stream underflow occurred #%d", count);
    fprintf(stderr, "underflow %d\n", count);
}

static void on_backend_disconnect(struct SoundIo *soundio, int err) {
    log_fatal(MODULE_NAME, "Backend disconnected: %s", soundio_strerror(err));
}

int main(int argc, char **argv) {
    char *exe = argv[0];
    enum SoundIoBackend backend = SoundIoBackendNone;
    char *device_id = NULL;
    bool raw = false;
    char *stream_name = NULL;
    double latency = 0.0;
    int sample_rate = 0;

    // 初始化日志和资源跟踪
    log_set_level(LOG_LEVEL_INFO);
    resource_init();

    // 注册信号处理函数
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    for (int i = 1; i < argc; i += 1) {
        char *arg = argv[i];
        if (arg[0] == '-' && arg[1] == '-') {
            if (strcmp(arg, "--raw") == 0) {
                raw = true;
                log_info(MODULE_NAME, "Enabled raw device mode");
            } else {
                i += 1;
                if (i >= argc) {
                    log_error(MODULE_NAME, "Missing argument for option %s", arg);
                    return usage(exe);
                } else if (strcmp(arg, "--backend") == 0) {
                    if (strcmp(argv[i], "dummy") == 0) {
                        backend = SoundIoBackendDummy;
                    } else if (strcmp(argv[i], "alsa") == 0) {
                        backend = SoundIoBackendAlsa;
                    } else if (strcmp(argv[i], "pulseaudio") == 0) {
                        backend = SoundIoBackendPulseAudio;
                    } else if (strcmp(argv[i], "jack") == 0) {
                        backend = SoundIoBackendJack;
                    } else if (strcmp(argv[i], "coreaudio") == 0) {
                        backend = SoundIoBackendCoreAudio;
                    } else if (strcmp(argv[i], "wasapi") == 0) {
                        backend = SoundIoBackendWasapi;
                    } else {
                        log_error(MODULE_NAME, "Invalid backend: %s", argv[i]);
                        return EXIT_FAILURE;
                    }
                    log_info(MODULE_NAME, "Selected backend: %s", argv[i]);
                } else if (strcmp(arg, "--device") == 0) {
                    device_id = argv[i];
                    log_info(MODULE_NAME, "Selected device ID: %s", device_id);
                } else if (strcmp(arg, "--name") == 0) {
                    stream_name = argv[i];
                    log_info(MODULE_NAME, "Stream name: %s", stream_name);
                } else if (strcmp(arg, "--latency") == 0) {
                    latency = atof(argv[i]);
                    log_info(MODULE_NAME, "Requested latency: %f seconds", latency);
                } else if (strcmp(arg, "--sample-rate") == 0) {
                    sample_rate = atoi(argv[i]);
                    if (sample_rate <= 0) {
                        log_error(MODULE_NAME, "Invalid sample rate: %d", sample_rate);
                        return EXIT_FAILURE;
                    }
                    log_info(MODULE_NAME, "Requested sample rate: %d Hz", sample_rate);
                } else {
                    log_error(MODULE_NAME, "Unknown option: %s", arg);
                    return usage(exe);
                }
            }
        } else {
            log_error(MODULE_NAME, "Unknown argument: %s", arg);
            return usage(exe);
        }
    }

    struct SoundIo *soundio = soundio_create_auto(MODULE_NAME);
    if (!soundio) {
        log_fatal(MODULE_NAME, "Failed to create SoundIo instance: out of memory");
    }
    global_soundio = soundio;

    // 设置回调函数
    soundio->on_backend_disconnect = on_backend_disconnect;

    int err = (backend == SoundIoBackendNone) ?
        soundio_connect(soundio) : soundio_connect_backend(soundio, backend);

    handle_fatal_error(err, MODULE_NAME, "Failed to connect to audio backend");

    log_info(MODULE_NAME, "Connected to backend: %s", soundio_backend_name(soundio->current_backend));

    int flush_err = soundio_flush_events(soundio);
    handle_error(flush_err, MODULE_NAME, "Error flushing events");

    int selected_device_index = -1;
    if (device_id) {
        int device_count = soundio_output_device_count(soundio);
        log_info(MODULE_NAME, "Searching for device with ID: %s", device_id);
        for (int i = 0; i < device_count; i += 1) {
            struct SoundIoDevice *device = soundio_get_output_device_auto(soundio, i, MODULE_NAME);
            if (!device) {
                log_error(MODULE_NAME, "Failed to get output device at index %d", i);
                continue;
            }
            bool select_this_one = strcmp(device->id, device_id) == 0 && device->is_raw == raw;
            if (select_this_one) {
                selected_device_index = i;
                log_info(MODULE_NAME, "Found matching device at index %d: %s", i, device->name);
            }
            soundio_device_unref_auto(device);
            if (select_this_one) {
                break;
            }
        }
    } else {
        selected_device_index = soundio_default_output_device_index(soundio);
        log_info(MODULE_NAME, "Using default output device index: %d", selected_device_index);
    }

    if (selected_device_index < 0) {
        log_fatal(MODULE_NAME, "Output device not found");
    }

    struct SoundIoDevice *device = soundio_get_output_device_auto(soundio, selected_device_index, MODULE_NAME);
    if (!device) {
        log_fatal(MODULE_NAME, "Failed to get output device: out of memory");
    }
    global_device = device;

    log_info(MODULE_NAME, "Selected output device: %s (ID: %s)", device->name, device->id);

    if (device->probe_error) {
        log_fatal(MODULE_NAME, "Cannot probe device: %s", soundio_strerror(device->probe_error));
    }

    struct SoundIoOutStream *outstream = soundio_outstream_create_auto(device, MODULE_NAME);
    if (!outstream) {
        log_fatal(MODULE_NAME, "Failed to create output stream: out of memory");
    }
    global_outstream = outstream;

    outstream->write_callback = write_callback;
    outstream->underflow_callback = underflow_callback;
    outstream->name = stream_name;
    outstream->software_latency = latency;
    outstream->sample_rate = sample_rate;

    // 选择最佳支持的格式
    if (soundio_device_supports_format(device, SoundIoFormatFloat32NE)) {
        outstream->format = SoundIoFormatFloat32NE;
        write_sample = write_sample_float32ne;
        log_info(MODULE_NAME, "Selected format: Float32NE");
    } else if (soundio_device_supports_format(device, SoundIoFormatFloat64NE)) {
        outstream->format = SoundIoFormatFloat64NE;
        write_sample = write_sample_float64ne;
        log_info(MODULE_NAME, "Selected format: Float64NE");
    } else if (soundio_device_supports_format(device, SoundIoFormatS32NE)) {
        outstream->format = SoundIoFormatS32NE;
        write_sample = write_sample_s32ne;
        log_info(MODULE_NAME, "Selected format: S32NE");
    } else if (soundio_device_supports_format(device, SoundIoFormatS16NE)) {
        outstream->format = SoundIoFormatS16NE;
        write_sample = write_sample_s16ne;
        log_info(MODULE_NAME, "Selected format: S16NE");
    } else {
        log_fatal(MODULE_NAME, "No suitable device format available");
    }

    err = soundio_outstream_open(outstream);
    handle_fatal_error(err, MODULE_NAME, "Unable to open device stream");

    log_info(MODULE_NAME, "Stream opened successfully with software latency: %f seconds", outstream->software_latency);
    fprintf(stderr, "Software latency: %f\n", outstream->software_latency);
    fprintf(stderr,
            "'p\\n' - pause\n"
            "'u\\n' - unpause\n"
            "'P\\n' - pause from within callback\n"
            "'c\\n' - clear buffer\n"
            "'q\\n' - quit\n");

    if (outstream->layout_error) {
        log_error(MODULE_NAME, "Unable to set channel layout: %s", soundio_strerror(outstream->layout_error));
        fprintf(stderr, "unable to set channel layout: %s\n", soundio_strerror(outstream->layout_error));
    }

    err = soundio_outstream_start(outstream);
    handle_fatal_error(err, MODULE_NAME, "Unable to start device stream");

    log_info(MODULE_NAME, "Stream started successfully, playing 440Hz sine wave");

    for (;;) {
        int flush_err = soundio_flush_events(soundio);
        if (flush_err) {
            handle_error(flush_err, MODULE_NAME, "Error flushing events");
            break;
        }
        
        int c = getc(stdin);
        if (c == 'p') {
            int pause_err = soundio_outstream_pause(outstream, true);
            log_info(MODULE_NAME, "Pausing stream: %s", soundio_strerror(pause_err));
            fprintf(stderr, "pausing result: %s\n", soundio_strerror(pause_err));
        } else if (c == 'P') {
            want_pause = true;
            log_info(MODULE_NAME, "Pausing stream from within callback");
        } else if (c == 'u') {
            want_pause = false;
            int unpause_err = soundio_outstream_pause(outstream, false);
            log_info(MODULE_NAME, "Unpausing stream: %s", soundio_strerror(unpause_err));
            fprintf(stderr, "unpausing result: %s\n", soundio_strerror(unpause_err));
        } else if (c == 'c') {
            int clear_err = soundio_outstream_clear_buffer(outstream);
            log_info(MODULE_NAME, "Clearing stream buffer: %s", soundio_strerror(clear_err));
            fprintf(stderr, "clear buffer result: %s\n", soundio_strerror(clear_err));
        } else if (c == 'q') {
            log_info(MODULE_NAME, "Received quit command, shutting down...");
            break;
        } else if (c == '\r' || c == '\n') {
            // ignore
        } else {
            log_warn(MODULE_NAME, "Unrecognized command: %c", c);
            fprintf(stderr, "Unrecognized command: %c\n", c);
        }
    }

    // 优雅清理资源
    soundio_outstream_destroy_auto(outstream);
    soundio_device_unref_auto(device);
    soundio_destroy_auto(soundio);

    log_info(MODULE_NAME, "Shutdown completed successfully");
    return EXIT_SUCCESS;
}
