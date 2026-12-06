#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <float.h>
#include <memory.h>
#include "../system/system.h"
#include "../system/threads.h"
#include "../math/math.h"
#include "../camera/camera.h"
#include "../utils/spatialhash.h"
#include "qoa.h"
#include "dsp.h"
#include "audio.h"
#include "acoustics.h"
#include "acoustic_mixer.h"

float audioTime=0.0;

// HRIR sphere model and audio samples
typedef struct
{
	vec3 vertex;
	float left[MAX_HRIR_SAMPLES], right[MAX_HRIR_SAMPLES];
} HRIR_Vertex_t;

struct
{
	uint32_t magic;
	uint32_t sampleRate;
	uint32_t sampleLength;
	uint32_t numVertex;
	uint32_t numIndex;
	uint32_t *indices;
	HRIR_Vertex_t *vertices;
} HRIRSphere;

// Hann window FIR, initialized with audio system
static float hannWindow[MAX_HRIR_SAMPLES]={ 0 };

#define MAX_CHANNELS 128
#define AUDIO_ACOUSTIC_UPDATE_QUEUE_SIZE 32

typedef struct
{
	Sample_t *sample;
	size_t position;
	bool looping;

	float volume;
	float directGain;
	uint32_t generation;
	uint64_t elapsedSamples;
	bool tailComplete;
	AcousticMixerState_t acoustics;

	vec3 xyz;

	int16_t FIRKernel[2*MAX_HRIR_SAMPLES];
} Channel_t;

typedef struct
{
	uint32_t channel;
	uint32_t generation;
	AudioAcousticResponse_t response;
} AcousticUpdate_t;

static Channel_t channels[MAX_CHANNELS];
static uint32_t channelGenerations[MAX_CHANNELS];
static uint32_t activeChannelGenerations[MAX_CHANNELS];
static AcousticUpdate_t acousticUpdateQueue[AUDIO_ACOUSTIC_UPDATE_QUEUE_SIZE];
static uint32_t acousticUpdateReadIndex=0;
static uint32_t acousticUpdateWriteIndex=0;
static mtx_t acousticMutex;
static bool acousticMutexInitialized=false;

// Temp audio buffers for HRTF convolve
static int16_t preConvolve[MAX_AUDIO_SAMPLES+(MAX_HRIR_SAMPLES*2)];
static int16_t postConvole[2*(MAX_AUDIO_SAMPLES+MAX_HRIR_SAMPLES)];
static int16_t reflectionFIRKernel[2*MAX_HRIR_SAMPLES];

// Streaming audio
static struct
{
	int16_t buffer[MAX_STREAM_SAMPLES*2];

	struct
	{
		bool playing;
		float volume;
		void (*streamCallback)(void *buffer, size_t length);
	} stream[MAX_AUDIO_STREAMS];
} streamBuffer;

static matrix listenerModelView=
{
	.x={ 1.0f, 0.0f, 0.0f, 0.0f },
	.y={ 0.0f, 1.0f, 0.0f, 0.0f },
	.z={ 0.0f, 0.0f, 1.0f, 0.0f },
	.w={ 0.0f, 0.0f, 0.0f, 1.0f }
};

static vec3 listenerPosition={ 0.0f, 0.0f, 0.0f };
static float listenerRadius=500.0f;

void Audio_SetListenerModelView(matrix modelView)
{
	listenerModelView=modelView;
}

void Audio_SetListenerPosition(vec3 position)
{
	listenerPosition=position;
}

static inline int32_t bitwiseClamp32(int32_t x, int32_t min, int32_t max)
{
	const int32_t y=max^((x^max)&-(x<max));
	return y^((y^min)&-(y<min));
}

static vec2 CalculateBarycentric(const vec3 p, const vec3 a, const vec3 b, const vec3 c)
{
	const vec3 ab=Vec3_Subv(b, a), ac=Vec3_Subv(c, a), ap=Vec3_Subv(p, a);

	const float d00=Vec3_Dot(ab, ab);
	const float d01=Vec3_Dot(ab, ac);
	const float d11=Vec3_Dot(ac, ac);
	const float d20=Vec3_Dot(ap, ab);
	const float d21=Vec3_Dot(ap, ac);
	const float invDenom=1.0f/(d00*d11-d01*d01);

	return Vec2((d11*d20-d01*d21)*invDenom, (d00*d21-d01*d20)*invDenom);
}

bool PushPoint(const vec3 point, const uint32_t index);

static vec3 *HRIRTriangleCentroids=NULL;

static void BuildTriangleCentroids(void)
{
    const uint32_t numTriangles=HRIRSphere.numIndex/3;
    HRIRTriangleCentroids=Zone_Malloc(zone, numTriangles*sizeof(vec3));

    for(uint32_t i=0;i<numTriangles;i++)
    {
        vec3 a=HRIRSphere.vertices[HRIRSphere.indices[i*3+0]].vertex;
        vec3 b=HRIRSphere.vertices[HRIRSphere.indices[i*3+1]].vertex;
        vec3 c=HRIRSphere.vertices[HRIRSphere.indices[i*3+2]].vertex;

        // Average and project back onto unit sphere
        vec3 centroid=Vec3_Muls(Vec3_Addv(a, Vec3_Addv(b, c)), 1.0f/3.0f);
        Vec3_Normalize(&centroid);
        HRIRTriangleCentroids[i]=centroid;
    }
}

