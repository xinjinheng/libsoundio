/*
 * Copyright (c) 2015 Andrew Kelley
 * Copyright (c) 2024 Your Name
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#include <soundio/soundio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static struct SoundIo *soundio = NULL;
static struct SoundIoDevice *device = NULL;
static struct SoundIoOutStream *outstream = NULL;
static struct SoundIoSpatialContext *spatial_ctx = NULL;
static struct SoundIoSpatialStream *spatial_stream = NULL;

static float seconds_offset = 0.0f;
static double stream_latency = 0.0;
static int sample_rate = 48000;
static int buffer_size = 1024;

// Source position that moves in a circle around the listener
static void update_source_position(void) {
    if (!spatial_stream) {
        return;
    }

    // Move source in a circle around listener
    float time = (float)seconds_offset;
    float radius = 2.0f;
    float azimuth = sinf(time * 0.5f) * 180.0f; // -180 to 180 degrees
    float elevation = sinf(time * 0.8f) * 45.0f; // -45 to 45 degrees
    float distance = radius;

    struct SoundIoSpatialSourceParams params = spatial_stream->source_params;
    params.azimuth = azimuth;
    params.elevation = elevation;
    params.distance = distance;
    params.velocity_x = cosf(time * 0.5f) * 1.5f; // Moving at 1.5 m/s

    soundio_spatial_stream_update_source(spatial_stream, &params);
}

static void write_callback(struct SoundIoOutStream *outstream, int frame_count_min, int frame_count_max) {
    struct SoundIoChannelArea *areas;
    int err;
    int frames_left = frame_count_max;

    while (frames_left > 0) {
        int frame_count = frames_left;

        if ((err = soundio_outstream_begin_write(outstream, &areas, &frame_count))) {
            fprintf(stderr, "unable to begin write: %s", soundio_strerror(err));
            exit(1);
        }

        if (frame_count == 0) {
            break;
        }

        // Generate mono sine wave input
        float *input_buffer = ALLOCATE(float, frame_count);
        if (!input_buffer) {
            fprintf(stderr, "out of memory");
            exit(1);
        }

        for (int i = 0; i < frame_count; i++) {
            input_buffer[i] = 0.3f * sinf(440.0f * (seconds_offset + i / (float)sample_rate) * 2.0f * M_PI);
        }

        // Update source position
        update_source_position();

        // Process through spatialization
        float *output_buffer = ALLOCATE(float, frame_count * outstream->layout.channel_count);
        if (!output_buffer) {
            free(input_buffer);
            fprintf(stderr, "out of memory");
            exit(1);
        }

        if (soundio_spatial_process(spatial_stream, input_buffer, output_buffer, frame_count, false, false) != 0) {
            free(input_buffer);
            free(output_buffer);
            fprintf(stderr, "spatial processing failed");
            exit(1);
        }

        // Convert to output format and write to outstream
        for (int frame = 0; frame < frame_count; frame++) {
            for (int ch = 0; ch < outstream->layout.channel_count; ch++) {
                float sample = output_buffer[frame * outstream->layout.channel_count + ch];
                // Convert to appropriate format
                switch (outstream->format) {
                    case SoundIoFormatFloat32LE:
                        ((float *)areas[ch].ptr)[frame] = sample;
                        break;
                    case SoundIoFormatFloat32BE:
                        // Endian conversion not implemented
                        ((float *)areas[ch].ptr)[frame] = sample;
                        break;
                    case SoundIoFormatS16LE:
                        ((int16_t *)areas[ch].ptr)[frame] = (int16_t)(sample * 32767.0f);
                        break;
                    case SoundIoFormatS16BE:
                        // Endian conversion not implemented
                        ((int16_t *)areas[ch].ptr)[frame] = (int16_t)(sample * 32767.0f);
                        break;
                    default:
                        // Unsupported format
                        break;
                }
            }
        }

        free(input_buffer);
        free(output_buffer);

        seconds_offset += frame_count / (float)sample_rate;

        if ((err = soundio_outstream_end_write(outstream))) {
            fprintf(stderr, "unable to end write: %s", soundio_strerror(err));
            exit(1);
        }

        frames_left -= frame_count;
    }
}

static void underflow_callback(struct SoundIoOutStream *outstream) {
    static int count = 0;
    if (count++ < 5) {
        fprintf(stderr, "underflow occurred");
    }
}

int main(int argc, char **argv) {
    int err;

    // Initialize libsoundio
    soundio = soundio_create();
    if (!soundio) {
        fprintf(stderr, "out of memory");
        return 1;
    }

    if ((err = soundio_connect(soundio))) {
        fprintf(stderr, "error connecting: %s", soundio_strerror(err));
        goto error;
    }

    soundio_flush_events(soundio);

    // Get default output device
    int default_output_device_index = soundio_default_output_device_index(soundio);
    if (default_output_device_index < 0) {
        fprintf(stderr, "no output device found");
        goto error;
    }

    device = soundio_get_output_device(soundio, default_output_device_index);
    if (!device) {
        fprintf(stderr, "out of memory");
        goto error;
    }

    fprintf(stdout, "Output device: %s\n", device->name);

    // Create spatial context
    spatial_ctx = soundio_spatial_create(soundio, sample_rate, buffer_size);
    if (!spatial_ctx) {
        fprintf(stderr, "failed to create spatial context");
        goto error;
    }

    // Load default HRTF
    if (soundio_spatial_load_hrtf_sofa(spatial_ctx, NULL) != 0) {
        fprintf(stderr, "warning: failed to load HRTF, using default");
    }

    // Create output stream
    outstream = soundio_outstream_create(device);
    outstream->format = SoundIoFormatFloat32NE;
    outstream->sample_rate = sample_rate;
    outstream->layout = soundio_channel_layout_get_builtin(SoundIoChannelLayoutIdStereo);
    outstream->software_latency = 0.05f;
    outstream->write_callback = write_callback;
    outstream->underflow_callback = underflow_callback;

    if ((err = soundio_outstream_open(outstream))) {
        fprintf(stderr, "unable to open output stream: %s", soundio_strerror(err));
        goto error;
    }

    // Create spatial stream
    spatial_stream = soundio_spatial_stream_create(spatial_ctx, 1, outstream->layout.channel_count);
    if (!spatial_stream) {
        fprintf(stderr, "failed to create spatial stream");
        goto error;
    }

    // Start the stream
    if ((err = soundio_outstream_start(outstream))) {
        fprintf(stderr, "unable to start output stream: %s", soundio_strerror(err));
        goto error;
    }

    fprintf(stdout, "Playing spatialized sine wave...\n");
    fprintf(stdout, "Press Ctrl+C to exit\n");

    // Wait for events
    while (1) {
        soundio_wait_events(soundio);
    }

    // Cleanup
    soundio_outstream_destroy(outstream);
    soundio_spatial_stream_destroy(spatial_stream);
    soundio_spatial_destroy(spatial_ctx);
    soundio_device_unref(device);
    soundio_destroy(soundio);
    return 0;

error:
    if (outstream) {
        soundio_outstream_destroy(outstream);
    }
    if (spatial_stream) {
        soundio_spatial_stream_destroy(spatial_stream);
    }
    if (spatial_ctx) {
        soundio_spatial_destroy(spatial_ctx);
    }
    if (device) {
        soundio_device_unref(device);
    }
    if (soundio) {
        soundio_destroy(soundio);
    }
    return 1;
}
