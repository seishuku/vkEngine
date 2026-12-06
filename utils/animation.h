#ifndef __ANIMATION_H__
#define __ANIMATION_H__

#include <stdint.h>
#include <stdbool.h>
#include "../math/math.h"
#include "../vulkan/vulkan.h"
#include "../model/bmodel.h"
#include "../model/banim.h"

#define ANIM_MAX_ANIMATORS		512
#define ANIM_MAX_BONE			128
#define ANIM_MAX_PALETTE		(ANIM_MAX_ANIMATORS*32)
#define ANIM_MAX_POSTPOSE_PROC	8
#define ANIM_MAX_FRAME_EVENT	8
#define ANIM_MAX_BONE_QUERY		8

// Crossfade time in seconds when the clip changes
#define ANIM_BLEND_TIME			0.2f

typedef struct Animator_s Animator_t;

typedef void (*AnimatorCallback_t)(Animator_t *animator, void *userData);
typedef void (*AnimatorPostPoseFunc_t)(Animator_t *animator, BAnim_BoneFrame_t *pose, float dt, void *userData);

struct Animator_s
{
	bool active;

	const BModel_t *model;
	const BAnim_t *clip;

	float time;
	float speed;
	bool loop;
	bool playing;

	float blendTime, blendDuration;
	bool hasPose;
	BAnim_BoneFrame_t lastPose[ANIM_MAX_BONE];
	BAnim_BoneFrame_t fromPose[ANIM_MAX_BONE];

	AnimatorCallback_t onFinish;
	void *onFinishUserData;
	bool finished;

	uint32_t numOnFrameEvent;
	struct
	{
		uint32_t frame;
		AnimatorCallback_t callback;
		void *userData;
	} onFrameEvent[ANIM_MAX_FRAME_EVENT];

	uint32_t numPostPose;
	struct
	{
		AnimatorPostPoseFunc_t callback;
		void *userData;
	} postPose[ANIM_MAX_POSTPOSE_PROC];

	uint32_t paletteOffset;
};

typedef struct
{
	Animator_t animators[ANIM_MAX_ANIMATORS];

	uint32_t freeList[ANIM_MAX_ANIMATORS];
	uint32_t freeCount;
	uint32_t highWater;

	BAnim_BoneFrame_t pose[ANIM_MAX_BONE];
	matrix world[ANIM_MAX_BONE];

	struct
	{
		VkuBuffer_t paletteBuffer;
		matrix *palette;
	} perFrame[VKU_MAX_FRAME_COUNT];
} AnimationSystem_t;

bool Animation_Init(AnimationSystem_t *system);
void Animation_Destroy(AnimationSystem_t *system);

uint32_t Animation_Create(AnimationSystem_t *system, const BModel_t *model, const BAnim_t *clip);
void Animation_Free(AnimationSystem_t *system, uint32_t handle);
void Animation_Clear(AnimationSystem_t *system);
Animator_t *Animation_Get(AnimationSystem_t *system, uint32_t handle);

void Animator_Play(Animator_t *animator, const BAnim_t *clip, bool loop);
void Animator_Stop(Animator_t *animator);
void Animator_SetOnFinish(Animator_t *animator, AnimatorCallback_t callback, void *userData);

void Animator_AddOnFrame(Animator_t *animator, uint32_t frame, AnimatorCallback_t callback, void *userData);
void Animator_ClearOnFrame(Animator_t *animator);

void Animator_AddPostPose(Animator_t *animator, AnimatorPostPoseFunc_t callback, void *userData);
void Animator_ClearPostPose(Animator_t *animator);

void Animation_Update(AnimationSystem_t *system, float dt, uint32_t frameIndex);

// Bone query helper for finding a bone's position and orientation in world space after animation update
// Usage:
// 1. Fill in AnimatorHelper_Bone_t.boneName for each bone you want to query,
//    and set AnimatorHelper_Bone_t.modelToWorld and AnimatorHelper_Bone_t.modelOrientation to
//    the model's current world transform and orientation before calling Animation_Update.
//    Assign the AnimatorHelper_FindBonePosition function to the animator's post pose callback list before calling Animation_Update.
// 2. Call Animation_Update.
// 3. After Animation_Update, the AnimatorHelper_Bone_t.position and AnimatorHelper_Bone_t.orientation fields
//    will contain the bone's position and orientation in world space, and AnimatorHelper_Bone_t.found will
//    indicate whether the bone was found in the model.
typedef struct
{
    const char *boneName;	// Bone name to query after animation update

	matrix modelToWorld;	// Refresh before Animation_Update each frame
	vec4 modelOrientation;	// Refresh before Animation_Update each frame

	vec3 position;			// Output bone position in world space
	vec4 orientation;		// Output bone orientation
    bool found;				// Output bone found in model and position/orientation is valid
} AnimatorHelper_Bone_t;

// Userdata for AnimatorHelper_FindBonePosition
typedef struct
{
	uint32_t numBoneQuery;
	AnimatorHelper_Bone_t boneQuery[ANIM_MAX_BONE_QUERY];
} AnimatorHelper_BoneQuery_t;

void AnimatorHelper_FindBonePosition(Animator_t *animator, BAnim_BoneFrame_t *pose, float dt, void *userData);

#endif