// HRIR samples are taken as float, but interpolated output is int16.
// TODO: More optimization?
static void HRIRInterpolateDirection(const vec3 direction, const float falloffDist, int16_t *FIRKernel)
{
	vec3 localPosition=Matrix3x3MultVec3(direction, listenerModelView);
	Vec3_Normalize(&localPosition);

	// Find the closest triangle centroid to the local position
	int triangleIndex=-1;
	float bestDot=-FLT_MAX;
	uint32_t numTriangles=HRIRSphere.numIndex/3;

	for(uint32_t i=0;i<numTriangles;i++)
	{
		float d=Vec3_Dot(HRIRTriangleCentroids[i], localPosition);

		if(d>bestDot)
		{
			bestDot=d;
			triangleIndex=(int)i;
		}
	}

	if(triangleIndex<0||(3*triangleIndex)>=HRIRSphere.numIndex)
		return;

	// Debugging, push the point into a list to visualize which triangle is being used for interpolation
	// PushPoint(localPosition, triangleIndex);

	// Calculate the barycentric coordinates and use them to interpolate the HRIR samples.
	const HRIR_Vertex_t *v0=&HRIRSphere.vertices[HRIRSphere.indices[3*triangleIndex+0]];
	const HRIR_Vertex_t *v1=&HRIRSphere.vertices[HRIRSphere.indices[3*triangleIndex+1]];
	const HRIR_Vertex_t *v2=&HRIRSphere.vertices[HRIRSphere.indices[3*triangleIndex+2]];
	const vec2 g=CalculateBarycentric(localPosition, v0->vertex, v1->vertex, v2->vertex);

	vec3 coords=Vec3(fmaxf(0.0f, g.x), fmaxf(0.0f, g.y), fmaxf(0.0f, 1.0f-g.x-g.y));
	const float sum=coords.x+coords.y+coords.z;

	if(sum>FLT_EPSILON)
	{
		const float invSum=1.0f/sum;
		coords=Vec3_Muls(coords, invSum);
	}
	else
		coords=Vec3(1.0f, 0.0f, 0.0f);

	for(uint32_t i=0;i<HRIRSphere.sampleLength;i++)
	{
		const vec3 left=Vec3(v0->left[i], v1->left[i], v2->left[i]);
		const vec3 right=Vec3(v0->right[i], v1->right[i], v2->right[i]);
		const float gain=4.0f;
		const float final=falloffDist*gain*hannWindow[i];

		// Output reversed kernel
		const uint32_t rev=HRIRSphere.sampleLength-1-i;
		FIRKernel[2*rev+0]=(int16_t)clampf(final*Vec3_Dot(left, coords)*INT16_MAX, INT16_MIN, INT16_MAX);
		FIRKernel[2*rev+1]=(int16_t)clampf(final*Vec3_Dot(right, coords)*INT16_MAX, INT16_MIN, INT16_MAX);
	}
}

static void HRIRInterpolate(vec3 xyz, int16_t *FIRKernel)
{
	const vec3 relPosition=Vec3_Subv(xyz, listenerPosition);
	const float falloffDist=fmaxf(0.0f, 1.0f-Vec3_Length(Vec3_Muls(relPosition, 1.0f/listenerRadius)));
	HRIRInterpolateDirection(relPosition, falloffDist, FIRKernel);
}

// Integer audio convolution, kernel must be reversed
static void Convolve(const int16_t *restrict input, int16_t *restrict output, const size_t length, const int16_t *restrict kernel, const size_t kernelLength)
{
	int16_t *outputPtr=output;

	for(size_t i=0;i<length;i++)
	{
		const int16_t *inputPtr=&input[i+kernelLength];
		const int16_t *kernelPtr=kernel;

		int32_t sumL=1<<14;
		int32_t sumR=1<<14;

		for(size_t j=0;j<kernelLength;j++)
		{
			sumL+=(int32_t)(*kernelPtr++)*(int32_t)(*inputPtr);
			sumR+=(int32_t)(*kernelPtr++)*(int32_t)(*inputPtr);
			inputPtr++;
		}

		*outputPtr++=(int16_t)(bitwiseClamp32(sumL, -0x40000000, 0x3FFFFFFF)>>15);
		*outputPtr++=(int16_t)(bitwiseClamp32(sumR, -0x40000000, 0x3FFFFFFF)>>15);
	}
}

