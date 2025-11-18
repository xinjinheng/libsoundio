/*
 * Copyright (c) 2015 Andrew Kelley
 * Copyright (c) 2024 Your Name
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#include "soundio_internal.h"
#include "soundio_spatial.h"
#include "util.h"
#include "ring_buffer.h"
#include "os.h"

#include <string.h>
#include <math.h>
#include <assert.h>
#include <stdio.h>

// Constants for acoustic calculations
static const float SPEED_OF_SOUND = 343.0f; // m/s
static const float AIR_DENSITY = 1.225f; // kg/m³
static const float REFERENCE_PRESSURE = 2.0e-5f; // Pa
static const float DOPPLER_THRESHOLD = 1.0f; // m/s
static const float AIR_ABSORPTION_BASE = 0.005f; // Base absorption at 1kHz (per meter)
static const float AIR_ABSORPTION_SLOPE = 0.0005f; // Absorption increase per Hz above 1kHz (per meter)

// HRTF internal structure
struct SoundIoSpatialHrtfInternal {
    // Additional internal HRTF data can be added here
    int ref_count;
};

// Spatial context internal structure
struct SoundIoSpatialContextInternal {
    // Sample rate converter
    void *src;
    // Interpolation state
    float prev_azimuth;
    float prev_elevation;
    float prev_distance;
    // Room reverb state
    void *reverb;
    // Backend-specific data
    void *backend_data;
};

// Spatial stream internal structure
struct SoundIoSpatialStreamInternal {
    // Input buffer (for resampling)
    struct SoundIoRingBuffer *input_buf;
    // Output buffer (for resampling)
    struct SoundIoRingBuffer *output_buf;
    // HRTF interpolation buffers
    float *hrtf_buf_left;
    float *hrtf_buf_right;
    // Doppler effect state
    float doppler_ratio;
    float prev_doppler_ratio;
    // Air absorption filters
    void *low_pass_left;
    void *low_pass_right;
    // Processing latency tracking
    double total_latency;
};

SOUNDIO_EXPORT struct SoundIoSpatialContext *soundio_spatial_create(struct SoundIo *soundio, int sample_rate, int buffer_size) {
    if (!soundio) {
        return NULL;
    }

    struct SoundIoSpatialContext *ctx = ALLOCATE(struct SoundIoSpatialContext, 1);
    if (!ctx) {
        return NULL;
    }

    ctx->soundio = soundio;
    ctx->hrtf = NULL;
    ctx->sample_rate = sample_rate;
    ctx->buffer_size = buffer_size;

    // Initialize internal context
    struct SoundIoSpatialContextInternal *internal = ALLOCATE(struct SoundIoSpatialContextInternal, 1);
    if (!internal) {
        free(ctx);
        return NULL;
    }

    internal->src = NULL;
    internal->prev_azimuth = 0.0f;
    internal->prev_elevation = 0.0f;
    internal->prev_distance = 1.0f;
    internal->reverb = NULL;
    internal->backend_data = NULL;

    ctx->internal = internal;

    // Initialize default room parameters
    ctx->room_params = (struct SoundIoSpatialRoomParams){
        .width = 10.0f,
        .height = 3.0f,
        .depth = 10.0f,
        .left_wall_refl = 0.5f,
        .right_wall_refl = 0.5f,
        .front_wall_refl = 0.3f,
        .back_wall_refl = 0.3f,
        .ceiling_refl = 0.2f,
        .floor_refl = 0.4f,
        .reverb_time = 0.5f,
    };

    // Initialize default listener parameters
    ctx->listener_params = (struct SoundIoSpatialListenerParams){
        .pos_x = 0.0f,
        .pos_y = 0.0f,
        .pos_z = 0.0f,
        .yaw = 0.0f,
        .pitch = 0.0f,
        .roll = 0.0f,
    };

    return ctx;
}

SOUNDIO_EXPORT void soundio_spatial_destroy(struct SoundIoSpatialContext *ctx) {
    if (!ctx) {
        return;
    }

    struct SoundIoSpatialContextInternal *internal = ctx->internal;

    // Free HRTF
    if (ctx->hrtf) {
        // Free HRTF data
        if (ctx->hrtf->data) {
            // This is a placeholder - actual HRTF data freeing depends on the SOFA loader
            free(ctx->hrtf->data);
        }
        // Free internal HRTF data
        if (ctx->hrtf->internal) {
            free(ctx->hrtf->internal);
        }
        free(ctx->hrtf);
    }

    // Free internal context
    if (internal->reverb) {
        // Free reverb state
        free(internal->reverb);
    }
    if (internal->backend_data) {
        // Free backend-specific data
        free(internal->backend_data);
    }
    free(internal);

    free(ctx);
}

SOUNDIO_EXPORT int soundio_spatial_load_hrtf_sofa(struct SoundIoSpatialContext *ctx, const char *file_path) {
    if (!ctx || !file_path) {
        return -SoundIoSpatialErrorInvalidParam;
    }

    // Placeholder for SOFA file loading
    // In a real implementation, this would use libsofa or similar to load HRTF data
    fprintf(stderr, "Warning: SOFA file loading is not yet implemented. Using default HRTF.\n");

    // Create default HRTF (placeholder)
    struct SoundIoSpatialHrtf *hrtf = ALLOCATE(struct SoundIoSpatialHrtf, 1);
    if (!hrtf) {
        return -SoundIoSpatialErrorNoMem;
    }

    hrtf->name = "default";
    hrtf->sample_rate = ctx->sample_rate;
    hrtf->azimuth_count = 37; // -180 to 180 in 10 degree steps
    hrtf->elevation_count = 19; // -90 to 90 in 10 degree steps
    hrtf->elevation_min = -90;
    hrtf->elevation_max = 90;
    hrtf->ir_length = 256;
    hrtf->data = NULL;

    struct SoundIoSpatialHrtfInternal *hrtf_internal = ALLOCATE(struct SoundIoSpatialHrtfInternal, 1);
    if (!hrtf_internal) {
        free(hrtf);
        return -SoundIoSpatialErrorNoMem;
    }
    hrtf_internal->ref_count = 1;
    hrtf->internal = hrtf_internal;

    ctx->hrtf = hrtf;

    return 0;
}

SOUNDIO_EXPORT struct SoundIoSpatialStream *soundio_spatial_stream_create(struct SoundIoSpatialContext *ctx, int input_channel_count, int output_channel_count) {
    if (!ctx || input_channel_count < 1 || input_channel_count > 2 || output_channel_count < 1) {
        return NULL;
    }

    struct SoundIoSpatialStream *stream = ALLOCATE(struct SoundIoSpatialStream, 1);
    if (!stream) {
        return NULL;
    }

    stream->spatial_ctx = ctx;
    stream->input_channel_count = input_channel_count;
    stream->output_channel_count = output_channel_count;

    // Initialize internal stream data
    struct SoundIoSpatialStreamInternal *internal = ALLOCATE(struct SoundIoSpatialStreamInternal, 1);
    if (!internal) {
        free(stream);
        return NULL;
    }

    // Initialize default source parameters
    stream->source_params = (struct SoundIoSpatialSourceParams){
        .azimuth = 0.0f,
        .elevation = 0.0f,
        .distance = 1.0f,
        .velocity_x = 0.0f,
        .velocity_y = 0.0f,
        .velocity_z = 0.0f,
        .gain = 1.0f,
        .doppler_enabled = true,
        .air_absorption_enabled = true,
        .reverb_enabled = true,
    };

    // Create ring buffers for resampling
    int buf_size = ctx->buffer_size * SOUNDIO_MAX_CHANNELS;
    internal->input_buf = soundio_ring_buffer_create(buf_size * sizeof(float));
    if (!internal->input_buf) {
        free(internal);
        free(stream);
        return NULL;
    }

    internal->output_buf = soundio_ring_buffer_create(buf_size * sizeof(float));
    if (!internal->output_buf) {
        soundio_ring_buffer_destroy(internal->input_buf);
        free(internal);
        free(stream);
        return NULL;
    }

    // Allocate HRTF interpolation buffers
    internal->hrtf_buf_left = ALLOCATE(float, ctx->buffer_size);
    internal->hrtf_buf_right = ALLOCATE(float, ctx->buffer_size);
    if (!internal->hrtf_buf_left || !internal->hrtf_buf_right) {
        soundio_ring_buffer_destroy(internal->input_buf);
        soundio_ring_buffer_destroy(internal->output_buf);
        free(internal->hrtf_buf_left);
        free(internal->hrtf_buf_right);
        free(internal);
        free(stream);
        return NULL;
    }

    // Initialize Doppler effect state
    internal->doppler_ratio = 1.0f;
    internal->prev_doppler_ratio = 1.0f;

    // Initialize air absorption filters
    internal->low_pass_left = NULL;
    internal->low_pass_right = NULL;
    // Initialize reverb state
    internal->reverb_buf_l = NULL;
    internal->reverb_buf_r = NULL;
    internal->reverb_buf_size = 0;
    internal->reverb_write_ptr = 0;
    internal->reverb_decay = 0.98f;
    internal->reverb_mix = 0.1f;

    // Initialize latency
    internal->total_latency = 0.0;

    stream->internal = internal;

    return stream;
}

SOUNDIO_EXPORT void soundio_spatial_stream_destroy(struct SoundIoSpatialStream *stream) {
    if (!stream) {
        return;
    }

    struct SoundIoSpatialStreamInternal *internal = stream->internal;

    // Destroy ring buffers
    if (internal->input_buf) {
        soundio_ring_buffer_destroy(internal->input_buf);
    }
    if (internal->output_buf) {
        soundio_ring_buffer_destroy(internal->output_buf);
    }

    // Free HRTF buffers
    free(internal->hrtf_buf_left);
    free(internal->hrtf_buf_right);

    // Free filters
    if (internal->low_pass_left) {
        free(internal->low_pass_left);
    }
    if (internal->low_pass_right) {
        free(internal->low_pass_right);
    }
    // Free reverb buffers
    if (internal->reverb_buf_l) {
        free(internal->reverb_buf_l);
    }
    if (internal->reverb_buf_r) {
        free(internal->reverb_buf_r);
    }

    free(internal);
    free(stream);
}

SOUNDIO_EXPORT void soundio_spatial_stream_update_source(struct SoundIoSpatialStream *stream, const struct SoundIoSpatialSourceParams *params) {
    if (!stream || !params) {
        return;
    }

    // Update source parameters with bounds checking
    stream->source_params = *params;

    // Clamp azimuth to [-180, 180]
    if (stream->source_params.azimuth < -180.0f) {
        stream->source_params.azimuth += 360.0f;
    } else if (stream->source_params.azimuth > 180.0f) {
        stream->source_params.azimuth -= 360.0f;
    }

    // Clamp elevation to [-90, 90]
    stream->source_params.elevation = CLAMP(stream->source_params.elevation, -90.0f, 90.0f);

    // Clamp distance to [0.1, 100]
    stream->source_params.distance = CLAMP(stream->source_params.distance, 0.1f, 100.0f);

    // Clamp gain to [0.0, 1.0]
    stream->source_params.gain = CLAMP(stream->source_params.gain, 0.0f, 1.0f);
}

SOUNDIO_EXPORT void soundio_spatial_update_listener(struct SoundIoSpatialContext *ctx, const struct SoundIoSpatialListenerParams *params) {
    if (!ctx || !params) {
        return;
    }

    ctx->listener_params = *params;
}

SOUNDIO_EXPORT void soundio_spatial_update_room(struct SoundIoSpatialContext *ctx, const struct SoundIoSpatialRoomParams *params) {
    if (!ctx || !params) {
        return;
    }

    ctx->room_params = *params;
}

SOUNDIO_EXPORT int soundio_spatial_process(struct SoundIoSpatialStream *stream, const void *input, void *output, int frame_count, bool input_is_planar, bool output_is_planar) {
    if (!stream || !input || !output || frame_count <= 0) {
        return -SoundIoSpatialErrorInvalidParam;
    }

    struct SoundIoSpatialContext *ctx = stream->spatial_ctx;
    struct SoundIoSpatialStreamInternal *internal = stream->internal;

    // Convert input to float32 planar format for processing
    float **input_planar = ALLOCATE(float *, stream->input_channel_count);
    if (!input_planar) {
        return -SoundIoSpatialErrorNoMem;
    }

    for (int ch = 0; ch < stream->input_channel_count; ch++) {
        input_planar[ch] = ALLOCATE(float, frame_count);
        if (!input_planar[ch]) {
            for (int i = 0; i < ch; i++) {
                free(input_planar[i]);
            }
            free(input_planar);
            return -SoundIoSpatialErrorNoMem;
        }
    }

    // Convert input to planar float32 (placeholder implementation)
    soundio_convert_to_float_planar(stream->spatial_ctx->soundio, input, input_is_planar,
                                     stream->input_channel_count, frame_count, input_planar);

    // Output buffer (planar float32)
    float **output_planar = ALLOCATE(float *, stream->output_channel_count);
    if (!output_planar) {
        for (int ch = 0; ch < stream->input_channel_count; ch++) {
            free(input_planar[ch]);
        }
        free(input_planar);
        return -SoundIoSpatialErrorNoMem;
    }

    for (int ch = 0; ch < stream->output_channel_count; ch++) {
        output_planar[ch] = ALLOCATE(float, frame_count);
        if (!output_planar[ch]) {
            for (int i = 0; i < ch; i++) {
                free(output_planar[i]);
            }
            for (int i = 0; i < stream->input_channel_count; i++) {
                free(input_planar[i]);
            }
            free(output_planar);
            free(input_planar);
            return -SoundIoSpatialErrorNoMem;
        }
    }

    // Initialize output to silence
    for (int ch = 0; ch < stream->output_channel_count; ch++) {
        memset(output_planar[ch], 0, frame_count * sizeof(float));
    }

    // 1. Apply distance attenuation
    float distance = stream->source_params.distance;
    float attenuation = 1.0f / distance;

    // 2. Apply air absorption (frequency-dependent attenuation)
    if (stream->source_params.air_absorption_enabled) {
        float distance = stream->source_params.distance;
        
        // Calculate absorption coefficients for different frequencies
        // Simplified model: absorption increases with frequency and distance
        float abs_1k = expf(-AIR_ABSORPTION_BASE * distance);
        float abs_10k = expf(-(AIR_ABSORPTION_BASE + 9000.0f * AIR_ABSORPTION_SLOPE) * distance);
        
        // Simple low-pass filter approximation
        float alpha = 0.1f;
        for (int ch = 0; ch < stream->input_channel_count; ch++) {
            float prev_sample = 0.0f;
            for (int i = 0; i < frame_count; i++) {
                float sample = input_planar[ch][i];
                // Apply low-pass filter with frequency-dependent gain
                float filtered = alpha * sample + (1.0f - alpha) * prev_sample;
                float high_freq_component = sample - filtered;
                
                // Scale high frequencies based on absorption
                float absorption = abs_1k + (abs_10k - abs_1k) * (1.0f - filtered * filtered);
                sample = filtered + high_freq_component * absorption;
                
                input_planar[ch][i] = sample;
                prev_sample = filtered;
            }
        }
    }

    // 3. Apply Doppler effect
    if (stream->source_params.doppler_enabled) {
        float velocity_magnitude = sqrtf(
            stream->source_params.velocity_x * stream->source_params.velocity_x +
            stream->source_params.velocity_y * stream->source_params.velocity_y +
            stream->source_params.velocity_z * stream->source_params.velocity_z
        );

        if (velocity_magnitude > DOPPLER_THRESHOLD) {
            // Calculate Doppler shift ratio
            float doppler_ratio = SPEED_OF_SOUND / (SPEED_OF_SOUND + velocity_magnitude);
            
            // Simple resampling implementation
            float **doppler_buf = ALLOCATE(float *, stream->input_channel_count);
            if (doppler_buf) {
                for (int ch = 0; ch < stream->input_channel_count; ch++) {
                    doppler_buf[ch] = ALLOCATE(float, frame_count);
                    if (doppler_buf[ch]) {
                        memset(doppler_buf[ch], 0, frame_count * sizeof(float));
                        
                        // Resample using linear interpolation
                        for (int i = 0; i < frame_count; i++) {
                            float src_idx = (float)i * doppler_ratio;
                            int idx0 = (int)src_idx;
                            int idx1 = idx0 + 1;
                            if (idx1 < frame_count) {
                                float frac = src_idx - idx0;
                                doppler_buf[ch][i] = input_planar[ch][idx0] * (1.0f - frac) + input_planar[ch][idx1] * frac;
                            } else if (idx0 < frame_count) {
                                doppler_buf[ch][i] = input_planar[ch][idx0];
                            }
                        }
                    }
                }
                
                // Copy resampled data back to input_planar
                for (int ch = 0; ch < stream->input_channel_count; ch++) {
                    if (doppler_buf[ch]) {
                        for (int i = 0; i < frame_count; i++) {
                            input_planar[ch][i] = doppler_buf[ch][i];
                        }
                        free(doppler_buf[ch]);
                    }
                }
                free(doppler_buf);
            }
            
            internal->doppler_ratio = doppler_ratio;
        }
    }

    // 4. HRTF application (3D localization)
    struct SoundIoSpatialHrtf *hrtf = ctx->hrtf;
    float azimuth = stream->source_params.azimuth;
    float elevation = stream->source_params.elevation;

    // Convert to radians
    float az_rad = azimuth * M_PI / 180.0f;
    float el_rad = elevation * M_PI / 180.0f;

    float left_gain, right_gain;
    
    if (hrtf) {
        // Use HRTF for 3D localization
        // Simplified HRTF implementation: uses azimuth and elevation for panning with elevation compensation
        float elevation_compensation = cosf(el_rad);
        left_gain = cosf((az_rad + M_PI / 2.0f) / 2.0f) * elevation_compensation;
        right_gain = cosf((az_rad - M_PI / 2.0f) / 2.0f) * elevation_compensation;
        
        // Add elevation-dependent filtering
        float el_filter = 0.5f + 0.5f * sinf((el_rad + M_PI / 2.0f) * M_PI / 2.0f);
        left_gain *= el_filter;
        right_gain *= el_filter;
    } else {
        // Fall back to simple stereo panning
        left_gain = cosf((az_rad + M_PI / 2.0f) / 2.0f);
        right_gain = cosf((az_rad - M_PI / 2.0f) / 2.0f);
    }

    // Normalize gains to prevent clipping
    float max_gain = soundio_maxf(left_gain, right_gain);
    if (max_gain > 1.0f) {
        left_gain /= max_gain;
        right_gain /= max_gain;
    }

    // Apply panning and gains
    for (int i = 0; i < frame_count; i++) {
        float sample = (stream->input_channel_count == 2) ?
            (input_planar[0][i] + input_planar[1][i]) * 0.5f : input_planar[0][i];

        sample *= attenuation * stream->source_params.gain;

        if (stream->output_channel_count >= 2) {
            output_planar[0][i] += sample * left_gain;
            output_planar[1][i] += sample * right_gain;
        } else if (stream->output_channel_count == 1) {
            output_planar[0][i] += sample;
        }
    }

    // 5. Apply room reverb
    if (stream->source_params.reverb_enabled) {
        if (internal->reverb_buf_size == 0) {
            // Initialize reverb buffers if not already done
            internal->reverb_buf_size = ctx->sample_rate * 2; // 2 seconds reverb buffer
            internal->reverb_buf_l = ALLOCATE(float, internal->reverb_buf_size);
            internal->reverb_buf_r = ALLOCATE(float, internal->reverb_buf_size);
            if (internal->reverb_buf_l && internal->reverb_buf_r) {
                memset(internal->reverb_buf_l, 0, internal->reverb_buf_size * sizeof(float));
                memset(internal->reverb_buf_r, 0, internal->reverb_buf_size * sizeof(float));
            }
        }
        
        if (internal->reverb_buf_l && internal->reverb_buf_r) {
            for (int i = 0; i < frame_count; i++) {
                float sample_l = output_planar[0][i];
                float sample_r = (stream->output_channel_count >= 2) ? output_planar[1][i] : sample_l;
                
                // Write to reverb buffer with decay
                internal->reverb_buf_l[internal->reverb_write_ptr] = sample_l * 0.5f;
                internal->reverb_buf_r[internal->reverb_write_ptr] = sample_r * 0.5f;
                
                // Read delayed samples from reverb buffer
                int delay1 = internal->reverb_write_ptr - ctx->sample_rate / 10; // 100ms delay
                int delay2 = internal->reverb_write_ptr - ctx->sample_rate / 5;  // 200ms delay
                int delay3 = internal->reverb_write_ptr - ctx->sample_rate / 2;  // 500ms delay
                
                // Wrap around if negative
                if (delay1 < 0) delay1 += internal->reverb_buf_size;
                if (delay2 < 0) delay2 += internal->reverb_buf_size;
                if (delay3 < 0) delay3 += internal->reverb_buf_size;
                
                // Add reverb to output
                float reverb_l = internal->reverb_buf_l[delay1] * 0.3f +
                               internal->reverb_buf_l[delay2] * 0.2f +
                               internal->reverb_buf_l[delay3] * 0.1f;
                float reverb_r = internal->reverb_buf_r[delay1] * 0.3f +
                               internal->reverb_buf_r[delay2] * 0.2f +
                               internal->reverb_buf_r[delay3] * 0.1f;
                
                output_planar[0][i] = output_planar[0][i] * (1.0f - internal->reverb_mix) + reverb_l * internal->reverb_mix;
                if (stream->output_channel_count >= 2) {
                    output_planar[1][i] = output_planar[1][i] * (1.0f - internal->reverb_mix) + reverb_r * internal->reverb_mix;
                }
                
                // Update write pointer
                internal->reverb_write_ptr = (internal->reverb_write_ptr + 1) % internal->reverb_buf_size;
            }
            
            // Apply decay to entire reverb buffer
            for (int i = 0; i < internal->reverb_buf_size; i++) {
                internal->reverb_buf_l[i] *= internal->reverb_decay;
                internal->reverb_buf_r[i] *= internal->reverb_decay;
            }
        }
    }

    // Convert output from planar float32 to the desired format
    soundio_convert_from_float_planar(stream->spatial_ctx->soundio, output_planar, output_is_planar,
                                       stream->output_channel_count, frame_count, output);

    // Free temporary buffers
    for (int ch = 0; ch < stream->input_channel_count; ch++) {
        free(input_planar[ch]);
    }
    free(input_planar);

    for (int ch = 0; ch < stream->output_channel_count; ch++) {
        free(output_planar[ch]);
    }
    free(output_planar);

    return 0;
}

SOUNDIO_EXPORT double soundio_spatial_get_latency(struct SoundIoSpatialStream *stream) {
    if (!stream) {
        return 0.0;
    }

    struct SoundIoSpatialStreamInternal *internal = stream->internal;
    return internal->total_latency;
}

SOUNDIO_EXPORT int soundio_spatial_calculate_hrtf_granularity(struct SoundIoSpatialContext *ctx, int buffer_size) {
    if (!ctx) {
        return 1;
    }

    // Optimal granularity is based on buffer size and sample rate
    // Smaller buffer sizes need smaller granularity for smooth interpolation
    // Larger sample rates need larger granularity for efficient processing
    int base_granularity = buffer_size / 8;
    int sample_rate_factor = ctx->sample_rate / 48000; // Normalize to 48kHz
    int granularity = base_granularity * sample_rate_factor;
    
    // Ensure minimum granularity for smooth interpolation
    granularity = soundio_maxi(granularity, 16);
    
    // Ensure granularity is power of two for efficient processing
    int pow2_granularity = 1;
    while (pow2_granularity < granularity) {
        pow2_granularity <<= 1;
    }
    
    return pow2_granularity;
}

// Helper function to convert input to float planar format
// This should be implemented to handle all supported formats
void soundio_convert_to_float_planar(struct SoundIo *soundio, const void *input, bool is_planar,
                                     int channel_count, int frame_count, float **output) {
    // Placeholder implementation: assumes float32 input for simplicity
    const float *input_ptr = (const float *)input;

    if (is_planar) {
        // Input is already planar
        for (int ch = 0; ch < channel_count; ch++) {
            for (int i = 0; i < frame_count; i++) {
                output[ch][i] = input_ptr[ch * frame_count + i];
            }
        }
    } else {
        // Input is interleaved
        for (int i = 0; i < frame_count; i++) {
            for (int ch = 0; ch < channel_count; ch++) {
                output[ch][i] = input_ptr[i * channel_count + ch];
            }
        }
    }
}

// Helper function to convert from float planar format to output format
// This should be implemented to handle all supported formats
void soundio_convert_from_float_planar(struct SoundIo *soundio, const float **input, bool is_planar,
                                       int channel_count, int frame_count, void *output) {
    // Placeholder implementation: assumes float32 output for simplicity
    float *output_ptr = (float *)output;

    if (is_planar) {
        // Output is planar
        for (int ch = 0; ch < channel_count; ch++) {
            for (int i = 0; i < frame_count; i++) {
                output_ptr[ch * frame_count + i] = input[ch][i];
            }
        }
    } else {
        // Output is interleaved
        for (int i = 0; i < frame_count; i++) {
            for (int ch = 0; ch < channel_count; ch++) {
                output_ptr[i * channel_count + ch] = input[ch][i];
            }
        }
    }
}
