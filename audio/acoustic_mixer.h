#ifndef __AUDIO_ACOUSTIC_MIXER_H__
#define __AUDIO_ACOUSTIC_MIXER_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "acoustics.h"

#define ACOUSTIC_MIXER_LATE_REVERB_LINES 4
#define ACOUSTIC_MIXER_MAX_DELAY_SAMPLES (AUDIO_SAMPLE_RATE*2)
#define ACOUSTIC_MIXER_DIFFUSER_STAGES 2
#define ACOUSTIC_MIXER_DIFFUSER_MAX_DELAY_SAMPLES 293

typedef struct
{
	size_t delaySamples;
	float gain;
	float bandGain[3];
	float leftPan, rightPan;
	vec3 arrivalDirection;
	float filterLow[2], filterBelowHigh[2];
	bool hrtf;
} AcousticMixerReflection_t;

typedef struct
{
	float directGain;
	uint32_t reflectionCount;
	size_t maxReflectionDelay;
	AcousticMixerReflection_t reflections[AUDIO_MAX_ACOUSTIC_REFLECTIONS];

	size_t lateReverbStartDelay;
	size_t lateReverbDecaySamples;
	size_t lateReverbPosition[ACOUSTIC_MIXER_LATE_REVERB_LINES];
	float lateReverbGain;
	float lateReverbInputGain;
	float lateReverbFeedback[ACOUSTIC_MIXER_LATE_REVERB_LINES];
	float lateReverbDamping[ACOUSTIC_MIXER_LATE_REVERB_LINES];
	size_t lateReverbTailSamples;
	size_t lateReverbQuietSamples;
	bool lateReverbFinished;
	float lateReverbBuffer[ACOUSTIC_MIXER_LATE_REVERB_LINES][ACOUSTIC_MIXER_MAX_DELAY_SAMPLES];

	size_t diffuserPosition[ACOUSTIC_MIXER_LATE_REVERB_LINES][ACOUSTIC_MIXER_DIFFUSER_STAGES];
	float diffuserBuffer[ACOUSTIC_MIXER_LATE_REVERB_LINES][ACOUSTIC_MIXER_DIFFUSER_STAGES][ACOUSTIC_MIXER_DIFFUSER_MAX_DELAY_SAMPLES];
} AcousticMixerState_t;

typedef void (*AcousticMixerHRTFCallback_t)(const Sample_t *sample, bool looping, float volume, AcousticMixerReflection_t *reflection, int16_t *output, size_t length, uint64_t playbackTime);

void AcousticMixer_Reset(AcousticMixerState_t *mixer);
void AcousticMixer_Configure(AcousticMixerState_t *mixer, const AudioAcousticResponse_t *response, matrix listenerModelView);
float AcousticMixer_GetDirectGain(const AcousticMixerState_t *mixer);
bool AcousticMixer_TailComplete(const AcousticMixerState_t *mixer, uint64_t elapsedSamples, size_t sampleLength);
float AcousticMixer_FilterReflectionBands(float input, float *lowState, float *belowHighState, const float bandGain[3]);
void AcousticMixer_MixReflections(AcousticMixerState_t *mixer, const Sample_t *sample, bool looping, float volume, int16_t *output, size_t length, uint64_t playbackTime, AcousticMixerHRTFCallback_t hrtfCallback);
void AcousticMixer_MixLateReverb(AcousticMixerState_t *mixer, const Sample_t *sample, bool looping, float volume, int16_t *output, size_t length, uint64_t playbackTime);

#endif