// Additively mix source into destination
static void MixAudio(int16_t *restrict dst, const int16_t *restrict src, const size_t length, const float volume)
{
	if(volume==0)
		return;

	size_t i=0;
	for(;i+1<length;i+=2)
	{
		const int16_t src0=*src++, src1=*src++, src2=*src++, src3=*src++;
		const int16_t dst0=dst[0], dst1=dst[1], dst2=dst[2], dst3=dst[3];

		*dst++=bitwiseClamp32(src0*volume+dst0, INT16_MIN, INT16_MAX);
		*dst++=bitwiseClamp32(src1*volume+dst1, INT16_MIN, INT16_MAX);
		*dst++=bitwiseClamp32(src2*volume+dst2, INT16_MIN, INT16_MAX);
		*dst++=bitwiseClamp32(src3*volume+dst3, INT16_MIN, INT16_MAX);
	}

	if(i<length)
	{
		const int16_t srcL=*src++, srcR=*src;
		const int16_t dstL=dst[0], dstR=dst[1];

		dst[0]=bitwiseClamp32(srcL*volume+dstL, INT16_MIN, INT16_MAX);
		dst[1]=bitwiseClamp32(srcR*volume+dstR, INT16_MIN, INT16_MAX);
	}
}

static void MixHRTFReflection(const Sample_t *sample, const bool looping, const float volume, AcousticMixerReflection_t *reflection, int16_t *output, const size_t length, const uint64_t playbackTime)
{
	const size_t outputOffset=playbackTime<reflection->delaySamples?(size_t)(reflection->delaySamples-playbackTime):0;
	if(outputOffset>=length)
		return;

	uint64_t sourceIndex=playbackTime+outputOffset-reflection->delaySamples;
	if(!looping&&sourceIndex>=sample->length)
		return;

	const size_t kernelLength=HRIRSphere.sampleLength;
	if(kernelLength==0)
		return;

	HRIRInterpolateDirection(reflection->arrivalDirection, 1.0f, reflectionFIRKernel);
	for(size_t blockOffset=0;blockOffset<length-outputOffset;)
	{
		size_t blockLength=length-outputOffset-blockOffset;
		if(blockLength>MAX_AUDIO_SAMPLES)
			blockLength=MAX_AUDIO_SAMPLES;
		const size_t inputLength=blockLength+2*kernelLength;
		memset(preConvolve, 0, sizeof(preConvolve));

		for(size_t i=0;i<inputLength;i++)
		{
			uint64_t sampleIndex=sourceIndex+i;
			if(looping)
				sampleIndex%=sample->length;
			else if(sampleIndex>=sample->length)
				continue;

			preConvolve[i]=sample->data[sampleIndex];
		}

		Convolve(preConvolve, postConvole, blockLength, reflectionFIRKernel, kernelLength);
		for(size_t i=0;i<blockLength;i++)
		{
			const size_t outputIndex=2*(outputOffset+blockOffset+i);
			const float left=AcousticMixer_FilterReflectionBands((float)postConvole[2*i],
			                                                     &reflection->filterLow[0],
			                                                     &reflection->filterBelowHigh[0],
			                                                     reflection->bandGain);
			const float right=AcousticMixer_FilterReflectionBands((float)postConvole[2*i+1],
			                                                      &reflection->filterLow[1],
			                                                      &reflection->filterBelowHigh[1],
			                                                      reflection->bandGain);
			output[outputIndex+0]=(int16_t)bitwiseClamp32((int32_t)output[outputIndex+0]+(int32_t)(left*volume), INT16_MIN, INT16_MAX);
			output[outputIndex+1]=(int16_t)bitwiseClamp32((int32_t)output[outputIndex+1]+(int32_t)(right*volume), INT16_MIN, INT16_MAX);
		}

		sourceIndex+=blockLength;
		blockOffset+=blockLength;
	}
}

static void ApplyPendingAcousticUpdates(void)
{
	if(!acousticMutexInitialized||mtx_trylock(&acousticMutex)!=thrd_success)
		return;

	while(acousticUpdateReadIndex!=acousticUpdateWriteIndex)
	{
		const AcousticUpdate_t *update=&acousticUpdateQueue[acousticUpdateReadIndex];
		if(update->channel<MAX_CHANNELS&&
		   channels[update->channel].sample!=NULL&&
		   channels[update->channel].generation==update->generation)
		{
			channels[update->channel].xyz=update->response.source;
			AcousticMixer_Configure(&channels[update->channel].acoustics, &update->response, listenerModelView);
		}

		acousticUpdateReadIndex=(acousticUpdateReadIndex+1)%AUDIO_ACOUSTIC_UPDATE_QUEUE_SIZE;
	}

	mtx_unlock(&acousticMutex);
}

static bool QueueAcousticUpdate(const AudioAcousticHandle_t handle, const AudioAcousticResponse_t *response)
{
	if(!acousticMutexInitialized||mtx_lock(&acousticMutex)!=thrd_success)
	{
		DBGPRINTF(DEBUG_ERROR, "Audio: Failed to lock acoustic update queue.\n");
		return false;
	}

	const uint32_t nextWriteIndex=(acousticUpdateWriteIndex+1)%AUDIO_ACOUSTIC_UPDATE_QUEUE_SIZE;
	if(nextWriteIndex==acousticUpdateReadIndex)
	{
		mtx_unlock(&acousticMutex);
		return false;
	}

	acousticUpdateQueue[acousticUpdateWriteIndex].channel=handle.channel;
	acousticUpdateQueue[acousticUpdateWriteIndex].generation=handle.generation;
	acousticUpdateQueue[acousticUpdateWriteIndex].response=*response;
	acousticUpdateWriteIndex=nextWriteIndex;
	mtx_unlock(&acousticMutex);
	return true;
}

