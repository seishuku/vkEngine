#include <limits.h>
#include <math.h>
#include <string.h>
#include "../math/math.h"
#include "acoustic_mixer.h"

#define MAX_ACOUSTIC_DELAY_SAMPLES ACOUSTIC_MIXER_MAX_DELAY_SAMPLES
#define AUDIO_LATE_REVERB_DAMPING 0.5f
#define AUDIO_LATE_REVERB_TAIL_QUIET_SAMPLES ACOUSTIC_MIXER_MAX_DELAY_SAMPLES
#define AUDIO_LATE_REVERB_TAIL_MAX_MULTIPLIER 2
#define AUDIO_LATE_REVERB_SILENCE_THRESHOLD 0.5f
#define AUDIO_LATE_REVERB_DIFFUSER_COEFFICIENT 0.6f
#define AUDIO_MAX_HRTF_REFLECTIONS 4
#define AUDIO_REFLECTION_LOW_PASS_ALPHA 0.0634f
#define AUDIO_REFLECTION_HIGH_PASS_ALPHA 0.4076f

static const size_t lateReverbDelaySamples[ACOUSTIC_MIXER_LATE_REVERB_LINES]={ 1423, 1559, 1747, 1999 };
static const size_t lateReverbDiffuserDelaySamples[ACOUSTIC_MIXER_LATE_REVERB_LINES][ACOUSTIC_MIXER_DIFFUSER_STAGES]=
{
	{ 149, 211 },
	{ 173, 239 },
	{ 199, 263 },
	{ 223, 293 }
};
static const float lateReverbLeftPan[ACOUSTIC_MIXER_LATE_REVERB_LINES]={ 0.924f, 0.383f, 0.831f, 0.556f };
static const float lateReverbRightPan[ACOUSTIC_MIXER_LATE_REVERB_LINES]={ 0.383f, 0.924f, 0.556f, 0.831f };

void AcousticMixer_Reset(AcousticMixerState_t *mixer)
{
	memset(mixer, 0, sizeof(*mixer));
	mixer->directGain=1.0f;
}

void AcousticMixer_Configure(AcousticMixerState_t *mixer, const AudioAcousticResponse_t *response, const matrix listenerModelView)
{
	mixer->directGain=clampf(response->directGain, 0.0f, 1.0f);
	mixer->reflectionCount=0;
	mixer->maxReflectionDelay=0;

	memset(mixer->reflections, 0, sizeof(mixer->reflections));

	for(uint32_t i=0;i<response->reflectionCount&&mixer->reflectionCount<AUDIO_MAX_ACOUSTIC_REFLECTIONS;i++)
	{
		const AudioAcousticReflection_t *reflection=&response->reflections[i];

		const float delayFloat=reflection->delayDistance*(float)AUDIO_SAMPLE_RATE/(343.0f*WORLD_SCALE);

		if(!isfinite(delayFloat)||delayFloat<0.0f||delayFloat>(float)MAX_ACOUSTIC_DELAY_SAMPLES)
			continue;

		vec3 localDirection=Matrix3x3MultVec3(reflection->arrivalDirection, listenerModelView);
		Vec3_Normalize(&localDirection);

		const float pan=clampf(localDirection.x, -1.0f, 1.0f);
		const size_t delaySamples=(size_t)(delayFloat+0.5f);
		const uint32_t path=mixer->reflectionCount++;

		mixer->reflections[path].delaySamples=delaySamples;
		mixer->reflections[path].gain=clampf(reflection->gain, 0.0f, 1.0f);
		mixer->reflections[path].bandGain[0]=clampf(reflection->bandGain[0], 0.0f, 1.0f);
		mixer->reflections[path].bandGain[1]=clampf(reflection->bandGain[1], 0.0f, 1.0f);
		mixer->reflections[path].bandGain[2]=clampf(reflection->bandGain[2], 0.0f, 1.0f);
		mixer->reflections[path].arrivalDirection=reflection->arrivalDirection;
		mixer->reflections[path].leftPan=sqrtf(0.5f*(1.0f-pan));
		mixer->reflections[path].rightPan=sqrtf(0.5f*(1.0f+pan));

		if(delaySamples>mixer->maxReflectionDelay)
			mixer->maxReflectionDelay=delaySamples;
	}

	for(uint32_t selected=0;selected<AUDIO_MAX_HRTF_REFLECTIONS;selected++)
	{
		uint32_t strongest=mixer->reflectionCount;

		for(uint32_t path=0;path<mixer->reflectionCount;path++)
		{
			if(!mixer->reflections[path].hrtf&&(strongest==mixer->reflectionCount||mixer->reflections[path].gain>mixer->reflections[strongest].gain))
				strongest=path;
		}

		if(strongest==mixer->reflectionCount||mixer->reflections[strongest].gain<=0.0f)
			break;

		mixer->reflections[strongest].hrtf=true;
	}

	const float decaySamplesFloat=response->lateReverbDecaySeconds*(float)AUDIO_SAMPLE_RATE;
	const float startDelayFloat=response->lateReverbStartDistance*(float)AUDIO_SAMPLE_RATE/(343.0f*WORLD_SCALE);

	if(isfinite(decaySamplesFloat)&&isfinite(startDelayFloat)&&decaySamplesFloat>0.0f&&startDelayFloat>=0.0f&&response->lateReverbGain>0.0f)
	{
		mixer->lateReverbDecaySamples=(size_t)fminf(decaySamplesFloat, (float)MAX_ACOUSTIC_DELAY_SAMPLES);
		mixer->lateReverbStartDelay=(size_t)fminf(startDelayFloat, (float)MAX_ACOUSTIC_DELAY_SAMPLES);
		mixer->lateReverbGain=clampf(response->lateReverbGain, 0.0f, 1.0f);
		mixer->lateReverbInputGain=1.0f;
		mixer->lateReverbFinished=false;

		for(uint32_t line=0;line<ACOUSTIC_MIXER_LATE_REVERB_LINES;line++)
		{
			const float delaySeconds=(float)lateReverbDelaySamples[line]/(float)AUDIO_SAMPLE_RATE;
			mixer->lateReverbFeedback[line]=powf(10.0f, -3.0f*delaySeconds/response->lateReverbDecaySeconds);
		}
	}
	else
		mixer->lateReverbInputGain=0.0f;
}

