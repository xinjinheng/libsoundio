/*
 * Copyright (c) 2015 Andrew Kelley
 * Copyright (c) 2024 Your Name
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#ifndef SOUNDIO_SOUNDIO_SPATIAL_H
#define SOUNDIO_SOUNDIO_SPATIAL_H

#include "soundio.h"
#include <stdbool.h>

/// \cond
#ifdef __cplusplus
extern "C" {
#endif
/// \endcond

/**
 * \file soundio_spatial.h
 * rief Real-time audio spatialization framework based on physical acoustic models
 */

/**
 * \enum SoundIoSpatialError
 * rief Errors for spatialization operations
 */
enum SoundIoSpatialError {
    SoundIoSpatialErrorNone,
    SoundIoSpatialErrorNoMem,
    SoundIoSpatialErrorInvalidParam,
    SoundIoSpatialErrorHrtfLoadFailed,
    SoundIoSpatialErrorFormatNotSupported,
    SoundIoSpatialErrorBackendNotSupported,
};

/**
 * \struct SoundIoSpatialHrtf
 * rief HRTF (Head-Related Transfer Function) data structure
 */
struct SoundIoSpatialHrtf {
    /// HRTF database name
    const char *name;
    /// Sample rate of the HRTF data
    int sample_rate;
    /// Number of azimuth angles (in degrees)
    int azimuth_count;
    /// Number of elevation angles (in degrees)
    int elevation_count;
    /// Minimum elevation (in degrees)
    int elevation_min;
    /// Maximum elevation (in degrees)
    int elevation_max;
    /// Impulse response length in frames
    int ir_length;
    /// HRTF data: hrtf_data[azimuth][elevation][channel][sample]
    float ***data;
    /// Internal use
    void *internal;
};

/**
 * \struct SoundIoSpatialSourceParams
 * rief 3D spatial source parameters
 */
struct SoundIoSpatialSourceParams {
    /// Azimuth angle in degrees (-180° to 180°)
    float azimuth;
    /// Elevation angle in degrees (-90° to 90°)
    float elevation;
    /// Distance in meters (0.1m to 100m)
    float distance;
    /// Source velocity in x direction (meters/second)
    float velocity_x;
    /// Source velocity in y direction (meters/second)
    float velocity_y;
    /// Source velocity in z direction (meters/second)
    float velocity_z;
    /// Source gain (0.0 to 1.0)
    float gain;
    /// Enable/disable Doppler effect
    bool doppler_enabled;
    /// Enable/disable air absorption
    bool air_absorption_enabled;
    /// Enable/disable room reverb
    bool reverb_enabled;
};

/**
 * \struct SoundIoSpatialRoomParams
 * rief Room acoustics parameters
 */
struct SoundIoSpatialRoomParams {
    /// Room width in meters
    float width;
    /// Room height in meters
    float height;
    /// Room depth in meters  
    float depth;
    /// Left wall reflection coefficient (0.0 to 1.0)
    float left_wall_refl;
    /// Right wall reflection coefficient (0.0 to 1.0)
    float right_wall_refl;
    /// Front wall reflection coefficient (0.0 to 1.0)
    float front_wall_refl;
    /// Back wall reflection coefficient (0.0 to 1.0)
    float back_wall_refl;
    /// Ceiling reflection coefficient (0.0 to 1.0)
    float ceiling_refl;
    /// Floor reflection coefficient (0.0 to 1.0)
    float floor_refl;
    /// Reverberation time (T60) in seconds
    float reverb_time;
};

/**
 * \struct SoundIoSpatialListenerParams
 * rief Listener position and orientation
 */
struct SoundIoSpatialListenerParams {
    /// Listener position x coordinate
    float pos_x;
    /// Listener position y coordinate
    float pos_y;
    /// Listener position z coordinate
    float pos_z;
    /// Listener yaw (rotation around y-axis) in degrees
    float yaw;
    /// Listener pitch (rotation around x-axis) in degrees
    float pitch;
    /// Listener roll (rotation around z-axis) in degrees
    float roll;
};

/**
 * \struct SoundIoSpatialContext
 * rief Spatialization processing context
 */
struct SoundIoSpatialContext {
    /// Parent SoundIo instance
    struct SoundIo *soundio;
    /// Current HRTF data
    struct SoundIoSpatialHrtf *hrtf;
    /// Room parameters
    struct SoundIoSpatialRoomParams room_params;
    /// Listener parameters
    struct SoundIoSpatialListenerParams listener_params;
    /// Sample rate for processing
    int sample_rate;
    /// Buffer size for processing
    int buffer_size;
    /// Internal use
    void *internal;
};