volatile uint32_t activeChannels=0;

// Callback function for when audio driver needs more data.
void Audio_FillBuffer(void *buffer, uint32_t length)
{
	activeChannels=0;

	const double startTime=GetClock();
	ApplyPendingAcousticUpdates();

	// Get pointer to output buffer.
	int16_t *out=(int16_t *)buffer;

	// Clear the output buffer, so we don't get annoying repeating samples.
	memset(out, 0, sizeof(int16_t)*length*2);

	for(uint32_t i=0;i<MAX_CHANNELS;i++)
	{
		// Quality of life pointer to current mixing channel.
		Channel_t *channel=&channels[i];

		// If the channel is empty, skip on the to next.
		if(channel->sample==NULL)
			continue;

		if(channel->tailComplete)
		{
			if(mtx_trylock(&acousticMutex)==thrd_success)
			{
				activeChannelGenerations[i]=0;
				memset(channel, 0, sizeof(Channel_t));
				mtx_unlock(&acousticMutex);
			}

			continue;
		}

		// Calculate listening distance early out
		const vec3 relPosition=Vec3_Subv(channel->xyz, listenerPosition);
		const float distSq=Vec3_Dot(relPosition, relPosition);
		const bool inRange=distSq<(listenerRadius*listenerRadius);

		if(inRange&&channel->position<channel->sample->length)
		{
			// Interpolate HRIR samples that are closest to the sound's position.
			HRIRInterpolate(channel->xyz, channel->FIRKernel);

			size_t remainingData=channel->sample->length-channel->position;
			if(remainingData>length)
				remainingData=length;

			size_t toFill=channel->sample->length-channel->position;
			if(toFill>=(MAX_AUDIO_SAMPLES+HRIRSphere.sampleLength))
				toFill=(MAX_AUDIO_SAMPLES+HRIRSphere.sampleLength);
			else if(toFill>=channel->sample->length)
				toFill=channel->sample->length;

			memset(preConvolve, 0, sizeof(preConvolve));
			memcpy(preConvolve, &channel->sample->data[channel->position], sizeof(int16_t)*toFill);

			Convolve(preConvolve, postConvole, remainingData, channel->FIRKernel, HRIRSphere.sampleLength);
			MixAudio(out, postConvole, remainingData, channel->volume*AcousticMixer_GetDirectGain(&channel->acoustics));
			channel->position+=remainingData;
		}
		else if(!inRange&&channel->position<channel->sample->length)
		{
			channel->position=channel->sample->length;
		}

		AcousticMixer_MixReflections(&channel->acoustics,
		                             channel->sample,
		                             channel->looping,
		                             channel->volume,
		                             out,
		                             length,
		                             channel->elapsedSamples,
		                             MixHRTFReflection);
		AcousticMixer_MixLateReverb(&channel->acoustics,
		                            channel->sample,
		                            channel->looping,
		                            channel->volume,
		                            out,
		                            length,
		                            channel->elapsedSamples);
		channel->elapsedSamples+=length;

		if(channel->position>=channel->sample->length)
		{
			if(channel->looping)
				channel->position=0;
			else if(AcousticMixer_TailComplete(&channel->acoustics, channel->elapsedSamples, channel->sample->length))
			{
				if(mtx_trylock(&acousticMutex)==thrd_success)
				{
					activeChannelGenerations[i]=0;
					memset(channel, 0, sizeof(Channel_t));
					mtx_unlock(&acousticMutex);
				}
				else
					channel->tailComplete=true;
			}
		}

		activeChannels++;
	}

	DSP_Process(out, length);

	for(uint32_t i=0;i<MAX_AUDIO_STREAMS;i++)
	{
		if(streamBuffer.stream[i].playing)
		{
			// If there's an assigned callback, call it to load more audio data
			if(streamBuffer.stream[i].streamCallback)
			{
				memset(streamBuffer.buffer, 0, sizeof(int16_t)*length*2);
				streamBuffer.stream[i].streamCallback(streamBuffer.buffer, length);
				MixAudio(out, streamBuffer.buffer, length, streamBuffer.stream[i].volume);
			}
		}
	}

	audioTime=(float)(GetClock()-startTime);

	DBGPRINTF(DEBUG_INFO, "Active channels: %u          \r", activeChannels);
}