float AcousticMixer_GetDirectGain(const AcousticMixerState_t *mixer)
{
	return mixer->directGain;
}

bool AcousticMixer_TailComplete(const AcousticMixerState_t *mixer, const uint64_t elapsedSamples, const size_t sampleLength)
{
	const bool reflectionsComplete=mixer->reflectionCount==0||elapsedSamples>=(uint64_t)sampleLength+mixer->maxReflectionDelay;
	const bool reverbComplete=mixer->lateReverbGain<=0.0f||mixer->lateReverbFinished;

	return reflectionsComplete&&reverbComplete;
}

float AcousticMixer_FilterReflectionBands(const float input, float *lowState, float *belowHighState, const float bandGain[3])
{
	*lowState+=AUDIO_REFLECTION_LOW_PASS_ALPHA*(input-*lowState);
	*belowHighState+=AUDIO_REFLECTION_HIGH_PASS_ALPHA*(input-*belowHighState);

	const float low=*lowState;
	const float mid=*belowHighState-*lowState;
	const float high=input-*belowHighState;

	return low*bandGain[0]+mid*bandGain[1]+high*bandGain[2];
}

static int16_t ClampOutputSample(const int32_t sample)
{
	if(sample<INT16_MIN)
		return INT16_MIN;

	if(sample>INT16_MAX)
		return INT16_MAX;

	return (int16_t)sample;
}

static void MixHRTFReflections(AcousticMixerState_t *mixer, const Sample_t *sample, const bool looping, const float volume, int16_t *output, const size_t length, const uint64_t playbackTime, AcousticMixerHRTFCallback_t hrtfCallback)
{
	if(hrtfCallback==NULL)
		return;

	for(uint32_t path=0;path<mixer->reflectionCount;path++)
	{
		if(mixer->reflections[path].hrtf)
			hrtfCallback(sample, looping, volume, &mixer->reflections[path], output, length, playbackTime);
	}
}

void AcousticMixer_MixReflections(AcousticMixerState_t *mixer, const Sample_t *sample, const bool looping, const float volume, int16_t *output, const size_t length, const uint64_t playbackTime, AcousticMixerHRTFCallback_t hrtfCallback)
{
	if(mixer->reflectionCount==0||sample==NULL||sample->length==0)
		return;

	for(size_t i=0;i<length;i++)
	{
		const uint64_t sampleTime=playbackTime+i;

		for(uint32_t path=0;path<mixer->reflectionCount;path++)
		{
			AcousticMixerReflection_t *reflection=&mixer->reflections[path];

			if(reflection->hrtf||sampleTime<reflection->delaySamples)
				continue;

			uint64_t sourceIndex=sampleTime-reflection->delaySamples;

			if(looping)
				sourceIndex%=sample->length;
			else if(sourceIndex>=sample->length)
				continue;

			const float filtered=AcousticMixer_FilterReflectionBands((float)sample->data[sourceIndex], &reflection->filterLow[0], &reflection->filterBelowHigh[0], reflection->bandGain);

			const int32_t left=(int32_t)(filtered*volume*reflection->leftPan);
			const int32_t right=(int32_t)(filtered*volume*reflection->rightPan);

			const size_t outputIndex=2*i;

			output[outputIndex+0]=ClampOutputSample((int32_t)output[outputIndex+0]+left);
			output[outputIndex+1]=ClampOutputSample((int32_t)output[outputIndex+1]+right);
		}
	}

	MixHRTFReflections(mixer, sample, looping, volume, output, length, playbackTime, hrtfCallback);
}

