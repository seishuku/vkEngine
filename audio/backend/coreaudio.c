#include <stdint.h>
#include <stdbool.h>
#include <AudioToolbox/AudioToolbox.h>
#include "../../system/system.h"
#include "../audio.h"

static AudioUnit unit=NULL;

static OSStatus Render(void *ref, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus, UInt32 frames, AudioBufferList *io)
{
	int16_t *out=(int16_t *)io->mBuffers[0].mData;

	while(frames)
	{
		UInt32 n=frames>MAX_AUDIO_SAMPLES?MAX_AUDIO_SAMPLES:frames;
		Audio_FillBuffer(out, n);
		out+=n*2;
		frames-=n;
	}

	return noErr;
}

bool AudioCoreAudio_Init(void)
{
	AudioComponentDescription desc=
	{
		.componentType=kAudioUnitType_Output,
		.componentSubType=kAudioUnitSubType_DefaultOutput,
		.componentManufacturer=kAudioUnitManufacturer_Apple,
	};
	AudioComponent component=AudioComponentFindNext(NULL, &desc);

	if(!component||AudioComponentInstanceNew(component, &unit)!=noErr)
		return false;

	AudioStreamBasicDescription format=
	{
		.mSampleRate=AUDIO_SAMPLE_RATE,
		.mFormatID=kAudioFormatLinearPCM,
		.mFormatFlags=kAudioFormatFlagIsSignedInteger|kAudioFormatFlagIsPacked,
		.mBytesPerPacket=4,
		.mFramesPerPacket=1,
		.mBytesPerFrame=4,
		.mChannelsPerFrame=2,
		.mBitsPerChannel=16,
	};
	AURenderCallbackStruct callback={ .inputProc=Render };

	if(AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format, sizeof(format))!=noErr||
		AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback, sizeof(callback))!=noErr||
		AudioUnitInitialize(unit)!=noErr||
		AudioOutputUnitStart(unit)!=noErr)
	{
		AudioComponentInstanceDispose(unit);
		unit=NULL;
		return false;
	}

	return true;
}

void AudioCoreAudio_Destroy(void)
{
	if(!unit)
		return;

	AudioOutputUnitStop(unit);
	AudioUnitUninitialize(unit);
	AudioComponentInstanceDispose(unit);
	unit=NULL;
}