static uint32_t Audio_PlaySampleWithResponse(Sample_t *sample, const bool looping, const float volume, const vec3 position, const AudioAcousticResponse_t *response, uint32_t *generationOut)
{
	if(!acousticMutexInitialized||mtx_lock(&acousticMutex)!=thrd_success)
	{
		DBGPRINTF(DEBUG_ERROR, "Audio: Failed to lock channel state.\n");
		return UINT32_MAX;
	}

	int32_t index;

	// Look for an empty sound channel slot.
	for(index=0;index<MAX_CHANNELS;index++)
	{
		// If it's either done playing or is still the initial zero.
		if(channels[index].sample==NULL)
			break;
	}

	// return if there aren't any channels available.
	if(index>=MAX_CHANNELS)
	{
		mtx_unlock(&acousticMutex);
		return UINT32_MAX;
	}

	Channel_t *channel=&channels[index];
	uint32_t generation=channelGenerations[index]+1;
	if(generation==0)
		generation=1;
	channelGenerations[index]=generation;
	memset(channel, 0, sizeof(*channel));
	channel->sample=sample;
	channel->looping=looping;
	channel->generation=generation;
	channel->volume=clampf(volume, 0.0f, 1.0f);
	channel->xyz=position;
	AcousticMixer_Reset(&channel->acoustics);

	if(response)
		AcousticMixer_Configure(&channel->acoustics, response, listenerModelView);

	activeChannelGenerations[index]=generation;
	mtx_unlock(&acousticMutex);
	if(generationOut)
		*generationOut=generation;

	return index;
}

// Add a sound to first open channel.
uint32_t Audio_PlaySample(Sample_t *sample, const bool looping, const float volume, vec3 position)
{
	return Audio_PlaySampleWithResponse(sample, looping, volume, position, NULL, NULL);
}

static uint32_t Audio_PlaySampleAcousticInternal(Sample_t *sample, const bool looping, const float volume, const vec3 source, const vec3 listener, BVH_t *bvh, EntityList_t *entityList, const RigidBody_t *sourceBody, const RigidBody_t *listenerBody, AudioAcousticResponse_t *responseOut, uint32_t *generationOut)
{
	AudioAcousticResponse_t response;
	if(!Audio_BuildAcousticResponse(bvh, entityList, source, listener, sourceBody, listenerBody, 2.0f*listenerRadius, &response))
	{
		DBGPRINTF(DEBUG_ERROR, "Audio: Failed to build acoustic response.\n");
		return UINT32_MAX;
	}

	if(responseOut)
		*responseOut=response;

	return Audio_PlaySampleWithResponse(sample, looping, volume, source, &response, generationOut);
}

uint32_t Audio_PlaySampleAcoustic(Sample_t *sample, const bool looping, const float volume, const vec3 source, const vec3 listener, BVH_t *bvh, EntityList_t *entityList, const RigidBody_t *sourceBody, const RigidBody_t *listenerBody, AudioAcousticResponse_t *responseOut)
{
	return Audio_PlaySampleAcousticInternal(sample, looping, volume, source, listener, bvh, entityList, sourceBody, listenerBody, responseOut, NULL);
}

AudioAcousticHandle_t Audio_PlaySampleAcousticTracked(Sample_t *sample, const bool looping, const float volume, const vec3 source, const vec3 listener, BVH_t *bvh, EntityList_t *entityList, const RigidBody_t *sourceBody, const RigidBody_t *listenerBody, AudioAcousticResponse_t *responseOut)
{
	AudioAcousticHandle_t handle={ .channel=UINT32_MAX, .generation=0 };
	uint32_t generation=0;
	const uint32_t channel=Audio_PlaySampleAcousticInternal(sample, looping, volume, source, listener, bvh, entityList, sourceBody, listenerBody, responseOut, &generation);
	if(channel!=UINT32_MAX)
	{
		handle.channel=channel;
		handle.generation=generation;
	}

	return handle;
}

bool Audio_UpdateSampleAcoustic(const AudioAcousticHandle_t handle, const vec3 source, const vec3 listener, BVH_t *bvh, EntityList_t *entityList, const RigidBody_t *sourceBody, const RigidBody_t *listenerBody, AudioAcousticResponse_t *responseOut)
{
	if(handle.channel>=MAX_CHANNELS||handle.generation==0)
		return false;

	AudioAcousticResponse_t response;
	if(!Audio_BuildAcousticResponse(bvh, entityList, source, listener, sourceBody, listenerBody, 2.0f*listenerRadius, &response))
	{
		DBGPRINTF(DEBUG_ERROR, "Audio: Failed to rebuild acoustic response.\n");
		return false;
	}

	if(responseOut)
		*responseOut=response;

	if(!QueueAcousticUpdate(handle, &response))
	{
		DBGPRINTF(DEBUG_WARNING, "Audio: Acoustic update queue is full.\n");
		return false;
	}

	return true;
}

bool Audio_IsAcousticHandleActive(const AudioAcousticHandle_t handle)
{
	if(handle.channel>=MAX_CHANNELS||handle.generation==0)
		return false;

	if(!acousticMutexInitialized||mtx_lock(&acousticMutex)!=thrd_success)
	{
		DBGPRINTF(DEBUG_ERROR, "Audio: Failed to lock acoustic handle state.\n");
		return false;
	}

	const bool active=activeChannelGenerations[handle.channel]==handle.generation;
	mtx_unlock(&acousticMutex);
	return active;
}

