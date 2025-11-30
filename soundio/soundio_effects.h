/*
 * Copyright (c) 2015 Andrew Kelley
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#ifndef SOUNDIO_SOUNDIO_EFFECTS_H
#define SOUNDIO_SOUNDIO_EFFECTS_H

#include "soundio/soundio.h"
#include <stddef.h>
#include <stdbool.h>

/// \cond
#ifdef __cplusplus
#define SOUNDIO_EXTERN_C extern "C"
#else
#define SOUNDIO_EXTERN_C
#endif

#if defined(SOUNDIO_STATIC_LIBRARY)
# define SOUNDIO_EXPORT SOUNDIO_EXTERN_C
#else
# if defined(_WIN32)
#  if defined(SOUNDIO_BUILDING_LIBRARY)
#   define SOUNDIO_EXPORT SOUNDIO_EXTERN_C __declspec(dllexport)
#  else
#   define SOUNDIO_EXPORT SOUNDIO_EXTERN_C __declspec(dllimport)
#  endif
# else
#  define SOUNDIO_EXPORT SOUNDIO_EXTERN_C __attribute__((visibility ("default")))
# endif
#endif
/// \endcond

/// Maximum number of channels supported by the effects module
#define SOUNDIO_EFFECTS_MAX_CHANNELS SOUNDIO_MAX_CHANNELS

/// Number of EQ bands supported
#define SOUNDIO_EFFECTS_EQ_BANDS 3

/// Frequency bands for the EQ
enum SoundIoEffectsEqBand {
    SoundIoEffectsEqBandLow = 0,    ///< Low frequency band (<250Hz)
    SoundIoEffectsEqBandMid = 1,    ///< Middle frequency band (250Hz-4kHz)
    SoundIoEffectsEqBandHigh = 2,   ///< High frequency band (>4kHz)
};

/// Structure holding all effect parameters
struct SoundIoEffectsParams {
    // Volume control
    float volume;                   ///< Volume gain (0.0 to 2.0, 1.0 = unity gain)
    
    // Equalizer parameters
    float eq_gain[SOUNDIO_EFFECTS_EQ_BANDS];  ///< EQ gain per band (-12.0 to 12.0 dB)
    
    // Reverb parameters
    float reverb_depth;             ///< Reverb depth (0.0 to 1.0)
    float reverb_decay_time;        ///< Reverb decay time (0.1 to 5.0 seconds)
};

/// Default effect parameters
static const struct SoundIoEffectsParams soundio_effects_default_params = {
    .volume = 1.0f,
    .eq_gain = {0.0f, 0.0f, 0.0f},
    .reverb_depth = 0.0f,
    .reverb_decay_time = 1.0f,
};

/// Opaque structure representing an audio effects processor
struct SoundIoEffectsProcessor;

/// Create a new audio effects processor
/// \param sample_rate Sample rate of the audio stream
/// \param channel_count Number of audio channels
/// 
/// \return New effects processor or NULL on error
SOUNDIO_EXPORT struct SoundIoEffectsProcessor *soundio_effects_processor_create(int sample_rate, int channel_count);

/// Destroy an audio effects processor
/// \param processor Effects processor to destroy
SOUNDIO_EXPORT void soundio_effects_processor_destroy(struct SoundIoEffectsProcessor *processor);

/// Set the effect parameters
/// \param processor Effects processor
/// \param params New effect parameters
SOUNDIO_EXPORT void soundio_effects_processor_set_params(struct SoundIoEffectsProcessor *processor, const struct SoundIoEffectsParams *params);

/// Get the current effect parameters
/// \param processor Effects processor
/// \param[out] params Current effect parameters
SOUNDIO_EXPORT void soundio_effects_processor_get_params(struct SoundIoEffectsProcessor *processor, struct SoundIoEffectsParams *params);

/// Process audio samples
/// \param processor Effects processor
/// \param format Audio format of the input samples
/// \param areas Array of channel areas containing the audio samples
/// \param frame_count Number of frames to process
SOUNDIO_EXPORT void soundio_effects_processor_process(struct SoundIoEffectsProcessor *processor, enum SoundIoFormat format, const struct SoundIoChannelArea *areas, int frame_count);

/// Process audio samples with input and output buffers (for in-place processing not possible)
/// \param processor Effects processor
/// \param format Audio format of the samples
/// \param in_areas Array of channel areas containing the input samples
/// \param out_areas Array of channel areas to store the output samples
/// \param frame_count Number of frames to process
SOUNDIO_EXPORT void soundio_effects_processor_process_inout(struct SoundIoEffectsProcessor *processor, enum SoundIoFormat format, const struct SoundIoChannelArea *in_areas, const struct SoundIoChannelArea *out_areas, int frame_count);

/// Save effect parameters to a file
/// \param processor Effects processor
/// \param filename Path to the file to save to
/// 
/// \return 0 on success, non-zero on error
SOUNDIO_EXPORT int soundio_effects_processor_save_params(struct SoundIoEffectsProcessor *processor, const char *filename);

/// Load effect parameters from a file
/// \param processor Effects processor
/// \param filename Path to the file to load from
/// 
/// \return 0 on success, non-zero on error
SOUNDIO_EXPORT int soundio_effects_processor_load_params(struct SoundIoEffectsProcessor *processor, const char *filename);

#endif // SOUNDIO_SOUNDIO_EFFECTS_H
