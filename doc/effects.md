# libsoundio Audio Effects Module

The libsoundio audio effects module provides real-time audio processing capabilities including volume adjustment, 3-band equalizer, and reverb effect. The module is designed to be easily integrated into existing libsoundio applications with minimal changes.

## Features

- **Volume Adjustment**: Gain control from 0% to 200% (0.0 to 2.0)
- **3-Band Equalizer**: Bass (<250Hz), Mid (250Hz-4kHz), Treble (>4kHz) with ±12dB range
- **Reverb Effect**: Simple FDN (Feedback Delay Network) implementation with depth (0-100%) and decay time (0.1-5.0s) controls
- **Parameter Smoothing**: All parameters change smoothly to avoid artifacts
- **Format Compatibility**: Supports all audio formats and channel layouts supported by libsoundio
- **Low Latency**: Designed for real-time processing with low computational overhead

## Getting Started

### 1. Include the Header

```c
#include <soundio/soundio.h>
#include <soundio/soundio_effects.h>
```

### 2. Create an Effects Processor

```c
int sample_rate = 48000;
int channel_count = 2;
struct SoundIoEffectsProcessor *processor = soundio_effects_processor_create(sample_rate, channel_count);
```

### 3. Set Effects Parameters

```c
struct SoundIoEffectsParams params = soundio_effects_default_params;
params.volume = 1.2f;          // 120% volume
params.eq_gain[SoundIoEffectsEqBandLow] = 3.0f;   // +3dB bass boost
params.eq_gain[SoundIoEffectsEqBandMid] = -1.0f;  // -1dB mid cut
params.eq_gain[SoundIoEffectsEqBandHigh] = 2.0f;  // +2dB treble boost
params.reverb_depth = 0.5f;     // 50% reverb depth
params.reverb_decay_time = 1.5f; // 1.5s reverb decay time

soundio_effects_processor_set_params(processor, &params);
```

### 4. Process Audio Data

```c
// Input and output channel areas
struct SoundIoChannelArea in_areas[2];
struct SoundIoChannelArea out_areas[2];

// Configure channel areas (example for float32 format)
in_areas[0].ptr = (char *)left_input_buffer;
in_areas[0].step = sizeof(float);
in_areas[1].ptr = (char *)right_input_buffer;
in_areas[1].step = sizeof(float);

out_areas[0].ptr = (char *)left_output_buffer;
out_areas[0].step = sizeof(float);
out_areas[1].ptr = (char *)right_output_buffer;
out_areas[1].step = sizeof(float);

// Process audio
int frame_count = 1024;
enum SoundIoFormat format = SoundIoFormatFloat32NE;

soundio_effects_processor_process(processor, format, in_areas, frame_count);
```

### 5. Cleanup

```c
soundio_effects_processor_destroy(processor);
```

## API Reference

### Data Structures

#### `struct SoundIoEffectsParams`

Stores all effects parameters:

```c
enum SoundIoEffectsEqBand {
    SoundIoEffectsEqBandLow,    // Bass (<250Hz)
    SoundIoEffectsEqBandMid,    // Midrange (250Hz-4kHz)
    SoundIoEffectsEqBandHigh,   // Treble (>4kHz)
    SoundIoEffectsEqBandCount,
};

struct SoundIoEffectsParams {
    float volume;               // 0.0 to 2.0
    float eq_gain[SoundIoEffectsEqBandCount]; // -12.0 to 12.0 dB
    float reverb_depth;         // 0.0 to 1.0
    float reverb_decay_time;    // 0.1 to 5.0 seconds
};
```

#### Default Parameters

```c
extern const struct SoundIoEffectsParams soundio_effects_default_params;
// Default values:
// volume: 1.0
// eq_gain: {0.0, 0.0, 0.0}
// reverb_depth: 0.0
// reverb_decay_time: 1.0
```

### Functions

#### `struct SoundIoEffectsProcessor *soundio_effects_processor_create(int sample_rate, int channel_count)`

Creates a new effects processor.

- **Parameters**:
  - `sample_rate`: Audio sample rate in Hz
  - `channel_count`: Number of audio channels

- **Returns**:
  - Pointer to new effects processor, or NULL on failure

#### `void soundio_effects_processor_destroy(struct SoundIoEffectsProcessor *processor)`

Destroys an effects processor and frees all associated resources.