void Audio_UpdateXYZPosition(uint32_t slot, vec3 position)
{
	if(slot>=MAX_CHANNELS)
		return;

	channels[slot].xyz=position;
}

void Audio_StopSample(uint32_t slot)
{
	if(slot>=MAX_CHANNELS||!channels[slot].sample)
		return;

	// Set the position to the end and allow the callback to resolve the removal
	channels[slot].position=channels[slot].sample->length-1;
	channels[slot].looping=false;
}

bool Audio_SetStreamCallback(uint32_t stream, void (*streamCallback)(void *buffer, size_t length))
{
	if(stream>=MAX_AUDIO_STREAMS)
		return false;

	streamBuffer.stream[stream].streamCallback=streamCallback;

	return true;
}

bool Audio_SetStreamVolume(uint32_t stream, const float volume)
{
	if(stream>=MAX_AUDIO_STREAMS)
		return false;

	streamBuffer.stream[stream].volume=clampf(volume, 0.0f, 1.0f);

	return true;
}

bool Audio_StartStream(uint32_t stream)
{
	if(stream>=MAX_AUDIO_STREAMS)
		return false;

	streamBuffer.stream[stream].playing=true;

	return true;
}

bool Audio_StopStream(uint32_t stream)
{
	if(stream>=MAX_AUDIO_STREAMS)
		return false;

	streamBuffer.stream[stream].playing=false;

	return true;
}

static bool HRIR_Init(void)
{
	const uint32_t HRIR_MAGIC='H'|'R'<<8|'I'<<16|'R'<<24;
	FILE *stream=NULL;

	stream=fopen("assets/hrir_full.bin", "rb");

	if(!stream)
		return false;

	if(fread(&HRIRSphere, sizeof(uint32_t), 5, stream)!=5)
	{
		fclose(stream);
		return false;
	}

	if(HRIRSphere.magic!=HRIR_MAGIC)
	{
		fclose(stream);
		return false;
	}

	if(HRIRSphere.sampleLength>MAX_HRIR_SAMPLES)
	{
		fclose(stream);
		return false;
	}

	HRIRSphere.indices=(uint32_t *)Zone_Malloc(zone, sizeof(uint32_t)*HRIRSphere.numIndex);

	if(HRIRSphere.indices==NULL)
	{
		fclose(stream);
		return false;
	}

	fread(HRIRSphere.indices, sizeof(uint32_t), HRIRSphere.numIndex, stream);

	HRIRSphere.vertices=(HRIR_Vertex_t *)Zone_Malloc(zone, sizeof(HRIR_Vertex_t)*HRIRSphere.numVertex);

	if(HRIRSphere.vertices==NULL)
	{
		Zone_Free(zone, HRIRSphere.indices);
		fclose(stream);
		return false;
	}

	memset(HRIRSphere.vertices, 0, sizeof(HRIR_Vertex_t)*HRIRSphere.numVertex);

	for(uint32_t i=0;i<HRIRSphere.numVertex;i++)
	{
		if(fread(&HRIRSphere.vertices[i].vertex, sizeof(vec3), 1, stream)!=1)
		{
			Zone_Free(zone, HRIRSphere.vertices);
			Zone_Free(zone, HRIRSphere.indices);
			fclose(stream);
			return false;
		}

		// TODO: I'm not sure which is correct, the math in the interpolation function seems correct, but resulting audio is channel swapped.
		// TODO: Figure out if this is a problem in this program or in the HRIR sphere builder.
		if(fread(HRIRSphere.vertices[i].right, sizeof(float), HRIRSphere.sampleLength, stream)!=HRIRSphere.sampleLength)
		{
			Zone_Free(zone, HRIRSphere.vertices);
			Zone_Free(zone, HRIRSphere.indices);
			fclose(stream);
			return false;
		}

		if(fread(HRIRSphere.vertices[i].left, sizeof(float), HRIRSphere.sampleLength, stream)!=HRIRSphere.sampleLength)
		{
			Zone_Free(zone, HRIRSphere.vertices);
			Zone_Free(zone, HRIRSphere.indices);
			fclose(stream);
			return false;
		}
	}

	fclose(stream);

	for(uint32_t i=0;i<HRIRSphere.sampleLength;i++)
		hannWindow[i]=0.5f*(0.5f-cosf(2.0f*PI*(float)i/(HRIRSphere.sampleLength-1)));

	BuildTriangleCentroids();

	return true;
}

