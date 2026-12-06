#ifndef __AUDIO_ACOUSTICS_H__
#define __AUDIO_ACOUSTICS_H__

#include <stdbool.h>
#include <stdint.h>
#include "audio.h"
#include "../utils/bvh.h"

#define AUDIO_MAX_ACOUSTIC_REFLECTIONS 32

typedef struct
{
	float pathLength; // Total source-to-surface-to-listener distance in world units.
	float delayDistance; // Excess over the direct path, used to time the reflection.
	float gain;
	float bandGain[3]; // Low-, mid-, and high-frequency pressure gains.
	vec3 arrivalDirection; // World-space direction from listener toward the reflecting surface.
	vec3 reflectionPoints[2]; // Ordered source-to-listener bounce points.
	uint32_t bounceCount;
} AudioAcousticReflection_t;

typedef struct
{
	vec3 source, listener;
	// 1 for clear line of sight; blocked paths retain low-level transmission.
	float directGain;
	float lateReverbStartDistance;
	float lateReverbDecaySeconds;
	float lateReverbGain;
	uint32_t reflectionCount;
	AudioAcousticReflection_t reflections[AUDIO_MAX_ACOUSTIC_REFLECTIONS];
} AudioAcousticResponse_t;

typedef struct
{
	uint32_t channel;
	uint32_t generation;
} AudioAcousticHandle_t;

// Builds first- and second-order specular paths from immovable OBB surfaces, excluding endpoint bodies from obstruction rays.
bool Audio_BuildAcousticResponse(BVH_t *bvh, EntityList_t *entityList, vec3 source, vec3 listener, const RigidBody_t *sourceBody, const RigidBody_t *listenerBody, float maxPathLength, AudioAcousticResponse_t *response);
// Builds a response off the audio callback and plays the sample with its direct path and reflections.
uint32_t Audio_PlaySampleAcoustic(Sample_t *sample, bool looping, float volume, vec3 source, vec3 listener, BVH_t *bvh, EntityList_t *entityList, const RigidBody_t *sourceBody, const RigidBody_t *listenerBody, AudioAcousticResponse_t *responseOut);
// Tracked playback provides a generation-safe handle for subsequent acoustic updates.
AudioAcousticHandle_t Audio_PlaySampleAcousticTracked(Sample_t *sample, bool looping, float volume, vec3 source, vec3 listener, BVH_t *bvh, EntityList_t *entityList, const RigidBody_t *sourceBody, const RigidBody_t *listenerBody, AudioAcousticResponse_t *responseOut);
// Rebuilds off the audio callback and queues the response for the matching playback instance.
bool Audio_UpdateSampleAcoustic(AudioAcousticHandle_t handle, vec3 source, vec3 listener, BVH_t *bvh, EntityList_t *entityList, const RigidBody_t *sourceBody, const RigidBody_t *listenerBody, AudioAcousticResponse_t *responseOut);
bool Audio_IsAcousticHandleActive(AudioAcousticHandle_t handle);

#endif