- **Parameters**:
  - `processor`: Effects processor to destroy

#### `void soundio_effects_processor_set_params(struct SoundIoEffectsProcessor *processor, const struct SoundIoEffectsParams *params)`

Updates the effects parameters with smooth transition.

- **Parameters**:
  - `processor`: Effects processor
  - `params`: New parameters to set

#### `void soundio_effects_processor_get_params(struct SoundIoEffectsProcessor *processor, struct SoundIoEffectsParams *params)`

Gets the current effects parameters.

- **Parameters**:
  - `processor`: Effects processor
  - `params`: Pointer to store current parameters

#### `void soundio_effects_processor_process(struct SoundIoEffectsProcessor *processor, enum SoundIoFormat format, const struct SoundIoChannelArea *areas, int frame_count)`

Processes audio data through the effects chain.

- **Parameters**:
  - `processor`: Effects processor
  - `format`: Audio format of the input data
  - `areas`: Array of channel areas for input/output (input and output can be the same for in-place processing)
  - `frame_count`: Number of frames to process

#### `int soundio_effects_processor_save_params(struct SoundIoEffectsProcessor *processor, const char *filename)`

Saves current effects parameters to a file.

- **Parameters**:
  - `processor`: Effects processor
  - `filename`: Path to save parameters

- **Returns**:
  - 0 on success, non-zero on failure

#### `int soundio_effects_processor_load_params(struct SoundIoEffectsProcessor *processor, const char *filename)`

Loads effects parameters from a file.

- **Parameters**:
  - `processor`: Effects processor
  - `filename`: Path to load parameters

- **Returns**:
  - 0 on success, non-zero on failure

## Integration Examples

### Example 1: Basic Integration

```c
// Create effects processor
struct SoundIoEffectsProcessor *processor = soundio_effects_processor_create(48000, 2);

// Set initial parameters
struct SoundIoEffectsParams params = soundio_effects_default_params;
params.volume = 1.5f;
params.reverb_depth = 0.3f;
soundio_effects_processor_set_params(processor, &params);

// Process audio in stream callback
void write_callback(struct SoundIoOutStream *outstream, int frame_count_min, int frame_count_max) {
    struct SoundIoChannelArea *areas;
    int frame_count;
    int err;

    while (frame_count > 0) {
        if ((err = soundio_outstream_begin_write(outstream, &areas, &frame_count))) {
            // Handle error
        }

        // Process audio with effects
        soundio_effects_processor_process(processor, outstream->format, areas, frame_count);

        if ((err = soundio_outstream_end_write(outstream))) {
            // Handle error
        }
    }
}
```

### Example 2: Real-time Parameter Control

```c
// In a separate thread or UI callback:
void on_volume_slider_changed(float new_volume) {
    struct SoundIoEffectsParams params;
    soundio_effects_processor_get_params(processor, &params);
    params.volume = new_volume;
    soundio_effects_processor_set_params(processor, &params);
}

// Or update multiple parameters at once:
void on_preset_selected(struct SoundIoEffectsParams *preset) {
    soundio_effects_processor_set_params(processor, preset);
}
```

## Performance Considerations

- **Latency**: The effects module adds minimal latency, typically less than 1ms for 1024 frames
- **CPU Usage**: All effects are optimized for real-time performance. On modern hardware, processing 2 channels at 48kHz uses less than 1% CPU
- **Memory Usage**: Each effects processor uses approximately 100KB of memory (mostly for reverb delay lines)

## Troubleshooting

### No Sound or Distorted Sound
- Check that the effects processor sample rate matches the audio stream sample rate
- Ensure that the input audio is not already clipping before processing
- Verify that parameters are within their valid ranges

### Parameter Changes Cause Artifacts
- The effects module uses parameter smoothing to avoid artifacts. If you still hear artifacts, try reducing the rate of parameter changes

### High CPU Usage
- Try reducing the buffer size (frame_count) in the process function
- Disable effects that are not being used (set reverb_depth to 0, or eq_gain to 0)

## Implementation Details

- **Volume Adjustment**: Linear gain with clipping prevention
- **Equalizer**: IIR filters with Butterworth design for each band
- **Reverb**: 4-channel FDN (Feedback Delay Network) with feedback matrix and damping
- **Parameter Smoothing**: Linear interpolation over 100ms for all parameter changes

## License

The audio effects module is licensed under the same MIT license as libsoundio.