int Audio_Init(void)
{
	// Clear out mixing channels
	memset(channels, 0, sizeof(Channel_t)*MAX_CHANNELS);

	// Clear out stream buffer
	memset(&streamBuffer, 0, sizeof(streamBuffer));

	if(!HRIR_Init())
	{
		DBGPRINTF(DEBUG_ERROR, "Audio: HRIR failed to initialize.\n");
		return false;
	}

	if(!DSP_Init())
	{
		DBGPRINTF(DEBUG_ERROR, "Audio: DSP failed to initialize.\n");
		return false;
	}

	if(mtx_init(&acousticMutex, mtx_plain)!=thrd_success)
	{
		DBGPRINTF(DEBUG_ERROR, "Audio: Failed to initialize acoustic mutex.\n");
		return false;
	}

	acousticMutexInitialized=true;
	memset(activeChannelGenerations, 0, sizeof(activeChannelGenerations));
	acousticUpdateReadIndex=0;
	acousticUpdateWriteIndex=0;

#ifdef ANDROID
	if(!AudioAndroid_Init())
#elif WIN32
	if(!AudioWASAPI_Init())
#elif LINUX
	if(!AudioPipeWire_Init())
#endif
	{
		DBGPRINTF(DEBUG_ERROR, "Audio backend init failed.\n");
		mtx_destroy(&acousticMutex);
		acousticMutexInitialized=false;
		return false;
	}

	return true;
}

void Audio_Destroy(void)
{
	// Destroy backend
#ifdef ANDROID
	AudioAndroid_Destroy();
#elif WIN32
	AudioWASAPI_Destroy();
#elif LINUX
	AudioPipeWire_Destroy();
#endif

	if(acousticMutexInitialized)
	{
		mtx_destroy(&acousticMutex);
		acousticMutexInitialized=false;
	}

	// Clean up HRIR data
	Zone_Free(zone, HRIRSphere.indices);
	Zone_Free(zone, HRIRSphere.vertices);
	Zone_Free(zone, HRIRTriangleCentroids);
}

static int32_t FloatToPcm16(double value)
{
	if(value!=value)
		return 0;

	if(value>1.0)
		value=1.0;
	else if(value<-1.0)
		value=-1.0;

	return (int32_t)(value*INT16_MAX);
}

static int32_t ReadPcm24(const uint8_t *sample)
{
	uint32_t raw=(uint32_t)sample[0]|((uint32_t)sample[1]<<8)|((uint32_t)sample[2]<<16);
	int32_t value=(raw&0x800000)?(int32_t)raw-0x1000000:(int32_t)raw;

	return value>=0?value/256:(int32_t)(-((-(int64_t)value+255)/256));
}

// Simple resample and conversion function to the audio engine's common format (48KHz/16bit).
// Based off of what id Software used in Quake, seems to work well enough.
static int16_t *ConvertAndResample(const void *in, const uint32_t numSamples, const bool isFloat, const uint32_t sampleRate, const uint8_t bitsPerSample, const uint8_t channels)
{
	if(in==NULL||sampleRate==0||(channels!=1&&channels!=2))
		return NULL;

	if((isFloat&&(bitsPerSample!=32&&bitsPerSample!=64))||
	   (!isFloat&&(bitsPerSample!=8&&bitsPerSample!=16&&bitsPerSample!=24&&bitsPerSample!=32)))
		return NULL;

	const uint64_t outCount64=(uint64_t)numSamples*AUDIO_SAMPLE_RATE/sampleRate;

	if(outCount64==0||outCount64>UINT32_MAX||outCount64>SIZE_MAX/(sizeof(int16_t)*channels))
		return NULL;

	const size_t outCount=(size_t)outCount64;
	const uint8_t *inputBytes=(const uint8_t *)in;
	int16_t *out=(int16_t *)Zone_Malloc(zone, sizeof(int16_t)*outCount*channels);

	if(out==NULL)
		return NULL;

	for(size_t i=0;i<outCount;i++)
	{
		const uint32_t srcSample=(uint32_t)((uint64_t)i*sampleRate/AUDIO_SAMPLE_RATE);
		const size_t frameOffset=(size_t)srcSample*channels;
		int32_t sampleL=0, sampleR=0;

		// Input conversion/resample
		if(!isFloat)
		{
			if(bitsPerSample==32) // 32bit signed integer PCM
			{
				if(channels==2)
				{
					sampleL=((int32_t *)in)[frameOffset+0]>>16;
					sampleR=((int32_t *)in)[frameOffset+1]>>16;
				}
				else if(channels==1)
					sampleL=((int32_t *)in)[srcSample]>>16;
			}
			else if(bitsPerSample==24) // 24bit signed integer PCM
			{
				const size_t sampleOffset=frameOffset*3;

				if(channels==2)
				{
					sampleL=ReadPcm24(inputBytes+sampleOffset);
					sampleR=ReadPcm24(inputBytes+sampleOffset+3);
				}
				else if(channels==1)
					sampleL=ReadPcm24(inputBytes+sampleOffset);
			}
			else if(bitsPerSample==16) // 16bit signed integer PCM
			{
				if(channels==2)
				{
					sampleL=((int16_t *)in)[frameOffset+0];
					sampleR=((int16_t *)in)[frameOffset+1];
				}
				else if(channels==1)
					sampleL=((int16_t *)in)[srcSample];
			}
			else if(bitsPerSample==8) // 8bit unsigned integer PCM
			{
				if(channels==2)
				{
					sampleL=((int32_t)inputBytes[frameOffset+0]-128)*256;
					sampleR=((int32_t)inputBytes[frameOffset+1]-128)*256;
				}
				else if(channels==1)
					sampleL=((int32_t)inputBytes[srcSample]-128)*256;
			}
		}
		else
		{
			if(bitsPerSample==64) // 64bit float
			{
				if(channels==2)
				{
					sampleL=FloatToPcm16(((double *)in)[frameOffset+0]);
					sampleR=FloatToPcm16(((double *)in)[frameOffset+1]);
				}
				else
					sampleL=FloatToPcm16(((double *)in)[srcSample]);
			}
			else if(bitsPerSample==32) // 32bit float
			{
				if(channels==2)
				{
					sampleL=FloatToPcm16(((float *)in)[frameOffset+0]);
					sampleR=FloatToPcm16(((float *)in)[frameOffset+1]);
				}
				else
					sampleL=FloatToPcm16(((float *)in)[srcSample]);
			}
		}

		// Output (16bit signed int)
		if(channels==2)
		{
			out[2*i+0]=(int16_t)sampleL;
			out[2*i+1]=(int16_t)sampleR;
		}
		else if(channels==1)
			out[i]=(int16_t)sampleL;
	}

	return out;
}

