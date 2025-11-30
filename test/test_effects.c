/*
 * Copyright (c) 2015 Andrew Kelley
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#include <soundio/soundio.h>
#include <soundio/soundio_effects.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

// Test configuration
#define TEST_SAMPLE_RATE 48000
#define TEST_CHANNELS 2
#define TEST_FRAMES 1024
#define TOLERANCE 0.001f

// Helper function to generate test sine wave
satic void generate_sine_wave(float *buffer, int channels, int frames, int sample_rate, float frequency) {
    float phase = 0.0f;
    float phase_step = (2.0f * M_PI * frequency) / sample_rate;

    for (int frame = 0; frame < frames; frame++) {
        float sample = sinf(phase);
        for (int ch = 0; ch < channels; ch++) {
            buffer[ch * frames + frame] = sample;
        }
        phase += phase_step;
        if (phase > 2.0f * M_PI) {
            phase -= 2.0f * M_PI;
        }
    }
}

// Helper function to check if two buffers are approximately equal
static int buffers_approx_equal(const float *a, const float *b, int size) {
    for (int i = 0; i < size; i++) {
        if (fabsf(a[i] - b[i]) > TOLERANCE) {
            printf("Buffer mismatch at index %d: %f vs %f\n", i, a[i], b[i]);
            return 0;
        }
    }
    return 1;
}

// Helper function to calculate RMS of a buffer
static float calculate_rms(const float *buffer, int size) {
    float sum = 0.0f;
    for (int i = 0; i < size; i++) {
        sum += buffer[i] * buffer[i];
    }
    return sqrtf(sum / size);
}

// Test volume adjustment
static int test_volume_adjustment() {
    printf("Testing volume adjustment...\n");

    struct SoundIoEffectsProcessor *processor = soundio_effects_processor_create(TEST_SAMPLE_RATE, TEST_CHANNELS);
    if (!processor) {
        printf("Failed to create effects processor\n");
        return 0;
    }

    // Create test buffers
    float input[TEST_CHANNELS * TEST_FRAMES];
    float output[TEST_CHANNELS * TEST_FRAMES];
    float expected[TEST_CHANNELS * TEST_FRAMES];

    // Fill input with sine wave
    generate_sine_wave(input, TEST_CHANNELS, TEST_FRAMES, TEST_SAMPLE_RATE, 1000.0f);

    // Create channel areas
    struct SoundIoChannelArea in_areas[TEST_CHANNELS];
    struct SoundIoChannelArea out_areas[TEST_CHANNELS];

    for (int ch = 0; ch < TEST_CHANNELS; ch++) {
        in_areas[ch].ptr = (char *)&input[ch * TEST_FRAMES];
        in_areas[ch].step = sizeof(float);
        out_areas[ch].ptr = (char *)&output[ch * TEST_FRAMES];
        out_areas[ch].step = sizeof(float);
    }

    // Test volume 0.5
    struct SoundIoEffectsParams params = soundio_effects_default_params;
    params.volume = 0.5f;
    soundio_effects_processor_set_params(processor, &params);
    soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);

    // Calculate expected output
    for (int i = 0; i < TEST_CHANNELS * TEST_FRAMES; i++) {
        expected[i] = input[i] * 0.5f;
    }

    if (!buffers_approx_equal(output, expected, TEST_CHANNELS * TEST_FRAMES)) {
        printf("Volume 0.5 test failed\n");
        soundio_effects_processor_destroy(processor);
        return 0;
    }

    // Test volume 1.5
    params.volume = 1.5f;
    soundio_effects_processor_set_params(processor, &params);
    soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);

    for (int i = 0; i < TEST_CHANNELS * TEST_FRAMES; i++) {
        expected[i] = input[i] * 1.5f;
    }

    if (!buffers_approx_equal(output, expected, TEST_CHANNELS * TEST_FRAMES)) {
        printf("Volume 1.5 test failed\n");
        soundio_effects_processor_destroy(processor);
        return 0;
    }

    soundio_effects_processor_destroy(processor);
    printf("Volume adjustment test passed\n");
    return 1;
}

// Test equalizer with different frequencies
static int test_equalizer() {
    printf("Testing equalizer...\n");

    struct SoundIoEffectsProcessor *processor = soundio_effects_processor_create(TEST_SAMPLE_RATE, TEST_CHANNELS);
    if (!processor) {
        printf("Failed to create effects processor\n");
        return 0;
    }

    // Create test buffers
    float input[TEST_CHANNELS * TEST_FRAMES];
    float output[TEST_CHANNELS * TEST_FRAMES];

    // Create channel areas
    struct SoundIoChannelArea in_areas[TEST_CHANNELS];
    struct SoundIoChannelArea out_areas[TEST_CHANNELS];

    for (int ch = 0; ch < TEST_CHANNELS; ch++) {
        in_areas[ch].ptr = (char *)&input[ch * TEST_FRAMES];
        in_areas[ch].step = sizeof(float);
        out_areas[ch].ptr = (char *)&output[ch * TEST_FRAMES];
        out_areas[ch].step = sizeof(float);
    }

    // Test bass boost (100Hz)
    printf("  Testing bass boost...\n");
    generate_sine_wave(input, TEST_CHANNELS, TEST_FRAMES, TEST_SAMPLE_RATE, 100.0f);

    struct SoundIoEffectsParams params = soundio_effects_default_params;
    params.eq_gain[SoundIoEffectsEqBandLow] = 12.0f; // +12dB boost
    soundio_effects_processor_set_params(processor, &params);
    soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);

    float input_rms = calculate_rms(input, TEST_CHANNELS * TEST_FRAMES);
    float output_rms = calculate_rms(output, TEST_CHANNELS * TEST_FRAMES);
    float gain = 10.0f * log10f(output_rms * output_rms / (input_rms * input_rms));

    if (fabsf(gain - 12.0f) > 1.0f) {
        printf("Bass boost test failed: expected 12dB, got %.2fdB\n", gain);
        soundio_effects_processor_destroy(processor);
        return 0;
    }

    // Test treble boost (10kHz)
    printf("  Testing treble boost...\n");
    generate_sine_wave(input, TEST_CHANNELS, TEST_FRAMES, TEST_SAMPLE_RATE, 10000.0f);

    params.eq_gain[SoundIoEffectsEqBandLow] = 0.0f;
    params.eq_gain[SoundIoEffectsEqBandHigh] = 12.0f; // +12dB boost
    soundio_effects_processor_set_params(processor, &params);
    soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);

    input_rms = calculate_rms(input, TEST_CHANNELS * TEST_FRAMES);
    output_rms = calculate_rms(output, TEST_CHANNELS * TEST_FRAMES);
    gain = 10.0f * log10f(output_rms * output_rms / (input_rms * input_rms));

    if (fabsf(gain - 12.0f) > 1.0f) {
        printf("Treble boost test failed: expected 12dB, got %.2fdB\n", gain);
        soundio_effects_processor_destroy(processor);
        return 0;
    }

    // Test midrange cut (1kHz)
    printf("  Testing midrange cut...\n");
    generate_sine_wave(input, TEST_CHANNELS, TEST_FRAMES, TEST_SAMPLE_RATE, 1000.0f);

    params.eq_gain[SoundIoEffectsEqBandHigh] = 0.0f;
    params.eq_gain[SoundIoEffectsEqBandMid] = -12.0f; // -12dB cut
    soundio_effects_processor_set_params(processor, &params);
    soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);

    input_rms = calculate_rms(input, TEST_CHANNELS * TEST_FRAMES);
    output_rms = calculate_rms(output, TEST_CHANNELS * TEST_FRAMES);
    gain = 10.0f * log10f(output_rms * output_rms / (input_rms * input_rms));

    if (fabsf(gain + 12.0f) > 1.0f) {
        printf("Midrange cut test failed: expected -12dB, got %.2fdB\n", gain);
        soundio_effects_processor_destroy(processor);
        return 0;
    }

    soundio_effects_processor_destroy(processor);
    printf("Equalizer test passed\n");
    return 1;
}

// Test reverb effect
static int test_reverb() {
    printf("Testing reverb...\n");

    struct SoundIoEffectsProcessor *processor = soundio_effects_processor_create(TEST_SAMPLE_RATE, TEST_CHANNELS);
    if (!processor) {
        printf("Failed to create effects processor\n");
        return 0;
    }

    // Create test buffers
    float input[TEST_CHANNELS * TEST_FRAMES] = {0};
    float output[TEST_CHANNELS * TEST_FRAMES] = {0};

    // Create channel areas
    struct SoundIoChannelArea in_areas[TEST_CHANNELS];
    struct SoundIoChannelArea out_areas[TEST_CHANNELS];

    for (int ch = 0; ch < TEST_CHANNELS; ch++) {
        in_areas[ch].ptr = (char *)&input[ch * TEST_FRAMES];
        in_areas[ch].step = sizeof(float);
        out_areas[ch].ptr = (char *)&output[ch * TEST_FRAMES];
        out_areas[ch].step = sizeof(float);
    }

    // Test dry signal (no reverb)
    printf("  Testing dry signal...\n");
    input[0] = 1.0f; // Impulse signal

    struct SoundIoEffectsParams params = soundio_effects_default_params;
    params.reverb_depth = 0.0f; // No reverb
    soundio_effects_processor_set_params(processor, &params);
    soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);

    // Only first sample should be non-zero
    int non_zero_count = 0;
    for (int i = 0; i < TEST_CHANNELS * TEST_FRAMES; i++) {
        if (fabsf(output[i]) > TOLERANCE) {
            non_zero_count++;
        }
    }

    if (non_zero_count != TEST_CHANNELS) {
        printf("Dry signal test failed: expected %d non-zero samples, got %d\n", TEST_CHANNELS, non_zero_count);
        soundio_effects_processor_destroy(processor);
        return 0;
    }

    // Test wet signal (full reverb)
    printf("  Testing wet signal...\n");
    memset(input, 0, sizeof(input));
    memset(output, 0, sizeof(output));
    input[0] = 1.0f; // Impulse signal

    params.reverb_depth = 1.0f; // Full reverb
    params.reverb_decay_time = 1.0f;
    soundio_effects_processor_set_params(processor, &params);
    soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);

    // Impulse response should decay over time
    float first_sample = output[0];
    float last_sample = output[TEST_CHANNELS * (TEST_FRAMES - 1)];

    if (last_sample >= first_sample) {
        printf("Wet signal test failed: impulse response did not decay\n");
        soundio_effects_processor_destroy(processor);
        return 0;
    }

    // Test reverb decay time
    printf("  Testing reverb decay time...\n");
    memset(input, 0, sizeof(input));
    memset(output, 0, sizeof(output));
    input[0] = 1.0f; // Impulse signal

    params.reverb_decay_time = 0.1f; // Fast decay
    soundio_effects_processor_set_params(processor, &params);
    soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);

    float fast_decay_last = output[TEST_CHANNELS * (TEST_FRAMES - 1)];

    memset(input, 0, sizeof(input));
    memset(output, 0, sizeof(output));
    input[0] = 1.0f; // Impulse signal

    params.reverb_decay_time = 5.0f; // Slow decay
    soundio_effects_processor_set_params(processor, &params);
    soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);

    float slow_decay_last = output[TEST_CHANNELS * (TEST_FRAMES - 1)];

    if (fast_decay_last >= slow_decay_last) {
        printf("Reverb decay time test failed: slow decay should have higher last sample\n");
        soundio_effects_processor_destroy(processor);
        return 0;
    }

    soundio_effects_processor_destroy(processor);
    printf("Reverb test passed\n");
    return 1;
}

// Test parameter smoothing
static int test_parameter_smoothing() {
    printf("Testing parameter smoothing...\n");

    struct SoundIoEffectsProcessor *processor = soundio_effects_processor_create(TEST_SAMPLE_RATE, TEST_CHANNELS);
    if (!processor) {
        printf("Failed to create effects processor\n");
        return 0;
    }

    // Create test buffers
    float input[TEST_CHANNELS * TEST_FRAMES];
    float output[TEST_CHANNELS * TEST_FRAMES];

    // Create channel areas
    struct SoundIoChannelArea in_areas[TEST_CHANNELS];
    struct SoundIoChannelArea out_areas[TEST_CHANNELS];

    for (int ch = 0; ch < TEST_CHANNELS; ch++) {
        in_areas[ch].ptr = (char *)&input[ch * TEST_FRAMES];
        in_areas[ch].step = sizeof(float);
        out_areas[ch].ptr = (char *)&output[ch * TEST_FRAMES];
        out_areas[ch].step = sizeof(float);
    }

    // Fill input with constant signal
    for (int i = 0; i < TEST_CHANNELS * TEST_FRAMES; i++) {
        input[i] = 1.0f;
    }

    // Test volume smoothing
    printf("  Testing volume smoothing...\n");
    struct SoundIoEffectsParams params = soundio_effects_default_params;
    params.volume = 0.0f;
    soundio_effects_processor_set_params(processor, &params);

    // Process first block
    soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);
    float first_block_output = output[0];

    // Change volume to 1.0
    params.volume = 1.0f;
    soundio_effects_processor_set_params(processor, &params);

    // Process second block
    soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);
    float second_block_output = output[0];

    // Volume should have increased but not reached 1.0 yet
    if (second_block_output <= first_block_output || second_block_output >= 1.0f - TOLERANCE) {
        printf("Volume smoothing test failed: expected gradual increase\n");
        soundio_effects_processor_destroy(processor);
        return 0;
    }

    // Process several blocks to reach target
    for (int i = 0; i < 10; i++) {
        soundio_effects_processor_process(processor, SoundIoFormatFloat32NE, in_areas, TEST_FRAMES);
    }

    float final_output = output[0];
    if (fabsf(final_output - 1.0f) > TOLERANCE) {
        printf("Volume smoothing test failed: did not reach target volume\n");
        soundio_effects_processor_destroy(processor);
        return 0;
    }

    soundio_effects_processor_destroy(processor);
    printf("Parameter smoothing test passed\n");
    return 1;
}

// Test parameter file I/O
static int test_parameter_io() {
    printf("Testing parameter file I/O...\n");

    struct SoundIoEffectsProcessor *processor = soundio_effects_processor_create(TEST_SAMPLE_RATE, TEST_CHANNELS);
    if (!processor) {
        printf("Failed to create effects processor\n");
        return 0;
    }

    // Set custom parameters
    struct SoundIoEffectsParams params = soundio_effects_default_params;
    params.volume = 1.5f;
    params.eq_gain[SoundIoEffectsEqBandLow] = 3.0f;
    params.eq_gain[SoundIoEffectsEqBandMid] = -2.0f;
    params.eq_gain[SoundIoEffectsEqBandHigh] = 5.0f;
    params.reverb_depth = 0.7f;
    params.reverb_decay_time = 2.5f;

    soundio_effects_processor_set_params(processor, &params);

    // Save parameters to file
    if (soundio_effects_processor_save_params(processor, "test_effects_params.cfg") != 0) {
        printf("Failed to save parameters to file\n");
        soundio_effects_processor_destroy(processor);
        return 0;
    }

    // Create new processor and load parameters
    struct SoundIoEffectsProcessor *processor2 = soundio_effects_processor_create(TEST_SAMPLE_RATE, TEST_CHANNELS);
    if (!processor2) {
        printf("Failed to create effects processor 2\n");
        soundio_effects_processor_destroy(processor);
        remove("test_effects_params.cfg");
        return 0;
    }

    if (soundio_effects_processor_load_params(processor2, "test_effects_params.cfg") != 0) {
        printf("Failed to load parameters from file\n");
        soundio_effects_processor_destroy(processor);
        soundio_effects_processor_destroy(processor2);
        remove("test_effects_params.cfg");
        return 0;
    }

    // Compare parameters
    struct SoundIoEffectsParams loaded_params;
    soundio_effects_processor_get_params(processor2, &loaded_params);

    if (fabsf(params.volume - loaded_params.volume) > TOLERANCE ||
        fabsf(params.eq_gain[SoundIoEffectsEqBandLow] - loaded_params.eq_gain[SoundIoEffectsEqBandLow]) > TOLERANCE ||
        fabsf(params.eq_gain[SoundIoEffectsEqBandMid] - loaded_params.eq_gain[SoundIoEffectsEqBandMid]) > TOLERANCE ||
        fabsf(params.eq_gain[SoundIoEffectsEqBandHigh] - loaded_params.eq_gain[SoundIoEffectsEqBandHigh]) > TOLERANCE ||
        fabsf(params.reverb_depth - loaded_params.reverb_depth) > TOLERANCE ||
        fabsf(params.reverb_decay_time - loaded_params.reverb_decay_time) > TOLERANCE) {
        printf("Loaded parameters do not match saved parameters\n");
        soundio_effects_processor_destroy(processor);
        soundio_effects_processor_destroy(processor2);
        remove("test_effects_params.cfg");
        return 0;
    }

    // Cleanup
    soundio_effects_processor_destroy(processor);
    soundio_effects_processor_destroy(processor2);
    remove("test_effects_params.cfg");
    printf("Parameter file I/O test passed\n");
    return 1;
}

int main() {
    printf("Running audio effects module tests...\n\n");

    int tests_passed = 0;
    int tests_total = 0;

    tests_total++;
    if (test_volume_adjustment()) {
        tests_passed++;
    }
    printf("\n");

    tests_total++;
    if (test_equalizer()) {
        tests_passed++;
    }
    printf("\n");

    tests_total++;
    if (test_reverb()) {
        tests_passed++;
    }
    printf("\n");

    tests_total++;
    if (test_parameter_smoothing()) {
        tests_passed++;
    }
    printf("\n");

    tests_total++;
    if (test_parameter_io()) {
        tests_passed++;
    }
    printf("\n");

    printf("Tests completed: %d/%d passed\n", tests_passed, tests_total);
    
    if (tests_passed == tests_total) {
        printf("All tests passed!\n");
        return 0;
    } else {
        printf("Some tests failed!\n");
        return 1;
    }
}
