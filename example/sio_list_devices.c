/*
 * Copyright (c) 2015 Andrew Kelley
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#include <soundio/soundio.h>

#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <stdlib.h>
#include "log.h"
#include "resource.h"

#define MODULE_NAME "sio_list_devices"

// list or keep a watch on audio devices

static int usage(char *exe) {
    log_error(MODULE_NAME, "Usage: %s [options]\n"
            "Options:\n"
            "  [--watch]\n"
            "  [--backend dummy|alsa|pulseaudio|jack|coreaudio|wasapi]\n"
            "  [--short]\n", exe);
    return EXIT_FAILURE;
}

static void print_channel_layout(const struct SoundIoChannelLayout *layout) {
    if (layout->name) {
        log_info(MODULE_NAME, "%s", layout->name);
    } else {
        log_info(MODULE_NAME, "%s", soundio_get_channel_name(layout->channels[0]));
        for (int i = 1; i < layout->channel_count; i += 1) {
            log_info(MODULE_NAME, ", %s", soundio_get_channel_name(layout->channels[i]));
        }
    }
}

static bool short_output = false;

static void print_device(struct SoundIoDevice *device, bool is_default) {
    const char *default_str = is_default ? " (default)" : "";
    const char *raw_str = device->is_raw ? " (raw)" : "";
    log_info(MODULE_NAME, "%s%s%s", device->name, default_str, raw_str);
    if (short_output)
        return;
    log_info(MODULE_NAME, "  id: %s", device->id);

    if (device->probe_error) {
        log_error(MODULE_NAME, "Probe error for device '%s': %s", device->name, soundio_strerror(device->probe_error));
    } else {
        log_info(MODULE_NAME, "  channel layouts:");
        for (int i = 0; i < device->layout_count; i += 1) {
            log_info(MODULE_NAME, "    ");
            print_channel_layout(&device->layouts[i]);
        }
        if (device->current_layout.channel_count > 0) {
            log_info(MODULE_NAME, "  current layout: ");
            print_channel_layout(&device->current_layout);
        }

        log_info(MODULE_NAME, "  sample rates:");
        for (int i = 0; i < device->sample_rate_count; i += 1) {
            struct SoundIoSampleRateRange *range = &device->sample_rates[i];
            log_info(MODULE_NAME, "    %d - %d", range->min, range->max);
        }
        if (device->sample_rate_current)
            log_info(MODULE_NAME, "  current sample rate: %d", device->sample_rate_current);
        log_info(MODULE_NAME, "  formats: ");
        for (int i = 0; i < device->format_count; i += 1) {
            const char *comma = (i == device->format_count - 1) ? "" : ", ";
            log_info(MODULE_NAME, "%s%s", soundio_format_string(device->formats[i]), comma);
        }
        if (device->current_format != SoundIoFormatInvalid)
            log_info(MODULE_NAME, "  current format: %s", soundio_format_string(device->current_format));

        log_info(MODULE_NAME, "  min software latency: %0.8f sec", device->software_latency_min);
        log_info(MODULE_NAME, "  max software latency: %0.8f sec", device->software_latency_max);
        if (device->software_latency_current != 0.0)
            log_info(MODULE_NAME, "  current software latency: %0.8f sec", device->software_latency_current);
    }
}

static int list_devices(struct SoundIo *soundio) {
    int output_count = soundio_output_device_count(soundio);
    int input_count = soundio_input_device_count(soundio);

    log_info(MODULE_NAME, "Found %d input devices and %d output devices", input_count, output_count);

    int default_output = soundio_default_output_device_index(soundio);
    int default_input = soundio_default_input_device_index(soundio);

    if (output_count > 0) {
        log_info(MODULE_NAME, "Output devices:");
    }
    for (int i = 0; i < output_count; i += 1) {
        struct SoundIoDevice *device = soundio_get_output_device(soundio, i);
        print_device(device, i == default_output);
        soundio_device_unref(device);
    }

    if (input_count > 0) {
        log_info(MODULE_NAME, "Input devices:");
    }
    for (int i = 0; i < input_count; i += 1) {
        struct SoundIoDevice *device = soundio_get_input_device(soundio, i);
        print_device(device, i == default_input);
        soundio_device_unref(device);
    }

    log_info(MODULE_NAME, "Default input device index: %d, Default output device index: %d", default_input, default_output);

    fprintf(stderr, "--------Input Devices--------\n\n");
    for (int i = 0; i < input_count; i += 1) {
        struct SoundIoDevice *device = soundio_get_input_device_auto(soundio, i, MODULE_NAME);
        if (!device) {
            log_error(MODULE_NAME, "Failed to get input device at index %d", i);
            continue;
        }
        print_device(device, default_input == i);
        soundio_device_unref_auto(device);
    }
    fprintf(stderr, "\n--------Output Devices--------\n\n");
    for (int i = 0; i < output_count; i += 1) {
        struct SoundIoDevice *device = soundio_get_output_device_auto(soundio, i, MODULE_NAME);
        if (!device) {
            log_error(MODULE_NAME, "Failed to get output device at index %d", i);
            continue;
        }
        print_device(device, default_output == i);
        soundio_device_unref_auto(device);
    }

    fprintf(stderr, "\n%d devices found\n", input_count + output_count);
    return 0;
}

static void on_devices_change(struct SoundIo *soundio) {
    fprintf(stderr, "devices changed\n");
    list_devices(soundio);
}

static void on_backend_disconnect(struct SoundIo *soundio, int err) {
    log_error(MODULE_NAME, "Backend disconnected: %s", soundio_strerror(err));
    exit(EXIT_FAILURE);
}

int main(int argc, char **argv) {
    char *exe = argv[0];
    bool watch = false;
    enum SoundIoBackend backend = SoundIoBackendNone;

    // 初始化日志和资源跟踪
    log_set_level(LOG_LEVEL_INFO);
    resource_init();

    for (int i = 1; i < argc; i += 1) {
        char *arg = argv[i];
        if (strcmp("--watch", arg) == 0) {
            watch = true;
            log_info(MODULE_NAME, "Enabled device watching mode");
        } else if (strcmp("--short", arg) == 0) {
            short_output = true;
            log_info(MODULE_NAME, "Enabled short output mode");
        } else if (arg[0] == '-' && arg[1] == '-') {
            i += 1;
            if (i >= argc) {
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
                    return EXIT_FAILURE;
                }
                log_info(MODULE_NAME, "Selected backend: %s", argv[i]);
            } else {
                log_error(MODULE_NAME, "Unknown option: %s", arg);
                return usage(exe);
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

    // 设置后端断开回调
    soundio->on_backend_disconnect = on_backend_disconnect;

    int err = (backend == SoundIoBackendNone) ?
        soundio_connect(soundio) : soundio_connect_backend(soundio, backend);

    handle_fatal_error(err, MODULE_NAME, "Failed to connect to audio backend");

    log_info(MODULE_NAME, "Connected to backend: %s", soundio_backend_name(soundio->current_backend));

    if (watch) {
        soundio->on_devices_change = on_devices_change;
        log_info(MODULE_NAME, "Starting device watch loop...");
        for (;;) {
            int wait_err = soundio_wait_events(soundio);
            if (wait_err) {
                handle_error(wait_err, MODULE_NAME, "Error waiting for events");
                break;
            }
        }
    } else {
        int flush_err = soundio_flush_events(soundio);
        handle_error(flush_err, MODULE_NAME, "Error flushing events");
        
        int list_err = list_devices(soundio);
        soundio_destroy_auto(soundio);
        return list_err;
    }

    soundio_destroy_auto(soundio);
    return EXIT_SUCCESS;
}