bool Audio_LoadStatic(const char *filename, Sample_t *sample)
{
	const char *extension=strrchr(filename, '.');
	uint32_t numSamples=0, sampleRate=0, bitsPerSample=0, channels=0;
	bool isFloat=false;
	uint8_t *buffer=NULL;

	if(extension!=NULL)
	{
		if(!strcmp(extension, ".wav"))
		{
			WaveFormat_t format={ 0 };
			buffer=(uint8_t *)WavRead(filename, &format, &numSamples);

			if(buffer==NULL)
			{
				DBGPRINTF(DEBUG_ERROR, "Unable to load file %s.\n", filename);
				return false;
			}

			if(format.formatTag==WAVE_FORMAT_IEEE_FLOAT)
				isFloat=true;
			else
				isFloat=false;

			sampleRate=format.samplesPerSec;
			bitsPerSample=format.bitsPerSample;
			channels=format.channels;
		}
		else if(!strcmp(extension, ".qoa"))
		{
			QOA_Desc_t qoa;
			FILE *stream=NULL;

			if((stream=fopen(filename, "rb"))==NULL)
				return false;

			// Seek to end of file to get file size, rescaling to align to 32 bit
			fseek(stream, 0, SEEK_END);

			int32_t size=ftell(stream);

			if(size==-1)
			{
				fclose(stream);
				return false;
			}

			fseek(stream, 0, SEEK_SET);

			uint8_t *data=(uint8_t *)Zone_Malloc(zone, size);

			if(data==NULL)
			{
				DBGPRINTF(DEBUG_ERROR, "Unable to allocate memory for file %s.\n", filename);
				fclose(stream);
				return false;
			}

			if(fread(data, 1, size, stream)!=size)
			{
				DBGPRINTF(DEBUG_ERROR, "Size read does not match for file %s.\n", filename);
				Zone_Free(zone, data);
				fclose(stream);
				return false;
			}

			fclose(stream);

			buffer=(uint8_t *)QOA_Decode(data, size, &qoa);

			if(buffer==NULL)
			{
				DBGPRINTF(DEBUG_ERROR, "QOA decode for file %s failed.\n", filename);
				Zone_Free(zone, data);
				return false;
			}

			Zone_Free(zone, data);

			if(qoa.channels>2)
			{
				DBGPRINTF(DEBUG_ERROR, "QOA too many channels (%d) for file %s.\n", qoa.channels, filename);
				Zone_Free(zone, buffer);
				return false;
			}

			isFloat=false;
			numSamples=qoa.numSamples;
			sampleRate=qoa.sampleRate;
			bitsPerSample=16;
			channels=qoa.channels;
		}
		else
			return false;
	}

	// Covert to match primary buffer sampling rate
#ifdef _DEBUG
	DBGPRINTF(DEBUG_INFO, "Converting %s wave format from %dHz/%dbit to %d/16bit.\n", filename, sampleRate, bitsPerSample, AUDIO_SAMPLE_RATE);
#endif

	int16_t *resampledAndConverted=ConvertAndResample(buffer, numSamples, isFloat, sampleRate, bitsPerSample, channels);

	if(resampledAndConverted==NULL)
	{
		DBGPRINTF(DEBUG_ERROR, "Unable to resample/convert buffer for file %s.\n", filename);
		Zone_Free(zone, buffer);
		return false;
	}

	Zone_Free(zone, buffer);

	sample->data=resampledAndConverted;

	sample->length=(uint32_t)((uint64_t)numSamples*AUDIO_SAMPLE_RATE/sampleRate);
	sample->channels=(uint8_t)channels;

	return true;
}
