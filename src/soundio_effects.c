/*
 * Copyright (c) 2015 Andrew Kelley
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#include "soundio_effects.h"
#include "soundio/soundio.h"
#include "util.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>

// Smooth parameter transition time in seconds
#define PARAM_TRANSITION_TIME 0.1f

// IIR filter structure
struct IirFilter {
    float b0, b1, b2;   // Numerator coefficients
    float a1, a2;       // Denominator coefficients
    float x1, x2;       // Previous input samples
    float y1, y2;       // Previous output samples
};

// Reverb delay line structure
struct DelayLine {
    float *buffer;      // Delay line buffer
    int capacity;       // Buffer capacity (in samples)
    int write_pos;      // Current write position
};

// Reverb effect structure using FDN (Feedback Delay Network)
struct ReverbFdn {
    struct DelayLine delays[4];    // Delay lines for FDN
    float feedback;                // Feedback gain
    float wet;                     // Wet signal level
    float dry;                     // Dry signal level
};

// Audio effects processor structure
struct SoundIoEffectsProcessor {
    int sample_rate;               // Sample rate of the audio stream
    int channel_count;             // Number of audio channels
    
    struct SoundIoEffectsParams current_params;  // Current effect parameters
    struct SoundIoEffectsParams target_params;   // Target effect parameters
    float param_transition_step;   // Step size for smooth parameter transitions
    
    struct IirFilter eq[SOUNDIO_EFFECTS_EQ_BANDS][SOUNDIO_EFFECTS_MAX_CHANNELS];  // EQ filters per band per channel
    struct ReverbFdn reverb[SOUNDIO_EFFECTS_MAX_CHANNELS];                        // Reverb per channel
};

// Convert dB gain to linear gain
static float db_to_linear(float db) {
    return powf(10.0f, db / 20.0f);
}

// Create a delay line
static struct DelayLine *delay_line_create(int sample_rate, float delay_time) {
    struct DelayLine *dl = malloc(sizeof(struct DelayLine));
    if (!dl)
        return NULL;
    
    int capacity = (int)(sample_rate * delay_time) + 1;
    dl->buffer = calloc(capacity, sizeof(float));
    if (!dl->buffer) {
        free(dl);
        return NULL;
    }
    
    dl->capacity = capacity;
    dl->write_pos = 0;
    return dl;
}

// Destroy a delay line
static void delay_line_destroy(struct DelayLine *dl) {
    if (dl) {
        free(dl->buffer);
        free(dl);
    }
}

// Process a sample through a delay line
static float delay_line_process(struct DelayLine *dl, float sample, float feedback) {
    // Read the delayed sample
    int read_pos = (dl->write_pos + dl->capacity - 1) % dl->capacity;
    float delayed_sample = dl->buffer[read_pos];
    
    // Write the new sample (input + feedback)
    dl->buffer[dl->write_pos] = sample + delayed_sample * feedback;
    dl->write_pos = (dl->write_pos + 1) % dl->capacity;
    
    return delayed_sample;
}

// Initialize an IIR filter
static void iir_filter_init(struct IirFilter *filter, float b0, float b1, float b2, float a1, float a2) {
    filter->b0 = b0;
    filter->b1 = b1;
    filter->b2 = b2;
    filter->a1 = a1;
    filter->a2 = a2;
    filter->x1 = filter->x2 = 0.0f;
    filter->y1 = filter->y2 = 0.0f;
}

// Process a sample through an IIR filter
static float iir_filter_process(struct IirFilter *filter, float sample) {
    float y = filter->b0 * sample + filter->b1 * filter->x1 + filter->b2 * filter->x2 - filter->a1 * filter->y1 - filter->a2 * filter->y2;
    
    // Update history
    filter->x2 = filter->x1;
    filter->x1 = sample;
    filter->y2 = filter->y1;
    filter->y1 = y;
    
    return y;
}

// Design a biquad filter for a specific frequency band
static void design_biquad_filter(struct IirFilter *filter, int sample_rate, enum SoundIoEffectsEqBand band, float gain_db) {
    float f0, Q;
    float A = db_to_linear(gain_db);
    float w0 = 2.0f * (float)M_PI * (float)f0 / (float)sample_rate;
    float alpha = sinf(w0) / (2.0f * Q);
    
    switch (band) {
        case SoundIoEffectsEqBandLow:
            f0 = 250.0f;
            Q = 1.414f;
            break;
        case SoundIoEffectsEqBandMid:
            f0 = 1000.0f;
            Q = 1.414f;
            break;
        case SoundIoEffectsEqBandHigh:
            f0 = 4000.0f;
            Q = 1.414f;
            break;
        default:
            f0 = 1000.0f;
            Q = 1.414f;
            break;
    }
    
    // Recalculate w0 and alpha with correct f0
    w0 = 2.0f * (float)M_PI * (float)f0 / (float)sample_rate;
    alpha = sinf(w0) / (2.0f * Q);
    
    float cos_w0 = cosf(w0);
    
    // Peaking EQ filter coefficients
    float b0 = 1.0f + alpha * A;
    float b1 = -2.0f * cos_w0;
    float b2 = 1.0f - alpha * A;
    float a0 = 1.0f + alpha / A;
    float a1 = -2.0f * cos_w0;
    float a2 = 1.0f - alpha / A;
    
    // Normalize coefficients
    filter->b0 = b0 / a0;
    filter->b1 = b1 / a0;
    filter->b2 = b2 / a0;
    filter->a1 = a1 / a0;
    filter->a2 = a2 / a0;
}

// Initialize the reverb FDN
static void reverb_fdn_init(struct ReverbFdn *reverb, int sample_rate, float decay_time) {
    // Create delay lines with different delay times for better diffusion
    float delay_times[4] = {0.0297f, 0.0371f, 0.0411f, 0.0437f};
    
    for (int i = 0; i < 4; i++) {
        reverb->delays[i] = *delay_line_create(sample_rate, delay_times[i]);
    }
    
    // Calculate feedback based on decay time
    reverb->feedback = powf(0.001f, 1.0f / (decay_time * sample_rate));
    
    // Wet/dry mix is controlled by the depth parameter
    reverb->wet = 0.0f;
    reverb->dry = 1.0f;
}

// Destroy the reverb FDN
static void reverb_fdn_destroy(struct ReverbFdn *reverb) {
    for (int i = 0; i < 4; i++) {
        delay_line_destroy(&reverb->delays[i]);
    }
}

// Process a sample through the reverb FDN
static float reverb_fdn_process(struct ReverbFdn *reverb, float sample) {
    float wet_signal = 0.0f;
    float input = sample;
    
    // Process through each delay line with cross-feedback
    for (int i = 0; i < 4; i++) {
        float delayed = delay_line_process(&reverb->delays[i], input, reverb->feedback);
        wet_signal += delayed;
        input = delayed;
    }
    
    // Apply wet/dry mix
    return reverb->dry * sample + reverb->wet * (wet_signal / 4.0f);
}

// Update reverb parameters
static void reverb_fdn_update(struct ReverbFdn *reverb, int sample_rate, float decay_time, float depth) {
    // Update feedback based on decay time
    reverb->feedback = powf(0.001f, 1.0f / (decay_time * sample_rate));
    
    // Update wet/dry mix
    reverb->wet = depth;
    reverb->dry = 1.0f - depth;
}

SOUNDIO_EXPORT struct SoundIoEffectsProcessor *soundio_effects_processor_create(int sample_rate, int channel_count) {
    if (channel_count < 1 || channel_count > SOUNDIO_EFFECTS_MAX_CHANNELS)
        return NULL;
    
    struct SoundIoEffectsProcessor *processor = malloc(sizeof(struct SoundIoEffectsProcessor));
    if (!processor)
        return NULL;
    
    processor->sample_rate = sample_rate;
    processor->channel_count = channel_count;
    
    // Initialize parameters
    processor->current_params = soundio_effects_default_params;
    processor->target_params = soundio_effects_default_params;
    processor->param_transition_step = 1.0f / (PARAM_TRANSITION_TIME * sample_rate);
    
    // Initialize EQ filters
    for (int ch = 0; ch < channel_count; ch++) {
        for (int band = 0; band < SOUNDIO_EFFECTS_EQ_BANDS; band++) {
            design_biquad_filter(&processor->eq[band][ch], sample_rate, (enum SoundIoEffectsEqBand)band, 0.0f);
        }
    }
    
    // Initialize reverb
    for (int ch = 0; ch < channel_count; ch++) {
        reverb_fdn_init(&processor->reverb[ch], sample_rate, 1.0f);
    }
    
    return processor;
}

SOUNDIO_EXPORT void soundio_effects_processor_destroy(struct SoundIoEffectsProcessor *processor) {
    if (processor) {
        // Destroy reverb
        for (int ch = 0; ch < processor->channel_count; ch++) {
            reverb_fdn_destroy(&processor->reverb[ch]);
        }
        
        free(processor);
    }
}

SOUNDIO_EXPORT void soundio_effects_processor_set_params(struct SoundIoEffectsProcessor *processor, const struct SoundIoEffectsParams *params) {
    if (!processor || !params)
        return;
    
    // Set target parameters
    processor->target_params = *params;
    
    // Clamp parameters to valid ranges
    processor->target_params.volume = soundio_float_clamp(0.0f, processor->target_params.volume, 2.0f);
    
    for (int band = 0; band < SOUNDIO_EFFECTS_EQ_BANDS; band++) {
        processor->target_params.eq_gain[band] = soundio_float_clamp(-12.0f, processor->target_params.eq_gain[band], 12.0f);
    }
    
    processor->target_params.reverb_depth = soundio_float_clamp(0.0f, processor->target_params.reverb_depth, 1.0f);
    processor->target_params.reverb_decay_time = soundio_float_clamp(0.1f, processor->target_params.reverb_decay_time, 5.0f);
}

SOUNDIO_EXPORT void soundio_effects_processor_get_params(struct SoundIoEffectsProcessor *processor, struct SoundIoEffectsParams *params) {
    if (!processor || !params)
        return;
    
    *params = processor->current_params;
}

// Process a single float sample through all effects
static float process_sample(struct SoundIoEffectsProcessor *processor, int channel, float sample) {
    // Apply EQ
    for (int band = 0; band < SOUNDIO_EFFECTS_EQ_BANDS; band++) {
        sample = iir_filter_process(&processor->eq[band][channel], sample);
    }
    
    // Apply reverb
    sample = reverb_fdn_process(&processor->reverb[channel], sample);
    
    // Apply volume
    sample *= processor->current_params.volume;
    
    // Clamp to prevent clipping
    return soundio_float_clamp(-1.0f, sample, 1.0f);
}

// Read a sample from channel area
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

// Write a sample to channel area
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

SOUNDIO_EXPORT void soundio_effects_processor_process(struct SoundIoEffectsProcessor *processor, enum SoundIoFormat format, const struct SoundIoChannelArea *areas, int frame_count) {
    if (!processor || !areas || frame_count <= 0)
        return;
    
    // Process each frame
    for (int frame = 0; frame < frame_count; frame++) {
        // Smoothly transition parameters
        float step = processor->param_transition_step;
        
        if (fabsf(processor->target_params.volume - processor->current_params.volume) > step) {
            processor->current_params.volume += step * (processor->target_params.volume > processor->current_params.volume ? 1.0f : -1.0f);
        } else {
            processor->current_params.volume = processor->target_params.volume;
        }
        
        for (int band = 0; band < SOUNDIO_EFFECTS_EQ_BANDS; band++) {
            if (fabsf(processor->target_params.eq_gain[band] - processor->current_params.eq_gain[band]) > step) {
                processor->current_params.eq_gain[band] += step * (processor->target_params.eq_gain[band] > processor->current_params.eq_gain[band] ? 1.0f : -1.0f);
            } else {
                processor->current_params.eq_gain[band] = processor->target_params.eq_gain[band];
            }
            
            // Update EQ filter coefficients
            for (int ch = 0; ch < processor->channel_count; ch++) {
                design_biquad_filter(&processor->eq[band][ch], processor->sample_rate, (enum SoundIoEffectsEqBand)band, processor->current_params.eq_gain[band]);
            }
        }
        
        if (fabsf(processor->target_params.reverb_depth - processor->current_params.reverb_depth) > step) {
            processor->current_params.reverb_depth += step * (processor->target_params.reverb_depth > processor->current_params.reverb_depth ? 1.0f : -1.0f);
        } else {
            processor->current_params.reverb_depth = processor->target_params.reverb_depth;
        }
        
        if (fabsf(processor->target_params.reverb_decay_time - processor->current_params.reverb_decay_time) > step) {
            processor->current_params.reverb_decay_time += step * (processor->target_params.reverb_decay_time > processor->current_params.reverb_decay_time ? 1.0f : -1.0f);
        } else {
            processor->current_params.reverb_decay_time = processor->target_params.reverb_decay_time;
        }
        
        // Update reverb parameters
        for (int ch = 0; ch < processor->channel_count; ch++) {
            reverb_fdn_update(&processor->reverb[ch], processor->sample_rate, processor->current_params.reverb_decay_time, processor->current_params.reverb_depth);
        }
        
        // Process each channel
        for (int ch = 0; ch < processor->channel_count; ch++) {
            float sample = read_sample(format, &areas[ch], frame);
            sample = process_sample(processor, ch, sample);
            write_sample(format, &areas[ch], frame, sample);
        }
    }
}

SOUNDIO_EXPORT void soundio_effects_processor_process_inout(struct SoundIoEffectsProcessor *processor, enum SoundIoFormat format, const struct SoundIoChannelArea *in_areas, const struct SoundIoChannelArea *out_areas, int frame_count) {
    if (!processor || !in_areas || !out_areas || frame_count <= 0)
        return;
    
    // Process each frame
    for (int frame = 0; frame < frame_count; frame++) {
        // Smoothly transition parameters
        float step = processor->param_transition_step;
        
        if (fabsf(processor->target_params.volume - processor->current_params.volume) > step) {
            processor->current_params.volume += step * (processor->target_params.volume > processor->current_params.volume ? 1.0f : -1.0f);
        } else {
            processor->current_params.volume = processor->target_params.volume;
        }
        
        for (int band = 0; band < SOUNDIO_EFFECTS_EQ_BANDS; band++) {
            if (fabsf(processor->target_params.eq_gain[band] - processor->current_params.eq_gain[band]) > step) {
                processor->current_params.eq_gain[band] += step * (processor->target_params.eq_gain[band] > processor->current_params.eq_gain[band] ? 1.0f : -1.0f);
            } else {
                processor->current_params.eq_gain[band] = processor->target_params.eq_gain[band];
            }
            
            // Update EQ filter coefficients
            for (int ch = 0; ch < processor->channel_count; ch++) {
                design_biquad_filter(&processor->eq[band][ch], processor->sample_rate, (enum SoundIoEffectsEqBand)band, processor->current_params.eq_gain[band]);
            }
        }
        
        if (fabsf(processor->target_params.reverb_depth - processor->current_params.reverb_depth) > step) {
            processor->current_params.reverb_depth += step * (processor->target_params.reverb_depth > processor->current_params.reverb_depth ? 1.0f : -1.0f);
        } else {
            processor->current_params.reverb_depth = processor->target_params.reverb_depth;
        }
        
        if (fabsf(processor->target_params.reverb_decay_time - processor->current_params.reverb_decay_time) > step) {
            processor->current_params.reverb_decay_time += step * (processor->target_params.reverb_decay_time > processor->current_params.reverb_decay_time ? 1.0f : -1.0f);
        } else {
            processor->current_params.reverb_decay_time = processor->target_params.reverb_decay_time;
        }
        
        // Update reverb parameters
        for (int ch = 0; ch < processor->channel_count; ch++) {
            reverb_fdn_update(&processor->reverb[ch], processor->sample_rate, processor->current_params.reverb_decay_time, processor->current_params.reverb_depth);
        }
        
        // Process each channel
        for (int ch = 0; ch < processor->channel_count; ch++) {
            float sample = read_sample(format, &in_areas[ch], frame);
            sample = process_sample(processor, ch, sample);
            write_sample(format, &out_areas[ch], frame, sample);
        }
    }
}

SOUNDIO_EXPORT int soundio_effects_processor_save_params(struct SoundIoEffectsProcessor *processor, const char *filename) {
    if (!processor || !filename)
        return -1;
    
    FILE *file = fopen(filename, "w");
    if (!file)
        return -1;
    
    fprintf(file, "[EffectsParams]\n");
    fprintf(file, "volume=%.2f\n", processor->current_params.volume);
    fprintf(file, "eq_low=%.2f\n", processor->current_params.eq_gain[SoundIoEffectsEqBandLow]);
    fprintf(file, "eq_mid=%.2f\n", processor->current_params.eq_gain[SoundIoEffectsEqBandMid]);
    fprintf(file, "eq_high=%.2f\n", processor->current_params.eq_gain[SoundIoEffectsEqBandHigh]);
    fprintf(file, "reverb_depth=%.2f\n", processor->current_params.reverb_depth);
    fprintf(file, "reverb_decay=%.2f\n", processor->current_params.reverb_decay_time);
    
    fclose(file);
    return 0;
}

SOUNDIO_EXPORT int soundio_effects_processor_load_params(struct SoundIoEffectsProcessor *processor, const char *filename) {
    if (!processor || !filename)
        return -1;
    
    FILE *file = fopen(filename, "r");
    if (!file)
        return -1;
    
    struct SoundIoEffectsParams params = processor->current_params;
    char line[256];
    
    while (fgets(line, sizeof(line), file)) {
        if (line[0] == '[' || line[0] == ';' || line[0] == '#')
            continue;
        
        float value;
        if (sscanf(line, "volume=%f", &value) == 1) {
            params.volume = value;
        } else if (sscanf(line, "eq_low=%f", &value) == 1) {
            params.eq_gain[SoundIoEffectsEqBandLow] = value;
        } else if (sscanf(line, "eq_mid=%f", &value) == 1) {
            params.eq_gain[SoundIoEffectsEqBandMid] = value;
        } else if (sscanf(line, "eq_high=%f", &value) == 1) {
            params.eq_gain[SoundIoEffectsEqBandHigh] = value;
        } else if (sscanf(line, "reverb_depth=%f", &value) == 1) {
            params.reverb_depth = value;
        } else if (sscanf(line, "reverb_decay=%f", &value) == 1) {
            params.reverb_decay_time = value;
        }
    }
    
    fclose(file);
    soundio_effects_processor_set_params(processor, &params);
    return 0;
}