static float DiffuseLateReverbInput(AcousticMixerState_t *mixer, const uint32_t line, float input)
{
	for(uint32_t stage=0;stage<ACOUSTIC_MIXER_DIFFUSER_STAGES;stage++)
	{
		const size_t delay=lateReverbDiffuserDelaySamples[line][stage];
		const size_t position=mixer->diffuserPosition[line][stage];
		const float delayed=mixer->diffuserBuffer[line][stage][position];
		const float output=delayed-AUDIO_LATE_REVERB_DIFFUSER_COEFFICIENT*input;

		mixer->diffuserBuffer[line][stage][position]=input+AUDIO_LATE_REVERB_DIFFUSER_COEFFICIENT*output;
		mixer->diffuserPosition[line][stage]=(position+1)%delay;
		input=output;
	}

	return input;
}

void AcousticMixer_MixLateReverb(AcousticMixerState_t *mixer, const Sample_t *sample, const bool looping, const float volume, int16_t *output, const size_t length, const uint64_t playbackTime)
{
	if(mixer->lateReverbGain<=0.0f||mixer->lateReverbFinished||sample==NULL||sample->length==0)
		return;

	for(size_t i=0;i<length;i++)
	{
		if(mixer->lateReverbFinished)
			break;

		const uint64_t sampleTime=playbackTime+i;

		if(sampleTime<mixer->lateReverbStartDelay)
			continue;

		const uint64_t lateTime=sampleTime-mixer->lateReverbStartDelay;
		float input=0.0f;

		if(looping)
			input=(float)sample->data[lateTime%sample->length];
		else if(lateTime<sample->length)
			input=(float)sample->data[lateTime];

		float delayed[ACOUSTIC_MIXER_LATE_REVERB_LINES];
		float damped[ACOUSTIC_MIXER_LATE_REVERB_LINES];

		for(uint32_t line=0;line<ACOUSTIC_MIXER_LATE_REVERB_LINES;line++)
		{
			const size_t position=mixer->lateReverbPosition[line];

			delayed[line]=mixer->lateReverbBuffer[line][position];
			damped[line]=(1.0f-AUDIO_LATE_REVERB_DAMPING)*delayed[line]+AUDIO_LATE_REVERB_DAMPING*mixer->lateReverbDamping[line];

			mixer->lateReverbDamping[line]=damped[line];
		}

		const float feedback[ACOUSTIC_MIXER_LATE_REVERB_LINES]=
		{
			0.5f*(damped[0]+damped[1]+damped[2]+damped[3]),
			0.5f*(damped[0]-damped[1]+damped[2]-damped[3]),
			0.5f*(damped[0]+damped[1]-damped[2]-damped[3]),
			0.5f*(damped[0]-damped[1]-damped[2]+damped[3])
		};

		float left=0.0f, right=0.0f;

		for(uint32_t line=0;line<ACOUSTIC_MIXER_LATE_REVERB_LINES;line++)
		{
			const size_t delay=lateReverbDelaySamples[line];
			const size_t position=mixer->lateReverbPosition[line];

			const float diffusedInput=DiffuseLateReverbInput(mixer, line, input*0.5f*mixer->lateReverbInputGain);

			mixer->lateReverbBuffer[line][position]=diffusedInput+feedback[line]*mixer->lateReverbFeedback[line];
			mixer->lateReverbPosition[line]=(position+1)%delay;

			left+=damped[line]*lateReverbLeftPan[line];
			right+=damped[line]*lateReverbRightPan[line];
		}

		if(!looping&&lateTime>=(uint64_t)sample->length)
		{
			bool quiet=true;

			for(uint32_t line=0;line<ACOUSTIC_MIXER_LATE_REVERB_LINES;line++)
			{
				if(damped[line]>AUDIO_LATE_REVERB_SILENCE_THRESHOLD||damped[line]<-AUDIO_LATE_REVERB_SILENCE_THRESHOLD)
				{
					quiet=false;
					break;
				}
			}

			mixer->lateReverbTailSamples++;

			if(quiet)
				mixer->lateReverbQuietSamples++;
			else
				mixer->lateReverbQuietSamples=0;

			if(mixer->lateReverbQuietSamples>=AUDIO_LATE_REVERB_TAIL_QUIET_SAMPLES||mixer->lateReverbTailSamples>=mixer->lateReverbDecaySamples*AUDIO_LATE_REVERB_TAIL_MAX_MULTIPLIER)
				mixer->lateReverbFinished=true;
		}

		const float gain=volume*mixer->lateReverbGain*0.5f;
		const size_t outputIndex=2*i;

		output[outputIndex+0]=ClampOutputSample((int32_t)output[outputIndex+0]+(int32_t)(left*gain));
		output[outputIndex+1]=ClampOutputSample((int32_t)output[outputIndex+1]+(int32_t)(right*gain));
	}
}