/**
 * \struct SoundIoSpatialStream
 * rief Spatialization stream for a single audio source
 */
struct SoundIoSpatialStream {
    /// Parent spatial context
    struct SoundIoSpatialContext *spatial_ctx;
    /// Source parameters
    struct SoundIoSpatialSourceParams source_params;
    /// Input channel count (1 for mono, 2 for stereo)
    int input_channel_count;
    /// Output channel count (depends on device layout)
    int output_channel_count;
    /// Internal use
    void *internal;
};

/**
 * rief Create a new spatialization context
 * \param soundio Parent SoundIo instance
 * \param sample_rate Sample rate for processing
 * \param buffer_size Buffer size for processing
 * eturn New spatialization context or NULL on failure
 */
SOUNDIO_EXPORT struct SoundIoSpatialContext *soundio_spatial_create(struct SoundIo *soundio, int sample_rate, int buffer_size);

/**
 * rief Destroy a spatialization context
 * \param ctx Spatialization context to destroy
 */
SOUNDIO_EXPORT void soundio_spatial_destroy(struct SoundIoSpatialContext *ctx);

/**
 * rief Load HRTF data from a SOFA file
 * \param ctx Spatialization context
 * \param file_path Path to SOFA file
 * eturn 0 on success, negative error code on failure
 */
SOUNDIO_EXPORT int soundio_spatial_load_hrtf_sofa(struct SoundIoSpatialContext *ctx, const char *file_path);

/**
 * rief Create a new spatialization stream
 * \param ctx Spatialization context
 * \param input_channel_count Input channel count (1 or 2)
 * \param output_channel_count Output channel count
 * eturn New spatialization stream or NULL on failure
 */
SOUNDIO_EXPORT struct SoundIoSpatialStream *soundio_spatial_stream_create(struct SoundIoSpatialContext *ctx, int input_channel_count, int output_channel_count);

/**
 * rief Destroy a spatialization stream
 * \param stream Spatialization stream to destroy
 */
SOUNDIO_EXPORT void soundio_spatial_stream_destroy(struct SoundIoSpatialStream *stream);

/**
 * rief Update source parameters for a spatialization stream
 * \param stream Spatialization stream
 * \param params New source parameters
 */
SOUNDIO_EXPORT void soundio_spatial_stream_update_source(struct SoundIoSpatialStream *stream, const struct SoundIoSpatialSourceParams *params);

/**
 * rief Update listener parameters for the spatialization context
 * \param ctx Spatialization context
 * \param params New listener parameters
 */
SOUNDIO_EXPORT void soundio_spatial_update_listener(struct SoundIoSpatialContext *ctx, const struct SoundIoSpatialListenerParams *params);

/**
 * rief Update room parameters for the spatialization context
 * \param ctx Spatialization context
 * \param params New room parameters
 */
SOUNDIO_EXPORT void soundio_spatial_update_room(struct SoundIoSpatialContext *ctx, const struct SoundIoSpatialRoomParams *params);

/**
 * rief Process audio data through spatialization
 * \param stream Spatialization stream
 * \param input Input audio data (interleaved or planar)
 * \param output Output audio data (interleaved or planar)
 * \param frame_count Number of frames to process
 * \param input_is_planar True if input is planar, false if interleaved
 * \param output_is_planar True if output is planar, false if interleaved
 * eturn 0 on success, negative error code on failure
 */
SOUNDIO_EXPORT int soundio_spatial_process(struct SoundIoSpatialStream *stream, const void *input, void *output, int frame_count, bool input_is_planar, bool output_is_planar);

/**
 * rief Get current spatialization processing latency
 * \param stream Spatialization stream
 * eturn Processing latency in seconds
 */
SOUNDIO_EXPORT double soundio_spatial_get_latency(struct SoundIoSpatialStream *stream);

/**
 * rief Calculate optimal HRTF interpolation granularity based on buffer size
 * \param ctx Spatialization context
 * \param buffer_size Buffer size in frames
 * eturn Optimal interpolation granularity
 */
SOUNDIO_EXPORT int soundio_spatial_calculate_hrtf_granularity(struct SoundIoSpatialContext *ctx, int buffer_size);

/// \cond
#ifdef __cplusplus
}
#endif
/// \endcond

#endif // SOUNDIO_SOUNDIO_SPATIAL_H