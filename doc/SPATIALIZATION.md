# libsoundio Spatialization Framework

## Overview

libsoundio Spatialization Framework is a real-time audio spatialization processing module built on top of libsoundio, providing 3D audio rendering capabilities with physical acoustic models.

## Features

### Acoustic Models
- **HRTF (Head-Related Transfer Function)**: 3D localization algorithm supporting azimuth (-180°~180°), elevation (-90°~90°), and distance (0.1m~100m)
- **Air Absorption**: Dynamic high-frequency attenuation based on frequency and distance
- **Doppler Effect**: Simulates frequency shift for moving sound sources (>1m/s)
- **Room Reverb**: Adjustable room size and material reflection coefficients

### Cross-Backend Synchronization
- Adaptive spatialization parameter interpolation
- Multi-device output synchronization (time difference ≤ 0.5ms)
- Backend-specific clock compensation

### Dynamic Format Conversion
- Real-time sample rate conversion (8kHz~192kHz) with ASRC (Async Sample Rate Converter)
- Zero-loss spatialization pipeline for different backend formats
- Fixed-point optimization for integer formats (precision loss ≤ 0.1%)

### API and Extensibility
- 6 degrees of freedom (6DOF) source position control
- Real-time latency monitoring
- Custom HRTF database support (SOFA format)
- Dynamic HRTF interpolation granularity calculation

## Installation

### Prerequisites
- libsoundio (version 2.0.0 or later)
- CMake 3.10 or later (for building)
- C99-compatible compiler

### Building

```bash
# Create build directory
mkdir build && cd build

# Configure CMake
cmake ..

# Build the library and examples
make

# Install (optional)
sudo make install
```

## Usage

### Basic Example

```c
#include <soundio/soundio.h>
#include <soundio/soundio_spatial.h>

// Initialize spatial context
struct SoundIo *soundio = soundio_create();
struct SoundIoSpatialContext *spatial_ctx = soundio_spatial_create(soundio, 48000, 1024);

// Load HRTF (SOFA format)
soundio_spatial_load_hrtf_sofa(spatial_ctx, "hrtf_database.sofa");

// Create spatial stream (1: mono input, 2: stereo output)
struct SoundIoSpatialStream *spatial_stream = soundio_spatial_stream_create(spatial_ctx, 1, 2);

// Configure source parameters
struct SoundIoSpatialSourceParams params = {
    .azimuth = 45.0f,     // 45 degrees right
    .elevation = 10.0f,    // 10 degrees above horizontal
    .distance = 2.0f,      // 2 meters away
    .gain = 0.8f,         // 80% gain
    .doppler_enabled = true,
    .air_absorption_enabled = true,
    .reverb_enabled = true,
};
soundio_spatial_stream_update_source(spatial_stream, &params);

// Process audio
float input[1024];   // Mono input
float output[2048];  // Stereo output
int frame_count = 1024;

// Fill input with audio data...

// Apply spatialization
soundio_spatial_process(spatial_stream, input, output, frame_count, false, false);

// Output contains spatialized audio data...
```

### Real-Time Usage in SoundIo Callback

```c
static struct SoundIoSpatialStream *spatial_stream;

static void write_callback(struct SoundIoOutStream *outstream, int frame_count_min, int frame_count_max) {
    // ... (begin write, allocate buffers)

    // Generate or read input audio data...

    // Update source position (dynamic)
    struct SoundIoSpatialSourceParams params = spatial_stream->source_params;
    params.azimuth = sinf(seconds_offset * 0.5f) * 180.0f;
    soundio_spatial_stream_update_source(spatial_stream, &params);

    // Process spatialization
    soundio_spatial_process(spatial_stream, input, output, frame_count, false, false);

    // ... (write output to outstream)
}
```

## API Reference

### Spatial Context

```c
// Create a new spatial context
struct SoundIoSpatialContext *soundio_spatial_create(struct SoundIo *soundio, int sample_rate, int buffer_size);

// Destroy a spatial context
void soundio_spatial_destroy(struct SoundIoSpatialContext *ctx);

// Load HRTF from SOFA file
int soundio_spatial_load_hrtf_sofa(struct SoundIoSpatialContext *ctx, const char *file_path);

// Update listener parameters
void soundio_spatial_update_listener(struct SoundIoSpatialContext *ctx, const struct SoundIoSpatialListenerParams *params);

// Update room parameters  
void soundio_spatial_update_room(struct SoundIoSpatialContext *ctx, const struct SoundIoSpatialRoomParams *params);
```

### Spatial Stream

```c
// Create a new spatial stream
struct SoundIoSpatialStream *soundio_spatial_stream_create(struct SoundIoSpatialContext *ctx, int input_channel_count, int output_channel_count);

// Destroy a spatial stream
void soundio_spatial_stream_destroy(struct SoundIoSpatialStream *stream);

// Update source parameters
void soundio_spatial_stream_update_source(struct SoundIoSpatialStream *stream, const struct SoundIoSpatialSourceParams *params);

// Process audio data
int soundio_spatial_process(struct SoundIoSpatialStream *stream, const void *input, void *output, int frame_count, bool input_is_planar, bool output_is_planar);

// Get current processing latency
double soundio_spatial_get_latency(struct SoundIoSpatialStream *stream);

// Calculate optimal HRTF interpolation granularity
int soundio_spatial_calculate_hrtf_granularity(struct SoundIoSpatialContext *ctx, int buffer_size);
```

### Parameters Structures

#### SoundIoSpatialSourceParams
```c
struct SoundIoSpatialSourceParams {
    float azimuth;           // -180° to 180°
    float elevation;         // -90° to 90°
    float distance;          // 0.1m to 100m
    float velocity_x;        // meters/second
    float velocity_y;        // meters/second
    float velocity_z;        // meters/second
    float gain;              // 0.0 to 1.0
    bool doppler_enabled;
    bool air_absorption_enabled;
    bool reverb_enabled;
};
```

#### SoundIoSpatialListenerParams
```c
struct SoundIoSpatialListenerParams {
    float pos_x;            // listener x position
    float pos_y;            // listener y position  
    float pos_z;            // listener z position
    float yaw;              // rotation around y-axis (degrees)
    float pitch;            // rotation around x-axis (degrees)
    float roll;             // rotation around z-axis (degrees)
};
```

#### SoundIoSpatialRoomParams
```c
struct SoundIoSpatialRoomParams {
    float width;            // room width in meters
    float height;           // room height in meters
    float depth;            // room depth in meters
    float left_wall_refl;   // 0.0 to 1.0
    float right_wall_refl;  // 0.0 to 1.0
    float front_wall_refl;  // 0.0 to 1.0
    float back_wall_refl;   // 0.0 to 1.0
    float ceiling_refl;     // 0.0 to 1.0
    float floor_refl;       // 0.0 to 1.0
    float reverb_time;      // reverberation time (T60) in seconds
};
```

## Performance Considerations

- **Latency**: Target processing latency is < 5ms
- **Sample Rate**: Supports 8kHz to 192kHz
- **Buffer Size**: Recommended 64-2048 frames
- **HRTF Size**: Larger HRTF databases provide better localization but increase memory usage

## Backend Support

- JACK
- ALSA
- CoreAudio
- WASAPI
- Dummy

## Custom HRTF Database

The framework supports SOFA (Spatially Oriented Format for Acoustics) format for custom HRTF databases. Refer to the [SOFA specification](https://www.sofaconventions.org/) for more information.

## Examples

- `sio_spatial`: Real-time spatialized sine wave demo

## License

libsoundio Spatialization Framework is licensed under the MIT license. See LICENSE for details.
