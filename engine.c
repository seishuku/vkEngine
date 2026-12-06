#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <float.h>
#include "audio/audio.h"
#include "audio/acoustics.h"
#include "audio/music.h"
#include "audio/sfx.h"
#include "camera/camera.h"
#include "console/console.h"
#include "font/font.h"
#include "game/asteroids.h"
#include "game/character.h"
#include "game/enemy.h"
#include "image/image.h"
#include "input/input.h"
#include "lights/lights.h"
#include "math/math.h"
#include "model/banim.h"
#include "model/bmodel.h"
#include "network/client_network.h"
#include "network/network.h"
#include "perframe.h"
#include "physics/particle.h"
#include "physics/physics.h"
#include "pipelines/composite.h"
#include "pipelines/cube.h"
#include "pipelines/lighting.h"
#include "pipelines/line.h"
#include "pipelines/linegraph.h"
#include "pipelines/shadow.h"
#include "pipelines/skybox.h"
#include "pipelines/sphere.h"
#include "pipelines/triangle.h"
#include "pipelines/volume.h"
#include "system/system.h"
#include "system/threads.h"
#include "ui/ui.h"
#include "utils/animation.h"
#include "utils/bvh.h"
#include "utils/entitylist.h"
#include "utils/event.h"
#include "utils/ik.h"
#include "utils/list.h"
#include "utils/loadingscreen.h"
#include "utils/precorder.h"
#include "vr/vr.h"
#include "vulkan/vulkan.h"
#include "assetmanager.h"

#include "assembly.h"

extern bool isDone;

// VR context (if running in VR mode)
XruContext_t xrContext;

// Vulkan instance handle and context structs
VkInstance vkInstance;
VkuContext_t vkContext;

// Per-frame data
PerFrame_t perFrame[FRAMES_IN_FLIGHT];

// Camera data
Camera_t camera;
frustum cameraFrustum;

// extern timing data from system main
extern float fps, fTimeStep, fTime, audioTime;

float physicsTime=0.0f;

#define PHYSICS_TIMESTEP (1.0f/240.0f)
#define PHYSICS_MAX_STEPS 8

// Main particle system struct
ParticleSystem_t particleSystem;

// Particle system emitters as rigid bodies with life and ID hashmap
#define MAX_EMITTERS 1000
typedef struct
{
	RigidBody_t body;
	uint32_t emitterID, entityID;
	float life;
} PhyParticleEmitter_t;

PhyParticleEmitter_t emitters[MAX_EMITTERS]={ 0 };

BVH_t bvh;

LoadingScreen_t loadingScreen;

// Vulkan swapchain helper struct
VkuSwapchain_t swapchain;

// Per-eye color/depth buffers and Framebuffers objects
VkuImage_t colorImage[2];
VkuImage_t depthImage[2];
VkFramebuffer framebuffer[2];

Lights_t lights;
uint32_t lightTest1=UINT32_MAX;
uint32_t lightTest2=UINT32_MAX;
uint32_t lightBall=UINT32_MAX;

EntityList_t entityList;

AnimationSystem_t animationSystem;

Character_t character;
uint32_t characterEntityID=UINT32_MAX;
uint32_t characterAnimID=UINT32_MAX;
IK_t characterIK;

// Thread stuff
typedef struct
{
	uint32_t index, eye;
	struct
	{
		VkDescriptorPool descriptorPool[2];
		VkCommandPool commandPool[2];
		VkCommandBuffer secCommandBuffer[2];
	} perFrame[VKU_MAX_FRAME_COUNT];
} ThreadData_t;

#define NUM_THREADS 2
ThreadData_t threadData[NUM_THREADS];
ThreadWorker_t thread[NUM_THREADS], threadPhysics;

ThreadBarrier_t threadBarrier;
ThreadBarrier_t physicsThreadBarrier;
typedef struct
{
	uint32_t index;
	float deltaTime;
	bool playAcousticTest;
} PhysicsJob_t;
static PhysicsJob_t physicsJob;

#define MAX_TRACKED_ACOUSTIC_SAMPLES 128
#define ACOUSTIC_LISTENER_REFRESH_INTERVAL 0.1
#define ACOUSTIC_PERIODIC_REFRESH_INTERVAL 0.5
#define ACOUSTIC_LISTENER_MOVE_THRESHOLD_SQUARED 0.25f

typedef struct
{
	bool active;
	AudioAcousticHandle_t handle;
	vec3 source;
	vec3 sourceOffset;
	const RigidBody_t *sourceBody;
	double nextRefreshAt;
	double nextPeriodicRefreshAt;
	vec3 lastSource;
	vec3 lastListener;
} TrackedAcousticSample_t;

static AudioAcousticHandle_t acousticDebugHandle={ .channel=UINT32_MAX, .generation=0 };
static TrackedAcousticSample_t trackedAcousticSamples[MAX_TRACKED_ACOUSTIC_SAMPLES];
//////

// UI Stuff
Font_t font;
UI_t UI;

uint32_t volumeID=UINT32_MAX;
uint32_t cursorID=UINT32_MAX;
uint32_t colorShiftID=UINT32_MAX;
uint32_t consoleBackground=UINT32_MAX;
uint32_t currentTrack=UINT32_MAX;
uint32_t windowID=UINT32_MAX;
uint32_t thirdPersonID=UINT32_MAX;
uint32_t playerHealthID=UINT32_MAX;

#ifdef ANDROID
uint32_t leftThumbstickID=UINT32_MAX;
uint32_t rightThumbstickID=UINT32_MAX;
#endif
//////

float playerHealth=100.0f;

Console_t console;

bool isControlPressed=false;

bool pausePhysics=false;

Camera_t enemy[NUM_ENEMY];
Enemy_t enemyAI[NUM_ENEMY];

static const RigidBody_t *GetAcousticListenerBody(void)
{
	if(camera.mode==CAMERA_MODE_CHARACTER)
		return camera.orbitDistance<=1.0e-3f?&character.body:NULL;

	return &camera.body;
}

static void TrackAcousticSample(const AudioAcousticHandle_t handle, Sample_t *sample, const vec3 source, const RigidBody_t *sourceBody, const vec3 listener)
{
	if(handle.channel==UINT32_MAX||sample==NULL||sample->length==0)
		return;

	const double now=GetClock();
	TrackedAcousticSample_t *tracked=NULL;

	for(uint32_t i=0;i<MAX_TRACKED_ACOUSTIC_SAMPLES;i++)
	{
		if(trackedAcousticSamples[i].active&&!Audio_IsAcousticHandleActive(trackedAcousticSamples[i].handle))
			trackedAcousticSamples[i].active=false;

		if(!trackedAcousticSamples[i].active)
		{
			tracked=&trackedAcousticSamples[i];
			break;
		}
	}

	if(tracked==NULL)
	{
		DBGPRINTF(DEBUG_WARNING, "Audio: No free acoustic tracking slots.\n");
		return;
	}

	*tracked=(TrackedAcousticSample_t)
	{
		.active=true,
		.handle=handle,
		.source=source,
		.sourceOffset=sourceBody?QuatRotate(QuatInverse(sourceBody->orientation), Vec3_Subv(source, sourceBody->position)):Vec3b(0.0f),
		.sourceBody=sourceBody,
		.nextRefreshAt=now+ACOUSTIC_LISTENER_REFRESH_INTERVAL,
		.nextPeriodicRefreshAt=now+ACOUSTIC_PERIODIC_REFRESH_INTERVAL,
		.lastSource=source,
		.lastListener=listener
	};
}

static const RigidBody_t *GetTrackedAcousticSourceBody(const RigidBody_t *sourceBody)
{
	if(sourceBody==NULL)
		return NULL;

	for(uint32_t i=0;i<entityList.entityCount;i++)
	{
		if(entityList.entities[i].body==sourceBody&&!entityList.entities[i].remove)
			return sourceBody;
	}

	return NULL;
}

static void UpdateTrackedAcousticSamples(const vec3 listener)
{
	const double now=GetClock();

	for(uint32_t i=0;i<MAX_TRACKED_ACOUSTIC_SAMPLES;i++)
	{
		TrackedAcousticSample_t *tracked=&trackedAcousticSamples[i];

		if(!tracked->active)
			continue;

		if(!Audio_IsAcousticHandleActive(tracked->handle))
		{
			tracked->active=false;
			continue;
		}

		if(now<tracked->nextRefreshAt)
			continue;

		tracked->nextRefreshAt=now+ACOUSTIC_LISTENER_REFRESH_INTERVAL;

		const RigidBody_t *sourceBody=GetTrackedAcousticSourceBody(tracked->sourceBody);

		if(sourceBody)
			tracked->source=Vec3_Addv(sourceBody->position, QuatRotate(sourceBody->orientation, tracked->sourceOffset));

		const vec3 sourceDelta=Vec3_Subv(tracked->source, tracked->lastSource);
		const float sourceMoveSquared=Vec3_Dot(sourceDelta, sourceDelta);
		const vec3 listenerDelta=Vec3_Subv(listener, tracked->lastListener);
		const float listenerMoveSquared=Vec3_Dot(listenerDelta, listenerDelta);

		if(sourceMoveSquared<ACOUSTIC_LISTENER_MOVE_THRESHOLD_SQUARED&&listenerMoveSquared<ACOUSTIC_LISTENER_MOVE_THRESHOLD_SQUARED&&now<tracked->nextPeriodicRefreshAt)
			continue;

		AudioAcousticResponse_t response;
		Audio_UpdateSampleAcoustic(tracked->handle, tracked->source, listener, &bvh, &entityList, sourceBody, GetAcousticListenerBody(), &response);

		tracked->lastSource=tracked->source;
		tracked->lastListener=listener;
		tracked->nextPeriodicRefreshAt=now+ACOUSTIC_PERIODIC_REFRESH_INTERVAL;
	}
}

static void PlayAcousticSample(Sample_t *sample, const vec3 source, const RigidBody_t *sourceBody)
{
	AudioAcousticResponse_t response;
	const vec3 listener=camera.body.position;
	const AudioAcousticHandle_t handle=Audio_PlaySampleAcousticTracked(sample, false, 1.0f, source, listener, &bvh, &entityList, sourceBody, GetAcousticListenerBody(), &response);

	if(handle.channel==UINT32_MAX)
		return;

	TrackAcousticSample(handle, sample, source, sourceBody, listener);
}

uint32_t fighterTexture[NUM_ENEMY+1]={ 0 };
int32_t enemyView=-1;
uint32_t playerID=UINT32_MAX;

LineGraph_t frameTimes, audioTimes, physicsTimes;

#define MAX_POINTS 10000
struct
{
	vec3 point;
	uint32_t index;
} points[MAX_POINTS];

uint32_t numPoints=0;

bool pointMutexInit=false;
mtx_t pointMutex;

bool PushPoint(const vec3 point, const uint32_t index)
{
	if(!pointMutexInit)
	{
		if(mtx_init(&pointMutex, mtx_plain)!=thrd_success)
			return false;

		pointMutexInit=true;
	}

	mtx_lock(&pointMutex);

	if(numPoints>=MAX_POINTS)
	{
		mtx_unlock(&pointMutex);
		return false;
	}

	points[numPoints].point=point;
	points[numPoints].index=index;
	numPoints++;

	mtx_unlock(&pointMutex);

	return true;
}

bool PopPoint(vec3 *point, uint32_t *index)
{
	if(!pointMutexInit)
	{
		if(mtx_init(&pointMutex, mtx_plain)!=thrd_success)
			return false;

		pointMutexInit=true;
	}

	mtx_lock(&pointMutex);

	if(numPoints==0)
	{
		mtx_unlock(&pointMutex);
		return false;
	}

	numPoints--;
	*point=points[numPoints].point;
	*index=points[numPoints].index;

	mtx_unlock(&pointMutex);

	return true;
}

void RecreateSwapchain(void);
bool CreateFramebuffers(uint32_t eye);

matrix CubeTransform(const RigidBody_t *body)
{
	matrix local=MatrixScalev(body->size);
	local=MatrixMult(local, QuatToMatrix(body->orientation));
	return MatrixMult(local, MatrixTranslatev(body->position));
}

matrix SphereTransform(const RigidBody_t *body)
{
	matrix local=MatrixScale(body->radius, body->radius, body->radius);
	local=MatrixMult(local, QuatToMatrix(body->orientation));
	return MatrixMult(local, MatrixTranslatev(body->position));
}

matrix AsteroidTransform(const RigidBody_t *body)
{
	const float radiusScale=body->radius*0.666667f;

	matrix local=MatrixScale(radiusScale, radiusScale, radiusScale);
	local=MatrixMult(local, QuatToMatrix(body->orientation));
	return MatrixMult(local, MatrixTranslatev(body->position));
}

matrix FighterTransform(const RigidBody_t *body)
{
	const float scale=(1.0f/AssetManager_GetAsset(assets, MODEL_FIGHTER)->model.radius)*body->radius;

	matrix local=MatrixScale(scale, scale, scale);
	local=MatrixMult(local, MatrixRotate(PI/2.0f, 0.0f, 1.0f, 0.0));
	local=MatrixMult(local, MatrixTranslatev(AssetManager_GetAsset(assets, MODEL_FIGHTER)->model.center));
	local=MatrixMult(local, QuatToMatrix(body->orientation));
	return MatrixMult(local, MatrixTranslatev(body->position));
}

typedef struct
{
	const RigidBody_t *volume;
	bool blocked;
} HeadroomQuery_t;

static void HeadroomCallback(Entity_t *entity, void *userdata)
{
	HeadroomQuery_t *query=(HeadroomQuery_t *)userdata;

	// Skip the character itself, and anything once something has been found
	if(query->blocked||entity->body==&character.body)
		return;

	RigidBody_t volume=*query->volume;

	if(PhysicsCollision(&volume, entity->body).contactCount>0)
		query->blocked=true;
}

// Tells the character controller whether there's room to stand up, by checking the extra space against everything nearby
static bool CharacterHeadroom(const RigidBody_t *volume, void *userData)
{
	const float extent=volume->radiusHeight.x+volume->radiusHeight.y;
	HeadroomQuery_t query={ volume, false };

	BVH_QueryAABB(&bvh, &entityList, (aabb) { Vec3_Subs(volume->position, extent), Vec3_Adds(volume->position, extent) }, HeadroomCallback, &query);

	return !query.blocked;
}

matrix CharacterTransform(const RigidBody_t *body)
{
	const BModel_t *model=&AssetManager_GetAsset(assets, MODEL_TEST)->model;
	const vec3 feet=Vec3((model->bBoxMin.x+model->bBoxMax.x)*0.5f, model->bBoxMin.y, (model->bBoxMin.z+model->bBoxMax.z)*0.5f);

	matrix local=MatrixTranslatev(feet);
	local=MatrixMult(local, MatrixScalev(Vec3b(WORLD_SCALE)));
	local=MatrixMult(local, MatrixTranslatev(Vec3(0.0f, -(body->radiusHeight.x+body->radiusHeight.y), 0.0f)));
	local=MatrixMult(local, QuatToMatrix(body->orientation));
	return MatrixMult(local, MatrixTranslatev(body->position));
}

static bool CharacterFootTarget(IK_t *ik, uint32_t chain, const vec3 chainTip, IKTarget_t *target)
{
	const Character_t *c=(const Character_t *)ik->chain[chain].userData;
	const RigidBody_t *body=&c->body;

	vec3 up=QuatRotate(body->orientation, ik->up);

	if(Vec3_Normalize(&up)<FLT_EPSILON)
		return false;

	const float maxStep=ik->chain[chain].maxDistance*WORLD_SCALE;

	const vec3 ground=Vec3_Subv(body->position, Vec3_Muls(up, body->radiusHeight.x+body->radiusHeight.y));

    // Transform foot (chain tip) position to world space.
    const vec3 tip=Matrix4x4MultVec3(chainTip, CharacterTransform(body));
	const float tipHeight=Vec3_Dot(Vec3_Subv(tip, ground), up);

	const vec3 origin=Vec3_Addv(tip, Vec3_Muls(up, maxStep+fmaxf(-tipHeight, 0.0f)));
	const float reach=2.0f*maxStep+fmaxf(tipHeight, 0.0f);

	BVHRayHit_t hit;

	if(!BVH_Raycast(&bvh, &entityList, origin, Vec3_Muls(up, -1.0f), reach, body, &hit))
		return false;

	// How much higher or lower than flat the ground is under this foot, in model units
	const float groundDelta=Vec3_Dot(Vec3_Subv(hit.point, ground), up)/WORLD_SCALE;

	target->position=Vec3_Addv(chainTip, Vec3_Muls(ik->up, groundDelta));

	return true;
}

typedef struct
{
    const char *boneName;
    matrix modelToWorld; // Refresh before Animation_Update each frame
	vec4 modelOrientation;
    vec3 position;
	vec4 orientation;
    bool found;
} BoneQuery_t;

static uint32_t numBoneQuery=2;
static BoneQuery_t handBone[2];

static void FindBonePosition(Animator_t *animator, BAnim_BoneFrame_t *pose, float dt, void *userData)
{
    (void)dt;
    BoneQuery_t *query=userData;
    const BModel_t *model=animator->model;
    matrix world[ANIM_MAX_BONE];

	for(uint32_t n=0;n<numBoneQuery;n++)
	{
		query[n].found=false;

		for(uint32_t i=0;i<model->numBone;i++)
		{
			matrix local=MatrixMult(QuatToMatrix(pose[i].orientation), MatrixTranslatev(pose[i].position));
			int32_t parent=model->bone[i].parent;

			world[i]=parent>=0?MatrixMult(local, world[parent]):local;

			if(strcmp(model->bone[i].name, query[n].boneName)==0)
			{
				matrix boneToWorld=MatrixMult(world[i], query[n].modelToWorld);

				query[n].position=Matrix4x4MultVec3(Vec3b(0.0f), boneToWorld);
				query[n].orientation=QuatMultiply(query[n].modelOrientation, MatrixToQuat(world[i]));
				query[n].found=true;

				break;
			}
		}
	}
}

static void CharacterSetupIK(Animator_t *animator)
{
	static const char *legL[]={ "thigh_l", "calf_l", "foot_l" };
	static const char *legR[]={ "thigh_r", "calf_r", "foot_r" };

	IK_Init(&characterIK, animator);
	IK_AddChain(&characterIK, legL, 3, CharacterFootTarget, &character);
	IK_AddChain(&characterIK, legR, 3, CharacterFootTarget, &character);

	IK_SetBody(&characterIK, "pelvis", IK_BODY_LOWEST);

	handBone[0].boneName="hand_l";
	handBone[1].boneName="hand_r";
	Animator_AddPostPose(animator, FindBonePosition, &handBone);
}

// Build up random data for skybox and asteroid field
void GenerateWorld(void)
{
	// Build a skybox param struct with random values
	Skybox_UBO_t Skybox_UBO={ 0 };

	Skybox_UBO.uOffset=Vec4(RandFloat()*2.0f-1.0f, RandFloat()*2.0f-1.0f, RandFloat()*2.0f-1.0f, 0.0f);
	Vec4_Normalize(&Skybox_UBO.uOffset);

	Skybox_UBO.uNebulaAColor=Vec3(RandFloat(), RandFloat(), RandFloat());
	Skybox_UBO.uNebulaADensity=RandFloat()*2.0f;

	Skybox_UBO.uNebulaBColor=Vec3(RandFloat(), RandFloat(), RandFloat());
	Skybox_UBO.uNebulaBDensity=RandFloat()*2.0f;

	Skybox_UBO.uSunPosition=Vec4(RandFloat()*2.0f-1.0f, RandFloat()*2.0f-1.0f, RandFloat()*2.0f-1.0f, 0.0f);
	Vec4_Normalize(&Skybox_UBO.uSunPosition);

	const float minSunBrightness=0.5f;
	const float maxSunBrightness=5.0f;
	const float minSunSize=100.0f;
	const float maxSunSize=1000.0f;
	const float minSunFalloff=8.0f;
	const float maxSunFalloff=16.0f;

	Skybox_UBO.uSunColor=Vec4(
		RandFloatRange(minSunBrightness, maxSunBrightness),
		RandFloatRange(minSunBrightness, maxSunBrightness),
		RandFloatRange(minSunBrightness, maxSunBrightness),
		0.0f
	);
	Skybox_UBO.uSunSize=1.0f/RandFloatRange(minSunSize, maxSunSize);
	Skybox_UBO.uSunFalloff=RandFloatRange(minSunFalloff, maxSunFalloff);

	Skybox_UBO.uStarsScale=200.0f;
	Skybox_UBO.uStarDensity=8.0f;

	// Copy it out to the other eyes and frames
	for(uint32_t i=0;i<FRAMES_IN_FLIGHT;i++)
	{
		memcpy(perFrame[i].skyboxUBO[0], &Skybox_UBO, sizeof(Skybox_UBO_t));
		memcpy(perFrame[i].skyboxUBO[1], &Skybox_UBO, sizeof(Skybox_UBO_t));
	}

	if(!ClientNetwork_IsConnected())
	{
		for(uint32_t i=0;i<NUM_ENEMY;i++)
		{
			vec3 randomDirection=Vec3(
				RandFloatRange(-1.0f, 1.0f),
				RandFloatRange(-1.0f, 1.0f),
				RandFloatRange(-1.0f, 1.0f)
			);
			Vec3_Normalize(&randomDirection);

			fighterTexture[i]=RandRange(0, 7);

			CameraInit(&enemy[i], Vec3_Muls(randomDirection, 1200.0f), Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f));
			InitEnemy(&enemyAI[i], &enemy[i], camera);
		}

		fighterTexture[NUM_ENEMY]=RandRange(0, 7);

		ResetAsteroids();
	}

	playerHealth=100.0f;

	GenSkybox();
	GenNebulaVolume();

	EntityList_Clear(&entityList);
	Animation_Clear(&animationSystem);

	character.active=false;
	characterEntityID=UINT32_MAX;
	characterAnimID=UINT32_MAX;

	const BModel_t *model=&AssetManager_GetAsset(assets, MODEL_TEST)->model;
	const float height=(model->bBoxMax.y-model->bBoxMin.y)*WORLD_SCALE;

	const vec3 spawn=Vec3_Addv(bodies[BODY_MAIN_FLOOR_PLATFORM].position, Vec3(0.0f, bodies[BODY_MAIN_FLOOR_PLATFORM].size.y+height*0.5f+2.0f, bodies[BODY_MAIN_FLOOR_PLATFORM].size.z*0.75f));

	Character_Init(&character, spawn, Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, -1.0f), height);
	character.headroomFunc=CharacterHeadroom;

	characterEntityID=EntityList_Add(&entityList, &character.body, false, MODEL_TEST, TEXTURE_CUBE, TEXTURE_CUBE_NORMAL, ENTITYOBJECTTYPE_PLAYER, CharacterTransform);
	characterAnimID=EntityList_AddAnimator(&entityList, characterEntityID);

	Animator_t *animator=Animation_Get(&animationSystem, characterAnimID);

	if(animator)
		CharacterSetupIK(animator);

	if(playerID!=UINT32_MAX)
	{
		EntityList_Remove(&entityList, playerID);
		playerID=UINT32_MAX;
	}

	character.active=true;

	CameraFollowBody(&camera, &character.body, Character_GetEyeOffset(&character), 0.0f);
	camera.orbitDistance=30.0f;

	//CameraSetFlight(&camera);
	//playerID=EntityList_Add(&entityList, &camera.body, !camera.thirdPerson, MODEL_FIGHTER, TEXTURE_FIGHTER1+(2*fighterTexture[NUM_ENEMY]+0), TEXTURE_FIGHTER1+(2*fighterTexture[NUM_ENEMY]+1), ENTITYOBJECTTYPE_PLAYER, FighterTransform);

	// Set up entities to be processed
	if(!ClientNetwork_IsConnected())
	{
		for(uint32_t i=0;i<numAsteroids;i++)
			asteroidModels[i].entityID=EntityList_Add(&entityList, &asteroids[i], false, asteroidModels[i].modelID, asteroidModels[i].tex0ID, asteroidModels[i].tex1ID, ENTITYOBJECTTYPE_FIELD, AsteroidTransform);

		for(uint32_t i=0;i<sizeof(bodies)/sizeof(RigidBody_t);i++)
		{
			if(bodies[i].type==RIGIDBODY_OBB)
				EntityList_Add(&entityList, &bodies[i], false, MODEL_CUBE, TEXTURE_CUBE, TEXTURE_CUBE_NORMAL, ENTITYOBJECTTYPE_FIELD, CubeTransform);
			else if(bodies[i].type==RIGIDBODY_SPHERE)
				EntityList_Add(&entityList, &bodies[i], false, MODEL_SPHERE, TEXTURE_CUBE, TEXTURE_CUBE_NORMAL, ENTITYOBJECTTYPE_FIELD, SphereTransform);
			else if(bodies[i].type==RIGIDBODY_CAPSULE)
				EntityList_Add(&entityList, &bodies[i], true, 0, 0, 0, ENTITYOBJECTTYPE_FIELD, NULL);
		}

		// for(uint32_t i=0;i<NUM_ENEMY;i++)
		// 	EntityList_Add(&entityList, &enemy[i].body, false, MODEL_FIGHTER, TEXTURE_FIGHTER1+(2*fighterTexture[i]+0), TEXTURE_FIGHTER1+(2*fighterTexture[i]+1), ENTITYOBJECTTYPE_PLAYER, FighterTransform);

		for(uint32_t i=0;i<entityList.entityCount;i++)
		{
			Entity_t *entity=&entityList.entities[i];
			if(entity->body==&bodies[BODY_MAIN_FLOOR_PLATFORM])
			{
				entity->isAttractor=true;
				entity->influenceRadius=100.0f;
				entity->baseGravity=9.81f*WORLD_SCALE;
				break;
			}
		}
	}
}
//////

static void DrawCameraAxes(VkCommandBuffer commandBuffer, uint32_t index, uint32_t eye, Camera_t camera)
{
	struct
	{
		matrix mvp;
		vec4 color, start, end;
	} linePC;

	vec4 position=Vec4_Vec3(camera.body.position, 1.0f);
	vec4 forward=Vec4_Vec3(camera.forward, 1.0f);
	vec4 up=Vec4_Vec3(camera.up, 1.0f);
	vec4 right=Vec4_Vec3(camera.right, 1.0f);

	matrix local=MatrixMult(perFrame[index].mainUBO[eye]->view, perFrame[index].mainUBO[eye]->HMD);
	linePC.mvp=MatrixMult(local, perFrame[index].mainUBO[eye]->projection);
	linePC.start=position;

	linePC.color=Vec4(1.0f, 0.0f, 0.0f, 1.0f);
	linePC.end=Vec4_Addv(position, Vec4_Muls(forward, 15.0f));
	DrawLinePushConstant(commandBuffer, sizeof(linePC), &linePC);

	linePC.color=Vec4(0.0f, 1.0f, 0.0f, 1.0f);
	linePC.end=Vec4_Addv(position, Vec4_Muls(up, 15.0f));
	DrawLinePushConstant(commandBuffer, sizeof(linePC), &linePC);

	linePC.color=Vec4(0.0f, 0.0f, 1.0f, 1.0f);
	linePC.end=Vec4_Addv(position, Vec4_Muls(right, 15.0f));
	DrawLinePushConstant(commandBuffer, sizeof(linePC), &linePC);
}

// General thread constructor for threads using Vulkan
void Thread_Constructor(void *arg)
{
	ThreadData_t *data=(ThreadData_t *)arg;

	for(uint32_t Frame=0;Frame<FRAMES_IN_FLIGHT;Frame++)
	{
		for(uint32_t eye=0;eye<2;eye++)
		{
			vkCreateCommandPool(vkContext.device, &(VkCommandPoolCreateInfo)
			{
				.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
				.flags=0,
				.queueFamilyIndex=vkContext.graphicsQueueIndex,
			}, VK_NULL_HANDLE, &data->perFrame[Frame].commandPool[eye]);

			vkAllocateCommandBuffers(vkContext.device, &(VkCommandBufferAllocateInfo)
			{
				.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
				.commandPool=data->perFrame[Frame].commandPool[eye],
				.level=VK_COMMAND_BUFFER_LEVEL_SECONDARY,
				.commandBufferCount=1,
			}, &data->perFrame[Frame].secCommandBuffer[eye]);

			// Create a large descriptor pool, so I don't have to worry about readjusting for exactly what I have
			vkCreateDescriptorPool(vkContext.device, &(VkDescriptorPoolCreateInfo)
			{
				.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
				.maxSets=1024, // Max number of descriptor sets that can be allocated from this pool
				.poolSizeCount=4,
				.pPoolSizes=(VkDescriptorPoolSize[])
				{
					{
						.type=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
						.descriptorCount=1024, // Max number of this descriptor type that can be in each descriptor set?
					},
					{
						.type=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
						.descriptorCount=1024,
					},
					{
						.type=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
						.descriptorCount=1024,
					},
					{
						.type=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
						.descriptorCount=1024,
					},
				},
			}, VK_NULL_HANDLE, &data->perFrame[Frame].descriptorPool[eye]);
		}
	}
}

// General thread destructor for vulkan threads
void Thread_Destructor(void *arg)
{
	ThreadData_t *data=(ThreadData_t *)arg;

	for(uint32_t Frame=0;Frame<FRAMES_IN_FLIGHT;Frame++)
	{
		for(uint32_t eye=0;eye<2;eye++)
		{
			vkDestroyCommandPool(vkContext.device, data->perFrame[Frame].commandPool[eye], VK_NULL_HANDLE);
			vkDestroyDescriptorPool(vkContext.device, data->perFrame[Frame].descriptorPool[eye], VK_NULL_HANDLE);
		}
	}
}

typedef struct
{
	vec3 vertex;
	float left[MAX_HRIR_SAMPLES], right[MAX_HRIR_SAMPLES];
} HRIR_Vertex_t;

extern struct
{
	uint32_t magic;
	uint32_t sampleRate;
	uint32_t sampleLength;
	uint32_t numVertex;
	uint32_t numIndex;
	uint32_t *indices;
	HRIR_Vertex_t *vertices;
} HRIRSphere;

void DrawAABBCube(VkCommandBuffer commandBuffer, uint32_t index, uint32_t eye, vec3 min, vec3 max, vec4 color)
{
	// 8 cube corners
	vec3 corners[8]=
	{
	    { min.x, min.y, min.z }, // 0
	    { max.x, min.y, min.z }, // 1
	    { max.x, max.y, min.z }, // 2
	    { min.x, max.y, min.z }, // 3
	    { min.x, min.y, max.z }, // 4
	    { max.x, min.y, max.z }, // 5
	    { max.x, max.y, max.z }, // 6
	    { min.x, max.y, max.z }, // 7
	};
	uint32_t edges[12][2]=
	{
	    { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 }, // bottom face
	    { 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 }, // top face
	    { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 }  // vertical edges
	};

	// Draw all 12 edges
	for(int i=0;i<12;i++)
	{
		vec3 start=corners[edges[i][0]];
		vec3 end=corners[edges[i][1]];
		DrawLine(commandBuffer, index, eye, start, end, color);
	}
}

typedef struct
{
    int32_t nodeIndex, depth;
} BVHDrawStackObj_t;

static BVHDrawStackObj_t depthStack[64];

void BVH_DrawDebug(const BVH_t *bvh, VkCommandBuffer commandBuffer, uint32_t index, uint32_t eye)
{
	const uint32_t targetDepth=12;

    if (bvh->numNodes == 0)
        return;

    int32_t stackTop = 0;
    BVHDrawStackObj_t root = { 0, 0 };
    depthStack[stackTop++] = root;

    while (stackTop > 0)
    {
        BVHDrawStackObj_t stackObj=depthStack[--stackTop];
        const BVHNode_t *node=&bvh->nodes[stackObj.nodeIndex];

        if(stackObj.depth==targetDepth||node->left==-1)
        {
			DrawAABBCube(commandBuffer, index, eye, node->bounds.min, node->bounds.max, Vec4(1.0f, 1.0f, 1.0f, 1.0f));
            continue;
        }

        depthStack[stackTop++]=(BVHDrawStackObj_t) { node->left, stackObj.depth+1 };
        depthStack[stackTop++]=(BVHDrawStackObj_t) { node->right, stackObj.depth+1 };
    }
}

void Thread_Main(void *arg)
{
	ThreadData_t *data=(ThreadData_t *)arg;

	vkResetDescriptorPool(vkContext.device, data->perFrame[data->index].descriptorPool[data->eye], 0);
	vkResetCommandPool(vkContext.device, data->perFrame[data->index].commandPool[data->eye], 0);

	vkBeginCommandBuffer(data->perFrame[data->index].secCommandBuffer[data->eye], &(VkCommandBufferBeginInfo)
	{
		.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT|VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
		.pInheritanceInfo=&(VkCommandBufferInheritanceInfo)
		{
			.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
			.pNext=NULL,
			.renderPass=renderPass,
			.framebuffer=framebuffer[data->eye]
		}
	});

	vkCmdSetViewport(data->perFrame[data->index].secCommandBuffer[data->eye], 0, 1, &(VkViewport) { 0.0f, 0, (float)config.renderWidth, (float)config.renderHeight, 0.0f, 1.0f });
	vkCmdSetScissor(data->perFrame[data->index].secCommandBuffer[data->eye], 0, 1, &(VkRect2D) { { 0, 0 }, { config.renderWidth, config.renderHeight } });

	////// Skybox/skysphere
	DrawSkybox(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, data->eye, data->perFrame[data->index].descriptorPool[data->eye]);
	//////

	////// Asteroids
	DrawLighting(data->perFrame[data->index].secCommandBuffer[data->eye], &entityList, data->index, data->eye, data->perFrame[data->index].descriptorPool[data->eye]);
	//////

#if 1
	if(isControlPressed)
	{
		for(uint32_t i=0;i<10;i++)
		{
			const float distance=10000000000.0f;
			const float val=0.005f;
			const vec3 randVec=Vec3(RandFloatRange(-val, val), RandFloatRange(-val, val), RandFloatRange(-val, val));

			DrawLine(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, data->eye,
						Vec3_Subv(camera.body.position, Vec3_Subv(camera.up, camera.right)),
						Vec3_Addv(camera.body.position, Vec3_Muls(Vec3_Addv(camera.forward, randVec), distance)),
						Vec4(1.0f+RandFloatRange(10.0f, 500.0f), 1.0f, 1.0f, 1.0f));

			DrawLine(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, data->eye,
						Vec3_Subv(camera.body.position, Vec3_Addv(camera.up, camera.right)),
						Vec3_Addv(camera.body.position, Vec3_Muls(Vec3_Subv(camera.forward, randVec), distance)),
						Vec4(1.0f+RandFloatRange(10.0f, 500.0f), 1.0f, 1.0f, 1.0f));
		}
	}
#endif

	// Draw VR "hands"
	if(config.isVR)
	{
		struct
		{
			matrix mvp;
			vec4 color;
		} spherePC;

		spherePC.color=Vec4(1.0f, 1.0f, 1.0f, 0.0f);

		vec4 leftHandOrientation=Input_GetVRHandOrientation(0), rightHandOrientation=Input_GetVRHandOrientation(1);
		vec3 leftHandPosition=Input_GetVRHandPosition(0), rightHandPosition=Input_GetVRHandPosition(1);
		float leftTrigger=Input_GetVRTrigger(0), rightTrigger=Input_GetVRTrigger(1);
		float leftGrip=Input_GetVRGrip(0), rightGrip=Input_GetVRGrip(1);

		vec3 leftPos=Vec3(leftHandPosition.x, leftHandPosition.y, leftHandPosition.z);
		vec4 leftRot=Vec4(leftHandOrientation.x, leftHandOrientation.y, leftHandOrientation.z, leftHandOrientation.w);
		matrix local=MatrixMult(MatrixMult(QuatToMatrix(leftRot), MatrixScale(0.1f, 0.1f, 0.1f)), MatrixTranslatev(leftPos));
		local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->HMD);
		spherePC.mvp=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->projection);

		DrawSpherePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, sizeof(spherePC), &spherePC);

		vec3 rightPos=Vec3(rightHandPosition.x, rightHandPosition.y, rightHandPosition.z);
		vec4 rightRot=Vec4(rightHandOrientation.x, rightHandOrientation.y, rightHandOrientation.z, rightHandOrientation.w);
		local=MatrixMult(MatrixMult(QuatToMatrix(rightRot), MatrixScale(0.1f, 0.1f, 0.1f)), MatrixTranslatev(rightPos));
		local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->HMD);
		spherePC.mvp=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->projection);

		DrawSpherePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, sizeof(spherePC), &spherePC);

		struct
		{
			matrix mvp;
			vec4 color;
			vec4 Verts[2];
		} linePC;

		linePC.Verts[0]=Vec4(0.0f, 0.0f, 0.0f, 1.0f);
		linePC.Verts[1]=Vec4(0.0f, 0.0f, -1.0f, 1.0f);

		linePC.color=Vec4(leftTrigger*100.0f+1.0f, 1.0f, leftGrip*100.0f+1.0f, 1.0f);

		local=MatrixMult(QuatToMatrix(leftRot), MatrixTranslatev(leftPos));
		local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->HMD);
		linePC.mvp=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->projection);

		DrawLinePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], sizeof(linePC), &linePC);

		linePC.color=Vec4(rightTrigger*100.0f+1.0f, 1.0f, rightGrip*100.0f+1.0f, 1.0f);

		local=MatrixMult(QuatToMatrix(rightRot), MatrixTranslatev(rightPos));
		local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->HMD);
		linePC.mvp=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->projection);

		DrawLinePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], sizeof(linePC), &linePC);
	}

#if 0
	for(uint32_t i=0;i<entityList.entityCount;i++)
		DrawAABBCube(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, data->eye, entityList.entities[i].bounds.min, entityList.entities[i].bounds.max, Vec4(1.0f, 1.0f, 0.0f, 1.0f));

	for(uint32_t i=0;i<entityList.entityCount;i++)
	{
		RigidBody_t *body=entityList.entities[i].body;
		if(body->type==RIGIDBODY_OBB)
		{
			struct
			{
				matrix mvp;
				vec4 color;
			} cubePC;

			cubePC.color=Vec4(1.0f, 1.0f, 1.0f, 0.0f);

			matrix local=MatrixScalev(Vec3_Muls(body->size, 2.0f));
			local=MatrixMult(local, QuatToMatrix(body->orientation));
			local=MatrixMult(local, MatrixTranslatev(body->position));
			local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->HMD);
			local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->view);
			cubePC.mvp=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->projection);

			DrawCubePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, sizeof(cubePC), &cubePC);
		}
		else if(body->type==RIGIDBODY_SPHERE)
		{
			struct
			{
				matrix mvp;
				vec4 color;
			} spherePC;

			spherePC.color=Vec4(1.0f, 1.0f, 1.0f, 0.0f);

			matrix local=MatrixScale(body->radius, body->radius, body->radius);
			local=MatrixMult(local, QuatToMatrix(body->orientation));
			local=MatrixMult(local, MatrixTranslatev(body->position));
			local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->HMD);
			local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->view);
			spherePC.mvp=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->projection);

			DrawSpherePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, sizeof(spherePC), &spherePC);
		}
		else if(body->type==RIGIDBODY_CAPSULE)
		{
			struct
			{
				matrix mvp;
				vec4 color;
			} spherePC;

			const float sphereHalfHeight=0.850651f;
			spherePC.color=Vec4(1.0f, 1.0f, 1.0f, (body->radiusHeight.x+body->radiusHeight.y)/body->radiusHeight.x-sphereHalfHeight);

			matrix local=MatrixScale(body->radiusHeight.x, body->radiusHeight.x, body->radiusHeight.x);
			local=MatrixMult(local, QuatToMatrix(body->orientation));
			local=MatrixMult(local, MatrixTranslatev(body->position));
			local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->HMD);
			local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->view);
			spherePC.mvp=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->projection);

			DrawSpherePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, sizeof(spherePC), &spherePC);
		}
	}
#endif

#if 0
	for(uint32_t i=0;i<numPoints;i++)
	{
		vec3 point=Vec3b(0.0f);
		uint32_t index=0;

		PopPoint(&point, &index);

		struct
		{
			matrix mvp;
			vec4 color;
			vec4 verts[2];
		} linePC;

		linePC.mvp=perFrame[data->index].mainUBO[data->eye]->projection;
		linePC.color=Vec4(1.0f, 0.0f, 0.0f, 1.0f);
		linePC.verts[0]=Vec4_Vec3(Vec3(0.0f, 0.0f, -1.0), 1.0f);
		linePC.verts[1]=Vec4_Vec3(point, 1.0f);

		DrawLinePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], sizeof(linePC), &linePC);

		const HRIR_Vertex_t *v0=&HRIRSphere.vertices[HRIRSphere.indices[3*index+0]];
		const HRIR_Vertex_t *v1=&HRIRSphere.vertices[HRIRSphere.indices[3*index+1]];
		const HRIR_Vertex_t *v2=&HRIRSphere.vertices[HRIRSphere.indices[3*index+2]];

		struct
		{
			matrix mvp;
			vec4 color;
			vec4 verts[3];
		} trianglePC;

		trianglePC.mvp=perFrame[data->index].mainUBO[data->eye]->projection;

		trianglePC.color=Vec4(1.0f, 0.0f, 0.0f, 1.0f);

		trianglePC.verts[0]=Vec4_Vec3(v0->vertex, point.x);
		trianglePC.verts[1]=Vec4_Vec3(v1->vertex, point.y);
		trianglePC.verts[2]=Vec4_Vec3(v2->vertex, point.z);

		DrawTrianglePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], sizeof(trianglePC), &trianglePC);
	}
#endif

	//DrawCameraAxes(commandBuffer, index, eye, camera);
	for(uint32_t i=0;i<NUM_ENEMY;i++)
		DrawCameraAxes( data->perFrame[data->index].secCommandBuffer[data->eye], data->index, data->eye, enemy[i]);

	// BVH_DrawDebug(&bvh, data->perFrame[data->index].secCommandBuffer[data->eye], data->index, data->eye);

	{
		for(uint32_t i=0;i<sizeof(bodies)/sizeof(RigidBody_t);i++)
		{
#if 0
			if(bodies[i].type==RIGIDBODY_OBB)
			{
				struct
				{
					matrix mvp;
					vec4 color;
				} cubePC;

				cubePC.color=Vec4(1.0f, 1.0f, 1.0f, 0.0f);

				matrix local=MatrixScalev(Vec3_Muls(bodies[i].size, 2.0f));
				local=MatrixMult(local, QuatToMatrix(bodies[i].orientation));
				local=MatrixMult(local, MatrixTranslatev(bodies[i].position));
				local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->HMD);
				local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->view);
				cubePC.mvp=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->projection);

				DrawCubePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, sizeof(cubePC), &cubePC);
			}
			else if(bodies[i].type==RIGIDBODY_SPHERE)
			{
				struct
				{
					matrix mvp;
					vec4 color;
				} spherePC;

				spherePC.color=Vec4(1.0f, 1.0f, 1.0f, 0.0f);

				matrix local=MatrixScale(bodies[i].radius, bodies[i].radius, bodies[i].radius);
				local=MatrixMult(local, QuatToMatrix(bodies[i].orientation));
				local=MatrixMult(local, MatrixTranslatev(bodies[i].position));
				local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->view);
				local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->HMD);
				spherePC.mvp=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->projection);

				DrawSpherePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, sizeof(spherePC), &spherePC);
			}
			else
#endif
			if(bodies[i].type==RIGIDBODY_CAPSULE)
			{
				struct
				{
					matrix mvp;
					vec4 color;
				} spherePC;

				const float sphereHalfHeight=0.850651f;
				spherePC.color=Vec4(1.0f, 1.0f, 1.0f, (bodies[i].radiusHeight.x+bodies[i].radiusHeight.y)/bodies[i].radiusHeight.x-sphereHalfHeight);

				matrix local=MatrixScale(bodies[i].radiusHeight.x, bodies[i].radiusHeight.x, bodies[i].radiusHeight.x);
				local=MatrixMult(local, QuatToMatrix(bodies[i].orientation));
				local=MatrixMult(local, MatrixTranslatev(bodies[i].position));
				local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->view);
				local=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->HMD);
				spherePC.mvp=MatrixMult(local, perFrame[data->index].mainUBO[data->eye]->projection);

				DrawSpherePushConstant(data->perFrame[data->index].secCommandBuffer[data->eye], data->index, sizeof(spherePC), &spherePC);
			}
		}
	}

	vkEndCommandBuffer(data->perFrame[data->index].secCommandBuffer[data->eye]);

	ThreadBarrier_Wait(&threadBarrier);
}

void Thread_Particles(void *arg)
{
	ThreadData_t *data=(ThreadData_t *)arg;

	vkResetDescriptorPool(vkContext.device, data->perFrame[data->index].descriptorPool[data->eye], 0);
	vkResetCommandPool(vkContext.device, data->perFrame[data->index].commandPool[data->eye], 0);

	vkBeginCommandBuffer(data->perFrame[data->index].secCommandBuffer[data->eye], &(VkCommandBufferBeginInfo)
	{
		.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT|VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
		.pInheritanceInfo=&(VkCommandBufferInheritanceInfo)
		{
			.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
			.pNext=NULL,
			.renderPass=renderPass,
			.framebuffer=framebuffer[data->eye]
		}
	});

	vkCmdSetViewport(data->perFrame[data->index].secCommandBuffer[data->eye], 0, 1, &(VkViewport) { 0.0f, 0, (float)config.renderWidth, (float)config.renderHeight, 0.0f, 1.0f });
	vkCmdSetScissor(data->perFrame[data->index].secCommandBuffer[data->eye], 0, 1, &(VkRect2D) { { 0, 0 }, { config.renderWidth, config.renderHeight } });

	ParticleSystem_Draw(&particleSystem, data->perFrame[data->index].secCommandBuffer[data->eye], data->index, data->eye);

	vkEndCommandBuffer(data->perFrame[data->index].secCommandBuffer[data->eye]);

	ThreadBarrier_Wait(&threadBarrier);
}

// Render everything together, per-eye, per-frame index
void EyeRender(uint32_t index, uint32_t eye, matrix headPose)
{
	// Copy projection matrix
	perFrame[index].mainUBO[eye]->projection=perFrame[index].projection[eye];

	// Copy view matrix
	perFrame[index].mainUBO[eye]->view=perFrame[index].view;

	perFrame[index].mainUBO[eye]->HMD=perFrame[index].headPose[eye];

	perFrame[index].mainUBO[eye]->lightColor=perFrame[index].skyboxUBO[eye]->uSunColor;
	perFrame[index].mainUBO[eye]->lightDirection=perFrame[index].skyboxUBO[eye]->uSunPosition;
	perFrame[index].mainUBO[eye]->lightDirection.w=perFrame[index].skyboxUBO[eye]->uSunSize;

	for(uint32_t i=0;i<NUM_CASCADES;i++)
	{
		perFrame[index].mainUBO[eye]->lightMVP[i]=shadowMVP[i];
		perFrame[index].mainUBO[eye]->cascadeSplits[i].x=cascadeSplits[i];
	}
	perFrame[index].mainUBO[eye]->cascadeSplits[NUM_CASCADES].x=cascadeSplits[NUM_CASCADES];


	vkuTransitionLayout(perFrame[index].commandBuffer, colorImage[eye].image, 1, 0, 1, 0, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	vkuTransitionLayout(perFrame[index].commandBuffer, depthImage[eye].image, 1, 0, 1, 0, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	vkuTransitionLayout(perFrame[index].commandBuffer, colorResolve[eye].image, 1, 0, 1, 0, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

	// Start a render pass and clear the frame/depth buffer
	vkCmdBeginRenderPass(perFrame[index].commandBuffer, &(VkRenderPassBeginInfo)
	{
		.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		.renderPass=renderPass,
		.framebuffer=framebuffer[eye],
		.renderArea=(VkRect2D){ { 0, 0 }, { config.renderWidth, config.renderHeight } },
		.clearValueCount=2,
		.pClearValues=(VkClearValue[]){ {{{ 0.0f, 0.0f, 0.0f, 1.0f }}}, {{{ 0.0f, 0 }}} },
	}, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);

	// Set per thread data and add the job to that worker thread
	threadData[0].index=index;
	threadData[0].eye=eye;
	Thread_AddJob(&thread[0], Thread_Main, (void *)&threadData[0]);

	threadData[1].index=index;
	threadData[1].eye=eye;
	Thread_AddJob(&thread[1], Thread_Particles, (void *)&threadData[1]);

	ThreadBarrier_Wait(&threadBarrier);

	// Execute the secondary command buffers from the threads
	vkCmdExecuteCommands(perFrame[index].commandBuffer, 2, (VkCommandBuffer[])
	{
		threadData[0].perFrame[index].secCommandBuffer[eye],
		threadData[1].perFrame[index].secCommandBuffer[eye]
	});

#if 1
	vkCmdNextSubpass(perFrame[index].commandBuffer, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdSetViewport(perFrame[index].commandBuffer, 0, 1, &(VkViewport) { 0.0f, 0, (float)config.renderWidth, (float)config.renderHeight, 0.0f, 1.0f });
	vkCmdSetScissor(perFrame[index].commandBuffer, 0, 1, &(VkRect2D) { { 0, 0 }, { config.renderWidth, config.renderHeight } });

	//////// Volume cloud
	DrawVolume(perFrame[index].commandBuffer, index, eye, perFrame[index].descriptorPool);
	////////
#endif

	vkCmdPipelineBarrier(perFrame[index].commandBuffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1, &(VkMemoryBarrier) { .sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask=VK_ACCESS_SHADER_READ_BIT, .dstAccessMask=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT }, 0, NULL, 0, NULL);

	vkCmdEndRenderPass(perFrame[index].commandBuffer);

	vkuTransitionLayout(perFrame[index].commandBuffer, colorImage[eye].image, 1, 0, 1, 0, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	vkuTransitionLayout(perFrame[index].commandBuffer, depthImage[eye].image, 1, 0, 1, 0, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	vkuTransitionLayout(perFrame[index].commandBuffer, colorResolve[eye].image, 1, 0, 1, 0, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void ExplodeEmitterCallback(uint32_t index, uint32_t numParticles, Particle_t *particle)
{
	particle->position=Vec3b(0.0f);

	particle->velocity=Vec3(RandFloat()*2.0f-1.0f, RandFloat()*2.0f-1.0f, RandFloat()*2.0f-1.0f);
	Vec3_Normalize(&particle->velocity);
	particle->velocity=Vec3_Muls(particle->velocity, RandFloat()*50.0f);

	particle->life=RandFloat()*0.5f+0.01f;
}

// Test collision now only builds a list of manfifolds.
#define MAX_MANIFOLDS 10000

struct
{
	Entity_t *objA, *objB;
	CollisionManifold_t manifold;
} manifoldList[MAX_MANIFOLDS];

uint32_t numManifolds;

void TestCollision(Entity_t *objA, Entity_t *objB)
{
	CollisionManifold_t manifold=PhysicsCollision(objA->body, objB->body);

	if(manifold.contactCount>0&&numManifolds<MAX_MANIFOLDS)
	{
		manifoldList[numManifolds].objA=objA;
		manifoldList[numManifolds].objB=objB;
		manifoldList[numManifolds].manifold=manifold;
		numManifolds++;
	}
}

static aabb PadAABB(const aabb bounds, float influenceRadius)
{
	return (aabb) { Vec3_Subs(bounds.min, influenceRadius), Vec3_Adds(bounds.max, influenceRadius) };
}

void AttractorQuery(Entity_t *entity, void *userdata)
{
	Entity_t *attractor=(Entity_t *)userdata;

	// Don't calculate against self
	if(entity==attractor||entity->body==&camera.body)
		return;

	vec3 gravity=Vec3b(0.0f);

	if(attractor->body->type==RIGIDBODY_OBB)
		gravity=AttractorOBBComputeGravity(entity->body->position, attractor->body->position, attractor->body->size, attractor->body->orientation, attractor->baseGravity, attractor->influenceRadius);
	else if(attractor->body->type==RIGIDBODY_SPHERE)
		gravity=AttractorSphereComputeGravity(entity->body->position, attractor->body->position, attractor->body->radius, attractor->baseGravity, attractor->influenceRadius);
	else if(attractor->body->type==RIGIDBODY_CAPSULE)
		gravity=AttractorCapsuleComputeGravity(entity->body->position, attractor->body->position, attractor->body->orientation, attractor->body->radiusHeight.x, attractor->body->radiusHeight.y, attractor->baseGravity, attractor->influenceRadius);

	// The character controller wants the gravity vector itself (it defines "up" and does its own movement)
	if(entity->body==&character.body)
		Character_AddGravity(&character, gravity);
	else
		entity->body->force=Vec3_Addv(entity->body->force, Vec3_Muls(gravity, entity->body->mass));
}

void AnimationPlayFootstep(Animator_t *animator, void *userData)
{
	(void)animator;
	(void)userData;
	SFX_PlayFootstep(character.body.position, false);
}

void AnimationPlayRunFootstep(Animator_t *animator, void *userData)
{
	(void)animator;
	(void)userData;
	SFX_PlayFootstep(character.body.position, true);
}

// Ground speed that animation clip was authored for.
#define CROUCH_WALK_CLIP_SPEED 0.98f
#define WALK_CLIP_SPEED 0.98f
#define RUN_CLIP_SPEED 8.91f

// Pick the clip for what the character is doing, and play it at a speed that fits how fast the character is moving
static void CharacterAnimate(void)
{
	Animator_t *animator=Animation_Get(&animationSystem, characterAnimID);

	if(!animator)
		return;

	const uint32_t clipIndex[CHARACTER_STATE_COUNT]=
	{
		[CHARACTER_STATE_CROUCH_IDLE]=ANIMATION_TEST_CROUCH_IDLE,
		[CHARACTER_STATE_CROUCH_WALK]=ANIMATION_TEST_CROUCH_WALK,
		[CHARACTER_STATE_FALL]=ANIMATION_TEST_FALL,
		[CHARACTER_STATE_IDLE]=ANIMATION_TEST_IDLE,
		[CHARACTER_STATE_JUMP]=ANIMATION_TEST_JUMP,
		[CHARACTER_STATE_LAND]=ANIMATION_TEST_LAND,
		[CHARACTER_STATE_RUN]=ANIMATION_TEST_RUN,
		[CHARACTER_STATE_WALK]=ANIMATION_TEST_WALK,
	};

	const BAnim_t *clip=&AssetManager_GetAsset(assets, clipIndex[character.state])->animation;
	const bool clipChanged=animator->clip!=clip||!animator->playing;

	Animator_Play(animator, clip, true);

	if(clipChanged)
	{
		Animator_ClearOnFrame(animator);

		switch(character.state)
		{
			case CHARACTER_STATE_WALK:
				Animator_AddOnFrame(animator, 5, AnimationPlayFootstep, NULL);
				Animator_AddOnFrame(animator, 25, AnimationPlayFootstep, NULL);
				break;

			case CHARACTER_STATE_CROUCH_WALK:
				Animator_AddOnFrame(animator, 1, AnimationPlayFootstep, NULL);
				Animator_AddOnFrame(animator, 33, AnimationPlayFootstep, NULL);
				break;

			case CHARACTER_STATE_RUN:
				Animator_AddOnFrame(animator, 1, AnimationPlayRunFootstep, NULL);
				Animator_AddOnFrame(animator, 12, AnimationPlayRunFootstep, NULL);
				break;

			default:
				break;
		}
	}

	if(character.state==CHARACTER_STATE_WALK)
		animator->speed=character.speed/(WALK_CLIP_SPEED*WORLD_SCALE);
	else if(character.state==CHARACTER_STATE_CROUCH_WALK)
		animator->speed=character.speed/(CROUCH_WALK_CLIP_SPEED*WORLD_SCALE);
	else if(character.state==CHARACTER_STATE_RUN)
		animator->speed=character.speed/(RUN_CLIP_SPEED*WORLD_SCALE);
	else
		animator->speed=1.0f;

	// Feet only follow the ground while standing on it, the smoothing eases them back to the animation in the air
	if(characterIK.animator==animator)
		characterIK.weight=character.grounded?1.0f:0.0f;
}

static void UpdatePhysicsEmitters(const float dt, const bool integrateBodies)
{
	for(uint32_t i=0;i<MAX_EMITTERS;i++)
	{
		PhyParticleEmitter_t *physicsEmitter=&emitters[i];

		if(physicsEmitter->life>0.0f)
		{
			if(integrateBodies)
				PhysicsIntegrate(&physicsEmitter->body, dt);

			physicsEmitter->life-=dt;

			for(uint32_t j=0;j<List_GetCount(&particleSystem.emitters);j++)
			{
				ParticleEmitter_t *emitter=(ParticleEmitter_t *)List_GetPointer(&particleSystem.emitters, j);

				if(emitter->ID==physicsEmitter->emitterID)
				{
					emitter->position=physicsEmitter->body.position;

					if(physicsEmitter->life<5.0f)
						emitter->particleSize*=fmaxf(0.0f, fminf(1.0f, physicsEmitter->life/5.0f));

					break;
				}
			}
		}
		else
		{
			if(physicsEmitter->emitterID!=UINT32_MAX)
				ParticleSystem_DeleteEmitter(&particleSystem, physicsEmitter->emitterID);

			if(physicsEmitter->entityID!=UINT32_MAX)
				EntityList_Remove(&entityList, physicsEmitter->entityID);

			physicsEmitter->emitterID=UINT32_MAX;
			physicsEmitter->entityID=UINT32_MAX;
			physicsEmitter->life=-1.0f;
		}
	}
}

void CollisionLogic(float impactSpeed, Entity_t *objA, Entity_t *objB, const ContactPoint_t contactPoint)
{
	// Run "game logic"
	if(impactSpeed>2.0f)
	{
		// If both objects are asteroids
		if(objA->objectType==ENTITYOBJECTTYPE_FIELD&&objB->objectType==ENTITYOBJECTTYPE_FIELD)
		{
			Audio_PlaySample(&AssetManager_GetAsset(assets, RandRange(SOUND_STONE1, SOUND_STONE3))->sound, false, 1.0f, objB->body->position);
		}
		// If one is an asteroid and one is a player
		else if((objA->objectType==ENTITYOBJECTTYPE_FIELD&&objB->objectType==ENTITYOBJECTTYPE_PLAYER)||
				(objA->objectType==ENTITYOBJECTTYPE_PLAYER&&objB->objectType==ENTITYOBJECTTYPE_FIELD))
		{
			//Audio_PlaySample(&AssetManager_GetAsset(assets, SOUND_CRASH)->sound, false, 1.0f, objB->body->position);
		}
		// If both objects are players
		else if(objA->objectType==ENTITYOBJECTTYPE_PLAYER&&objB->objectType==ENTITYOBJECTTYPE_PLAYER)
		{
			//Audio_PlaySample(&AssetManager_GetAsset(assets, SOUND_CRASH)->sound, false, 1.0f, objB->body->position);
		}
		// If it was a projectile colliding with anything
		else if(objA->objectType==ENTITYOBJECTTYPE_PROJECTILE||objB->objectType==ENTITYOBJECTTYPE_PROJECTILE)
		{
			Entity_t *whichProjectile=NULL;
			Entity_t *otherObject=NULL;

			if(objB->objectType==ENTITYOBJECTTYPE_PROJECTILE)
			{
				whichProjectile=objB;
				otherObject=objA;
			}
			else if(objA->objectType==ENTITYOBJECTTYPE_PROJECTILE)
			{
				whichProjectile=objA;
				otherObject=objB;
			}
			else
				return; // SHOULD NEVER BE HERE.

			if(otherObject->objectType==ENTITYOBJECTTYPE_PLAYER)
			{
				for(uint32_t i=0;i<NUM_ENEMY;i++)
				{
					if(&enemyAI[i].camera->body==otherObject->body)
					{
						DamageEnemy(&enemyAI[i], impactSpeed*0.5f);
						break;
					}
					else if(&camera.body==otherObject->body)
					{
						playerHealth-=impactSpeed*0.5f;
						break;
					}
				}
			}

			// If the projectile hit an asteroid, split it.
			if(otherObject->objectType==ENTITYOBJECTTYPE_FIELD)
			{
				for(uint32_t k=0;k<numAsteroids;k++)
				{
					if(otherObject->body==&asteroids[k])
					{
						SplitAsteroid(k, contactPoint, impactSpeed);
						break;
					}
				}
			}

			// It collided, kill it.
			// Setting this directly to <0.0 seems to cause emitters that won't get removed,
			//     so setting it to nearly 0.0 allows the natural progression kill it off.
			// Need to find the source emitter first:
			for(uint32_t k=0;k<MAX_EMITTERS;k++)
			{
				if(emitters[k].life>0.0f)
				{
					if(whichProjectile->body==&emitters[k].body)
					{
						emitters[k].life=0.001f;
						break;
					}
				}
			}

			Audio_PlaySample(&AssetManager_GetAsset(assets, RandRange(SOUND_EXPLODE1, SOUND_EXPLODE3))->sound, false, 1.0f, whichProjectile->body->position);
			ParticleSystem_AddEmitter(&particleSystem,
									whichProjectile->body->position,	// Position
									whichProjectile->body->velocity,	// Initial velocity
									Vec3(100.0f, 12.0f, 5.0f),	// Start color
									Vec3(0.0f, 0.0f, 0.0f),		// End color
									5.0f,						// Radius of particles
									1000,						// Number of particles in system
									PARTICLE_EMITTER_ONCE,		// Type?
									ExplodeEmitterCallback		// Callback for particle generation
			);
		}
	}
}

// Runs anything physics related
void Thread_Physics(void *arg)
{
    const PhysicsJob_t *job=(const PhysicsJob_t *)arg;
    const uint32_t index=job->index;
    const double startTime=GetClock();

    static uint32_t frameCounter=0;
    static float accumulator=0.0f;
    static float simulationTime=0.0f;

    const float frameDt=fmaxf(job->deltaTime, 0.0f);
    uint32_t physicsSteps=0;

    accumulator+=frameDt;

    // Run physics at a fixed timestep.
	while(accumulator>=PHYSICS_TIMESTEP&&physicsSteps<PHYSICS_MAX_STEPS)
	{
		const float dt=PHYSICS_TIMESTEP;

		accumulator-=dt;
		physicsSteps++;

		// Run local simulation unless connected to a server.
		if(!ClientNetwork_IsConnected())
		{
			if(!pausePhysics)
			{
				simulationTime+=dt;
				Character_ResetGround(&character);

				const uint32_t constraintIterations=8;
				for(uint32_t iteration=0;iteration<constraintIterations;iteration++)
				{
					for(uint32_t i=0;i<sizeof(assembly)/sizeof(assembly[0]);i++)
						PhysicsSolveConstraint(&assembly[i], dt/constraintIterations);
				}

				// Moving platform
				{
					static vec3 platformStartPos;
					static vec4 platformStartOrien;
					static bool platformStarted=false;

					if(!platformStarted)
					{
						platformStartPos=bodies[BODY_JUMP_PLATFORM_B].position;
						platformStartOrien=bodies[BODY_JUMP_PLATFORM_B].orientation;
						platformStarted=true;
					}

					PhysicsMoveKinematic(&bodies[BODY_JUMP_PLATFORM_B], Vec3_Addv(platformStartPos, Vec3(sin(simulationTime)*WORLD_SCALE, 0.0f, 0.0f)), QuatMultiply(platformStartOrien, QuatAngle(simulationTime, 0.0f, 1.0f, 0.0f)), dt);
				}

#if 0
				{
					vec3 dirToCamWorld=Vec3_Subv(camera.body.position, bodies[BODY_CHASSIS].position);
					vec3 dirToCamLocal=QuatRotate(QuatInverse(bodies[BODY_CHASSIS].orientation), dirToCamWorld);

					float targetSteerAngle=clampf(atan2f(dirToCamLocal.x, dirToCamLocal.z), -0.6f, 0.6f);
					vec3 steerAxisWorld=QuatRotate(bodies[BODY_CHASSIS].orientation, Vec3(0.0f, 1.0f, 0.0f));

					for(uint32_t i=0;i<2;i++)
					{
						vec3 knuckleForwardLocal=QuatRotate(QuatInverse(bodies[BODY_CHASSIS].orientation), QuatRotate(bodies[BODY_FLKNUCKLE+i].orientation, Vec3(0.0f, 0.0f, 1.0f)));
						float currentSteerAngle=atan2f(knuckleForwardLocal.x, knuckleForwardLocal.z);

						float angleError=targetSteerAngle-currentSteerAngle;
						float steerSpeed=angleError*12.0f;
						float maxSteerTorque=2.0f;

						Constraint_t steerMotor=
						{
							.type=CONSTRAINT_ANGULAR_MOTOR,
							.bodyA=&bodies[BODY_CHASSIS],		// chassis
							.bodyB=&bodies[BODY_FLKNUCKLE+i],	// knuckles
							.worldAxis=steerAxisWorld,
							.motorEnabled=true,
							.motorVelocity=steerSpeed,
							.maxMotorForce=maxSteerTorque
						};
						PhysicsSolveConstraint(&steerMotor, dt);
					}

					float driveThrottle=10.0f;
					float maxDriveTorque=5.0f;

					for(uint32_t i=0;i<2;i++)
					{
						vec3 driveAxis=QuatRotate(bodies[BODY_CHASSIS].orientation, assembly[JOINT_RLKNUCKLE_RLWHEEL+i].localAxisA);
						Constraint_t driveMotor=
						{
							.type=CONSTRAINT_ANGULAR_MOTOR,
							.bodyA=&bodies[BODY_CHASSIS],		// chassis
							.bodyB=&bodies[BODY_RLWHEEL+i],	// rear wheels
							.worldAxis=driveAxis,
							.motorEnabled=true,
							.motorVelocity=driveThrottle,
							.maxMotorForce=maxDriveTorque
						};
						PhysicsSolveConstraint(&driveMotor, dt);
					}
				}
#endif

				// Run particle system simlation
				ParticleSystem_Step(&particleSystem, dt);
				UpdatePhysicsEmitters(dt, false);

				PhysicsRecorder_BeginFrame(frameCounter++);

				// Process entity list, run integration step
				for(uint32_t i=0;i<entityList.entityCount;i++)
				{
					PhysicsRecorder_LogEntity(&entityList.entities[i]);

					PhysicsIntegrate(entityList.entities[i].body, dt);
				}

				// Run broadphase collision with BVH
				memset(manifoldList, 0, sizeof(manifoldList));
				numManifolds=0;

				EntityList_RecalculateBounds(&entityList);
				EntityList_Rebuild(&entityList);

				BVH_Build(&bvh, &entityList);
				UpdateTrackedAcousticSamples(camera.body.position);

#if 1
				// Fire "laser beam"
				if(isControlPressed)
				{
					const float laserRange=10000000000.0f;
					BVHRayHit_t hit;

					if(BVH_Raycast(&bvh, &entityList, Vec3_Addv(camera.body.position, Vec3_Muls(camera.forward, camera.body.radius)), camera.forward, laserRange, NULL, &hit)&&hit.distance>0.0f)
					{
						// Directional impulse
						const float impulseStrength=2.0f;
						const vec3 impulse=Vec3_Muls(camera.forward, impulseStrength*(dt*60.0f));

						PhysicsApplyImpulse(hit.entity->body, impulse, hit.point);

						// Limit particle and sound effects with a simple timer
						static const float fxCooldownTime=0.1f;
						static float fxCooldown=fxCooldownTime;
						fxCooldown-=dt;

						if(fxCooldown<=0.0f)
						{
							fxCooldown=fxCooldownTime;

							PlayAcousticSample(&AssetManager_GetAsset(assets, RandRange(SOUND_EXPLODE1, SOUND_EXPLODE3))->sound, hit.point, hit.entity->body);

							ParticleSystem_AddEmitter(
							    &particleSystem,
							    hit.point,                 // Position
							    Vec3b(0.0f),               // Initial velocity
							    Vec3(100.0f, 12.0f, 5.0f), // Start color
							    Vec3(0.0f, 0.0f, 0.0f),    // End color
							    5.0f,                      // Radius of particles
							    1000,                      // Number of particles in system
							    PARTICLE_EMITTER_ONCE,     // One time
							    ExplodeEmitterCallback     // Callback for particle generation
							);
						}
					}
				}
#endif

				// Attractors need to be done after the BVH is built, which means they come after integration is already done. So it's delayed by a frame.
				for(uint32_t i=0;i<entityList.entityCount;i++)
				{
					if(entityList.entities[i].isAttractor)
						BVH_QueryAABB(&bvh, &entityList, PadAABB(entityList.entities[i].bounds, entityList.entities[i].influenceRadius), AttractorQuery, &entityList.entities[i]);
				}

				BVH_Test(&bvh, &entityList, TestCollision);

				// From the manifold collection, do narrow phase collision and response
				for(uint32_t i=0;i<numManifolds;i++)
				{
					CollisionManifold_t *manifold=&manifoldList[i].manifold;
					Entity_t *objA=manifoldList[i].objA, *objB=manifoldList[i].objB;

					for(uint32_t j=0;j<manifold->contactCount;j++)
					{
						PhysicsRecorder_LogContact(&manifold->contacts[j]);

						// The character controller wants to know what it's touching
						Character_AddContact(&character, manifold->a, manifold->b, &manifold->contacts[j]);

						float impactSpeed=PhysicsResolveCollision(manifold->a, manifold->b, manifold->contacts[j]);

						// Run the "game" collision logic, SFX, GFX, etc
						CollisionLogic(impactSpeed, objA, objB, manifold->contacts[j]);
					}
				}

				for(uint32_t i=0;i<numManifolds;i++)
				{
					CollisionManifold_t *manifold=&manifoldList[i].manifold;

					for(uint32_t j=0;j<manifold->contactCount;j++)
						PhysicsPositionCorrection(manifold->a, manifold->b, manifold->contacts[j]);
				}

#if 1
				for(uint32_t i=0;i<sizeof(assembly)/sizeof(assembly[0]);i++)
					PhysicsSolvePositionConstraint(&assembly[i]);
#endif

				PhysicsRecorder_EndFrame();
			}
		}
		else
		{
			ParticleSystem_Step(&particleSystem, dt);
			UpdatePhysicsEmitters(dt, true);
		}

		// Always run physics on the camera/character body.
		if(pausePhysics||ClientNetwork_IsConnected())
		{
			PhysicsIntegrate(&camera.body, dt);
			PhysicsIntegrate(&character.body, dt);
		}

		Character_Update(&character, &camera, dt);
	}

	// Discard overdue whole steps if we hit the catch-up limit.
    if(accumulator>=PHYSICS_TIMESTEP)
        accumulator=fmodf(accumulator, PHYSICS_TIMESTEP);

    // Other physics adjacent code that runs in "real time" (basically off-loading from main thread) 
    if(character.active)
    {
        CharacterAnimate();
        camera.pivotHeight=Character_GetEyeOffset(&character);
    }

    if(playerHealth>0.0f)
        perFrame[index].view=CameraUpdate(&camera, frameDt);

    for(uint32_t i=0;i<NUM_ENEMY;i++)
        CameraUpdate(&enemy[i], frameDt);

    if(enemyView>=0)
	{
        perFrame[index].view=MatrixLookAt(
			enemy[enemyView].body.position,
            Vec3_Addv(enemy[enemyView].body.position, enemy[enemyView].forward),
            enemy[enemyView].up
		);
	}

	if(job->playAcousticTest)
	{
		const vec3 source=Vec3(-47.5f, -38.5f, -70.0f);
		PlayAcousticSample(&AssetManager_GetAsset(assets, SOUND_EXPLODE1)->sound, source, NULL);
	}

    Animation_Update(&animationSystem, frameDt, index);

    physicsTime=(float)(GetClock()-startTime);

    ThreadBarrier_Wait(&physicsThreadBarrier);
}

extern vec2 mousePosition;

void FireParticleEmitter(vec3 position, vec3 direction);

bool leftTriggerOnce=true;
bool rightTriggerOnce=true;

static vec3 lastLeftPosition={ 0.0f, 0.0f, 0.0f };

static void PrintEnemyStats(const Enemy_t *enemy, float x, float y)
{
	Font_Print(&font, 16.0f, x, y,
		"Enemy Stats:\n"
		"  Health:  %.1f\n"
		"  Alert:   %.2f\n"
		"  State:   %s\n"
		"  Search:  %.1fs\n"
		"  Stun:    %.2fs\n"
		"  Fire CD: %.2fs\n"
		"  Pos:     (%.1f, %.1f, %.1f)\n",
		enemy->health,
		enemy->alertLevel,
		(const char *[]){ "PATROLLING", "\x1b[93mSUSPICIOUS\x1b[97m", "SEARCHING", "\x1b[91mPURSUING\x1b[97m", "\x1b[91mATTACKING\x1b[97m", "RETREATING", "STUNNED", "DEAD" }[enemy->state],
		enemy->searchTimer,
		enemy->stunTimer,
		enemy->fireCooldown - enemy->fireCooldownTimer,
		enemy->camera->body.position.x,
		enemy->camera->body.position.y,
		enemy->camera->body.position.z
	);
}

// Render call from system main event loop
void Render(void)
{
	static uint32_t index=0, imageIndex[3]={ 0, 0, 0 };
	static bool acousticTestKeyWasPressed=false;

	Input_Update();
	ClientNetwork_Update(GetClock(), fTimeStep);

	const float frameDt=fmaxf(fTimeStep, 0.0001f);

	physicsJob.index=index;
	physicsJob.deltaTime=frameDt;
	const bool acousticTestKeyPressed=Input_IsKeyPressed(KB_F9);
	physicsJob.playAcousticTest=acousticTestKeyPressed&&!acousticTestKeyWasPressed;
	acousticTestKeyWasPressed=acousticTestKeyPressed;
	Thread_AddJob(&threadPhysics, Thread_Physics, &physicsJob);

	//FluidStep();

	vkWaitForFences(vkContext.device, 1, &perFrame[index].frameFence, VK_TRUE, UINT64_MAX);

	// Handle VR frame start
	if(config.isVR)
	{
		if(xrContext.exitRequested)
		{
			isDone=true;
			// Wait for physics to finish, then dump the frame and start over
			ThreadBarrier_Wait(&physicsThreadBarrier);
			return;
		}

		if(!xruStartFrame(&xrContext, imageIndex))
		{
			xruEndFrame(&xrContext);

			// Wait for physics to finish, then dump the frame and start over
			ThreadBarrier_Wait(&physicsThreadBarrier);

			index=(index+1)%FRAMES_IN_FLIGHT;

			return;
		}

		perFrame[index].projection[0]=xruGetEyeProjection(&xrContext, 0);
		perFrame[index].projection[1]=xruGetEyeProjection(&xrContext, 1);

		perFrame[index].headPose[0]=xruGetHeadPose(&xrContext, 0);
		perFrame[index].headPose[1]=xruGetHeadPose(&xrContext, 1);
	}
	else
	// Handle non-VR frame start
	{
		VkResult Result=vkAcquireNextImageKHR(vkContext.device, swapchain.swapchain, UINT64_MAX, perFrame[index].completeSemaphore, VK_NULL_HANDLE, &imageIndex[0]);

		if(Result==VK_ERROR_OUT_OF_DATE_KHR||Result==VK_SUBOPTIMAL_KHR)
		{
			DBGPRINTF(DEBUG_WARNING, "Swapchain out of date or suboptimal... Rebuilding.\n");
			RecreateSwapchain();

			// Wait for physics to finish, then dump the frame and start over
			ThreadBarrier_Wait(&physicsThreadBarrier);

			index=(index+1)%FRAMES_IN_FLIGHT;

			return;
		}

#ifdef ANDROID
		perFrame[index].projection[0]=MatrixMult(MatrixInfPerspective(90.0f, (float)config.renderWidth/config.renderHeight, 0.01f), MatrixRotate(PI/2.0f, 0.0f, 0.0f, 1.0f));
#else
		perFrame[index].projection[0]=MatrixInfPerspective(90.0f, (float)config.renderWidth/config.renderHeight, 0.01f);
#endif
		perFrame[index].headPose[0]=MatrixIdentity();
	}

	ConsoleDraw(&console);

	Audio_SetStreamVolume(0, UI_GetBarGraphValue(&UI, volumeID));
	Audio_SetListenerModelView(perFrame[index].view);
	Audio_SetListenerPosition(camera.body.position);

	UI_UpdateTextTitleTextf(&UI, currentTrack, "Current track: %s", GetCurrentMusicTrack());

	static bool oldThirdPerson=false;
	camera.thirdPerson=UI_GetCheckBoxValue(&UI, thirdPersonID);
	if(camera.thirdPerson!=oldThirdPerson)
	{
		EntityList_SetNoRender(&entityList, playerID, !camera.thirdPerson);
		oldThirdPerson=camera.thirdPerson;
	}

	UI_UpdateBarGraphValue(&UI, playerHealthID, playerHealth);

#if 0
	for(uint32_t i=0;i<NUM_ENEMY;i++)
	{
		const float columnWidth=200.0f; // adjust to match your stat block width
		const float rowHeight=128.0f;
		const float startingY=config.renderHeight-100.0f;
		const float columnHeight=floorf(config.renderHeight/rowHeight)-4;

		float x=floorf(i/columnHeight)*columnWidth;
		float y=startingY-fmodf(i, columnHeight)*rowHeight;

		PrintEnemyStats(&enemyAI[i], x, y);
	}
#endif

	// Reset the frame fence and command pool (and thus the command buffer)
	vkResetFences(vkContext.device, 1, &perFrame[index].frameFence);
	vkResetDescriptorPool(vkContext.device, perFrame[index].descriptorPool, 0);
	vkResetCommandPool(vkContext.device, perFrame[index].commandPool, 0);

	// Run frustum culling
	// TODO: This create a slight race condition while the physics thread is still running
	//           and the camera frustum and instance data may have a +/-1 frame delay of stale data.
	//       Seems ok for now, but may change later.
	matrix mvp=MatrixMult(MatrixMult(perFrame[index].view, perFrame[index].headPose[0]), perFrame[index].projection[0]);
	frustum cameraFrustum=Frustum_ExtractPlanes(mvp);
	EntityList_FrustumCull(&entityList, cameraFrustum);
	EntityList_UpdateInstances(&entityList, index);

	// Start recording the commands
	vkBeginCommandBuffer(perFrame[index].commandBuffer, &(VkCommandBufferBeginInfo)
	{
		.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT
	});

	if(handBone[0].found)
	{
		vec3 lightDirection=QuatRotate(handBone[0].orientation, Vec3(0.0f, 0.0f, -1.0f));
		Lights_UpdatePosition(&lights, lightTest1, Vec3_Addv(handBone[0].position, Vec3_Muls(lightDirection, 1.5f)));
		Lights_UpdateSpotlight(&lights, lightTest1, lightDirection, cosf(deg2rad(45.0f)), cosf(deg2rad(5.0f)), 4.0f);
	}

	if(handBone[1].found)
	{
		const vec3 lightDirection=QuatRotate(handBone[1].orientation, Vec3(0.0f, 0.0f, -1.0f));
		Lights_UpdatePosition(&lights, lightTest2, Vec3_Addv(handBone[1].position, Vec3_Muls(lightDirection, 1.5f)));
		Lights_UpdateSpotlight(&lights, lightTest2, lightDirection, cosf(deg2rad(45.0f)), cosf(deg2rad(5.0f)), 4.0f);
	}

	Lights_UpdatePosition(&lights, lightBall, bodies[BODY_HANGING_BALL].position);

	Lights_UpdateSSBO(&lights, index);
	Lights_UpdateShadowMaps(&lights, perFrame[index].commandBuffer, &entityList, index, perFrame[index].descriptorPool);

	// Update shadow depth map
	ShadowUpdateMap(perFrame[index].commandBuffer, &entityList, index, perFrame[index].descriptorPool);

	EyeRender(index, 0, perFrame[index].headPose[0]);

	if(config.isVR)
		EyeRender(index, 1, perFrame[index].headPose[1]);

	// Final drawing compositing
	CompositeDraw(imageIndex[0], index, 0);
	//////

	// Other eye compositing
	if(config.isVR)
	{
		CompositeDraw(imageIndex[1], index, 1);

		// Render VR UI
		vkCmdBeginRenderPass(perFrame[index].commandBuffer, &(VkRenderPassBeginInfo)
		{
			.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
			.renderPass=xrContext.uiRenderPass,
			.framebuffer=xrContext.uiFramebuffer[imageIndex[2]],
			.clearValueCount=1,
			.pClearValues=(VkClearValue[]){ {{{ 0.0f, 0.0f, 0.0f, 0.0f }}} },
			.renderArea={ { 0, 0 }, { xrContext.uiSwapchain.extent.width, xrContext.uiSwapchain.extent.height } },
		}, VK_SUBPASS_CONTENTS_INLINE);

		vkCmdSetViewport(perFrame[index].commandBuffer, 0, 1, &(VkViewport) { 0.0f, 0.0f, (float)xrContext.uiSwapchain.extent.width, (float)xrContext.uiSwapchain.extent.height, 0.0f, 1.0f });
		vkCmdSetScissor(perFrame[index].commandBuffer, 0, 1, &(VkRect2D) { { 0, 0 }, { xrContext.uiSwapchain.extent.width, xrContext.uiSwapchain.extent.height } });

		matrix mvp=MatrixScale(1.0f, -1.0f, 1.0f);

		// Draw UI controls
		UI_Draw(&UI, perFrame[index].commandBuffer, perFrame[index].descriptorPool, mvp, fTimeStep);

		// Draw text in the compositing renderpass
		Font_Print(&font, 16.0f, 0.0f, (float)xrContext.uiSwapchain.extent.height-16.0f, "FPS: %0.1f\n\x1B[33mFrame time: %0.3fms\nAudio time: %0.3fms\nPhysics time: %0.3fms", fps, fTimeStep*1000.0f, audioTime*1000.0f, physicsTime*1000.0f);

		Font_Draw(&font, perFrame[index].commandBuffer, mvp);

		DrawLineGraph(perFrame[index].commandBuffer, &frameTimes, mvp);
		DrawLineGraph(perFrame[index].commandBuffer, &audioTimes, mvp);
		DrawLineGraph(perFrame[index].commandBuffer, &physicsTimes, mvp);

		vkCmdEndRenderPass(perFrame[index].commandBuffer);
	}

	// Reset the font text collection for the next frame
	Font_Reset(&font);

	vkEndCommandBuffer(perFrame[index].commandBuffer);

	// Wait for physics to finish before submitting frame
	ThreadBarrier_Wait(&physicsThreadBarrier);

	// Submit command queue
	VkSubmitInfo SubmitInfo=
	{
		.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,
		.pWaitDstStageMask=&(VkPipelineStageFlags) { VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT },
		.waitSemaphoreCount=1,
		.pWaitSemaphores=&perFrame[index].completeSemaphore,
		.signalSemaphoreCount=1,
		.pSignalSemaphores=&swapchain.waitSemaphore[imageIndex[0]],
		.commandBufferCount=1,
		.pCommandBuffers=&perFrame[index].commandBuffer,
	};

	if(config.isVR)
	{
		SubmitInfo.waitSemaphoreCount=0;
		SubmitInfo.pWaitSemaphores=VK_NULL_HANDLE;
		SubmitInfo.signalSemaphoreCount=0;
		SubmitInfo.pSignalSemaphores=VK_NULL_HANDLE;
	}

	vkQueueSubmit(vkContext.graphicsQueue, 1, &SubmitInfo, perFrame[index].frameFence);

	// Handle VR frame end
	if(config.isVR)
	{
		xruEndFrame(&xrContext);
	}
	else
	// Handle non-VR frame end
	{
		// And present it to the screen
		VkResult Result=vkQueuePresentKHR(vkContext.graphicsQueue, &(VkPresentInfoKHR)
		{
			.sType=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
			.waitSemaphoreCount=1,
			.pWaitSemaphores=&swapchain.waitSemaphore[imageIndex[0]],
			.swapchainCount=1,
			.pSwapchains=&swapchain.swapchain,
			.pImageIndices=&imageIndex[0],
		});

		if(Result==VK_ERROR_OUT_OF_DATE_KHR||Result==VK_SUBOPTIMAL_KHR)
			DBGPRINTF(DEBUG_WARNING, "vkQueuePresent out of date or suboptimal...\n");
	}

	UpdateLineGraph(&frameTimes, fTimeStep, fTimeStep);
	UpdateLineGraph(&audioTimes, audioTime, fTimeStep);
	UpdateLineGraph(&physicsTimes, physicsTime, fTimeStep);

	index=(index+1)%FRAMES_IN_FLIGHT;
}

void Console_CmdQuit(Console_t *console, const char *param)
{
	isDone=true;
}

void Console_CmdConnect(Console_t *console, const char *param)
{
	if(param==NULL)
		ConsolePrint(console, "Missing parameter.");
	else
	{
		int32_t a=0, b=0, c=0, d=0;

		if(sscanf(param, "%d.%d.%d.%d", &a, &b, &c, &d)!=4)
		{
			ConsolePrint(console, "Invalid IP address.");
			return;
		}
		else
		{
			if(a<0||a>255||b<0||b>255||c<0||c>255||d<0||d>255)
			{
				ConsolePrint(console, "Invalid IP address.");
				return;
			}
		}

		if(!ClientNetwork_Init(NETWORK_ADDRESS(a, b, c, d), 4545, &camera))
			ConsolePrint(console, "Connect failed.");
		else
			GenerateWorld();
	}
}

void Console_CmdDisconnect(Console_t *console, const char *param)
{
	ClientNetwork_Destroy();
}

void Fire(void *arg)
{
	uint32_t key=KB_SPACE;

	Event_Trigger(EVENT_KEYDOWN, (void *)&key);
	Event_Trigger(EVENT_KEYUP, (void *)&key);
}

uint32_t em=UINT32_MAX;

void Console_CmdExplode(Console_t *console, const char *param)
{
	ParticleSystem_ResetEmitter(&particleSystem, em);
}

void Console_CmdPhysicsRecord(Console_t *console, const char *param)
{
	if(param==NULL)
	{
		ConsolePrint(console, "Missing parameter.");
		return;
	}

	if(strcmp(param, "start")==0)
	{
		if(!PhysicsRecorder_Init("physics_session.bin", 1.0f/60.0f))
			ConsolePrint(console, "Failed to start recording.");
		else
			ConsolePrint(console, "Started recording physics.");
	}
	else if(strcmp(param, "stop")==0)
	{
		PhysicsRecorder_Shutdown();
	}
	else
		ConsolePrint(console, "Invalid parameter. Use 'start' or 'stop'.");
}

void Console_CmdCharacter(Console_t *console, const char *param)
{
	if(param==NULL)
	{
		ConsolePrint(console, "Missing parameter. Use 'on', 'off', 'first' or 'third'.");
		return;
	}

	if(strcmp(param, "on")==0)
	{
		if(ClientNetwork_IsConnected())
		{
			ConsolePrint(console, "Character mode isn't available while connected.");
			return;
		}

		if(camera.mode==CAMERA_MODE_CHARACTER)
		{
			ConsolePrint(console, "Already in character mode.");
			return;
		}

		const BModel_t *model=&AssetManager_GetAsset(assets, MODEL_TEST)->model;
		const float height=(model->bBoxMax.y-model->bBoxMin.y)*WORLD_SCALE;

		const vec3 spawn=Vec3_Addv(bodies[BODY_MAIN_FLOOR_PLATFORM].position, Vec3(0.0f, bodies[BODY_MAIN_FLOOR_PLATFORM].size.y+height*0.5f+2.0f, bodies[BODY_MAIN_FLOOR_PLATFORM].size.z*0.75f));

		Character_Init(&character, spawn, Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, -1.0f), height);
		character.headroomFunc=CharacterHeadroom;

		characterEntityID=EntityList_Add(&entityList, &character.body, true, MODEL_TEST, TEXTURE_CUBE, TEXTURE_CUBE_NORMAL, ENTITYOBJECTTYPE_PLAYER, CharacterTransform);
		characterAnimID=EntityList_AddAnimator(&entityList, characterEntityID);

		Animator_t *animator=Animation_Get(&animationSystem, characterAnimID);

		if(animator)
			CharacterSetupIK(animator);

		if(playerID!=UINT32_MAX)
		{
			EntityList_Remove(&entityList, playerID);
			playerID=UINT32_MAX;
		}

		character.active=true;

		CameraFollowBody(&camera, &character.body, Character_GetEyeOffset(&character), 0.0f);
	}
	else if(strcmp(param, "off")==0)
	{
		if(camera.mode!=CAMERA_MODE_CHARACTER)
		{
			ConsolePrint(console, "Not in character mode.");
			return;
		}

		character.active=false;
		CameraSetFlight(&camera);

		EntityList_Remove(&entityList, characterEntityID);
		characterEntityID=UINT32_MAX;
		characterAnimID=UINT32_MAX;

		playerID=EntityList_Add(&entityList, &camera.body, !camera.thirdPerson, MODEL_FIGHTER, TEXTURE_FIGHTER1+(2*fighterTexture[NUM_ENEMY]+0), TEXTURE_FIGHTER1+(2*fighterTexture[NUM_ENEMY]+1), ENTITYOBJECTTYPE_PLAYER, FighterTransform);
	}
	else if(strcmp(param, "first")==0||strcmp(param, "third")==0)
	{
		if(camera.mode!=CAMERA_MODE_CHARACTER)
		{
			ConsolePrint(console, "Not in character mode.");
			return;
		}

		const bool firstPerson=(strcmp(param, "first")==0);

		camera.orbitDistance=firstPerson?0.0f:30.0f;
		EntityList_SetNoRender(&entityList, characterEntityID, firstPerson);
	}
	else
		ConsolePrint(console, "Invalid parameter. Use 'on', 'off', 'first' or 'third'.");
}

// Initialization call from system main
bool Init(void)
{
	Input_PlatformInit();

	vkuMemAllocator_Init(&vkContext);

	LoadingScreenInit(&loadingScreen, NUM_ASSETS+12);

	//const uint32_t seed=time(NULL);
	const uint32_t seed=42;
	RandomSeed(seed);

	// TODO: This is a hack, fix it proper.
	if(config.isVR)
		swapchain.numImages=xrContext.swapchain[0].numImages;

	ConsoleInit(&console);
	ConsoleRegisterCommand(&console, "quit", Console_CmdQuit);
	ConsoleRegisterCommand(&console, "connect", Console_CmdConnect);
	ConsoleRegisterCommand(&console, "disconnect", Console_CmdDisconnect);
	ConsoleRegisterCommand(&console, "explode", Console_CmdExplode);
	ConsoleRegisterCommand(&console, "physics_record", Console_CmdPhysicsRecord);
	ConsoleRegisterCommand(&console, "character", Console_CmdCharacter);

	CameraInit(&camera, Vec3(0.0f, 0.0f, -100.0f), Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f));

	if(!Audio_Init())
	{
		DBGPRINTF(DEBUG_ERROR, "Init: Audio_Init failed.\n");
		return false;
	}

	SFX_Init();
	Music_Init();

	EntityList_Init(&entityList);
	Animation_Init(&animationSystem);

	// Load assets
	if(!AssetManagerLoad(assets, NUM_ASSETS))
		return false;

	InitNebulaVolume();
	LoadingScreenAdvance(&loadingScreen);

	// Create primary pipeline
	CreateLightingPipeline();
	LoadingScreenAdvance(&loadingScreen);

	// Create skybox pipeline
	CreateSkyboxPipeline();
	LoadingScreenAdvance(&loadingScreen);

	Lights_Init(&lights, 3, 512);
	lightTest1=Lights_Add(&lights, Vec3b(0.0f), 100.0f, Vec4(1.0f, 0.0f, 0.0f, 1.0f));
	lightTest2=Lights_Add(&lights, Vec3b(0.0f), 100.0f, Vec4(0.0f, 0.0f, 1.0f, 1.0f));
	lightBall=Lights_Add(&lights, bodies[BODY_HANGING_BALL].position, bodies[BODY_HANGING_BALL].radius*8.0f, Vec4(1.0f, 0.0f, 1.0f, 1.0f));

	Lights_SetShadow(&lights, lightTest1, true);
	Lights_SetShadow(&lights, lightTest2, true);
	Lights_SetShadow(&lights, lightBall, false);

	Lights_SetShadow(&lights, Lights_Add(&lights, Vec3(0.0f, -25.0f, 0.0f), 100.0f, Vec4(10.0f, 10.0f, 1.0f, 1.0f)), true);

	GenerateWorld();

	CreateSpherePipeline();
	LoadingScreenAdvance(&loadingScreen);
	CreateLinePipeline();
	LoadingScreenAdvance(&loadingScreen);
	CreateTrianglePipeline();
	LoadingScreenAdvance(&loadingScreen);
	CreateCubePipeline();
	LoadingScreenAdvance(&loadingScreen);

	// Create volumetric rendering pipeline
	CreateVolumePipeline();
	LoadingScreenAdvance(&loadingScreen);

	// Create shadow map pipeline
	CreateShadowPipeline();
	CreateShadowMap();
	LoadingScreenAdvance(&loadingScreen);

	// Create compositing pipeline
	CreateCompositePipeline();
	LoadingScreenAdvance(&loadingScreen);

	// Create primary frame buffers, depth image
	CreateFramebuffers(0);
	CreateCompositeFramebuffers(0);

	// Second eye framebuffer for VR
	if(config.isVR)
	{
		CreateFramebuffers(1);
		CreateCompositeFramebuffers(1);
	}

	// Set up particle system
	if(!ParticleSystem_Init(&particleSystem))
	{
		DBGPRINTF(DEBUG_ERROR, "Init: ParticleSystem_Init failed.\n");
		return false;
	}
	
	ParticleSystem_SetGravity(&particleSystem, 0.0f, 0.0f, 0.0f);
	em=ParticleSystem_AddEmitter(&particleSystem, Vec3(0.0f, 0.0f, -50.0f), Vec3b(0.0f), Vec3b(1.0f), Vec3b(0.0f), 10.0f, 1000, PARTICLE_EMITTER_BURST, NULL);

	// Set up emitter initial state and projectile rigid body parameters
	for(uint32_t i=0;i<MAX_EMITTERS;i++)
	{
		emitters[i].emitterID=UINT32_MAX;	// No assigned particle emitterID
		emitters[i].entityID=UINT32_MAX;	// No assigned entity ID
		emitters[i].life=-1.0f;		// No life

		const float radius=1.0f;
		const float mass=(1.0f/3000.0f)*(1.33333333f*PI*10.0f)*10.0f;
		const float inertia=0.4f*mass*(10.0f*10.0f);

		emitters[i].body=(RigidBody_t)
		{
			.position=Vec3b(0.0f),

			.velocity=Vec3b(0.0f),
			.force=Vec3b(0.0f),
			.mass=mass,
			.invMass=1.0f/mass,

			.orientation=Vec4(0.0f, 0.0f, 0.0f, 1.0f),
			.angularVelocity=Vec3b(0.0f),
			.inertia=inertia,
			.invInertia=1.0f/inertia,

			.restitution=1.0f,
			.friction=0.0f,

			.type=RIGIDBODY_SPHERE,
			.radius=radius,
		};
	}

	uint32_t uiWidth=0, uiHeight=0;
	VkRenderPass uiRenderPass=VK_NULL_HANDLE;

	if(config.isVR)
	{
		uiWidth=xrContext.uiSwapchain.extent.width;
		uiHeight=xrContext.uiSwapchain.extent.height;
		uiRenderPass=xrContext.uiRenderPass;
	}
	else
	{
		uiWidth=config.renderWidth;
		uiHeight=config.renderHeight;
		uiRenderPass=compositeRenderPass;
	}

	LoadingScreenAdvance(&loadingScreen);
	CreateLineGraphPipeline(uiRenderPass);
	CreateLineGraph(&frameTimes, 200, 0.1f, 0.0f, 1.0f/30.0f, Vec2(200.0f, 16.0f), Vec2(120.0f, config.renderHeight-32.0f), Vec4(0.5f, 0.5f, 0.0f, 1.0f));
	CreateLineGraph(&audioTimes, 200, 0.1f, 0.0f, 1.0f/30.0f, Vec2(200.0f, 16.0f), Vec2(120.0f, config.renderHeight-48.0f), Vec4(0.5f, 0.5f, 0.0f, 1.0f));
	CreateLineGraph(&physicsTimes, 200, 0.1f, 0.0f, 1.0f/30.0f, Vec2(200.0f, 16.0f), Vec2(120.0f, config.renderHeight-64.0f), Vec4(0.5f, 0.5f, 0.0f, 1.0f));

	Font_Init(&font, uiWidth, uiHeight, uiRenderPass);

	UI_Init(&UI, Vec2(0.0f, 0.0f), Vec2((float)uiWidth, (float)uiHeight), uiRenderPass);

	thirdPersonID=UI_AddCheckBox(&UI, Vec2(50, 50), 15, Vec3(1, 1, 1), UI_CONTROL_VISIBLE, "Third person camera", false);
	{
		UI_Control_t *temp=UI_FindControlByID(&UI, thirdPersonID);
		temp->zOrder=0;
		temp=UI_FindControlByID(&UI, temp->checkBox.titleTextID);
		temp->zOrder=0;
	}

#ifdef ANDROID
	leftThumbstickID=UI_AddVirtualStick(&UI, Vec2(200, 200), 64, Vec3(1, 1, 1), UI_CONTROL_VISIBLE, "MOVE");
	rightThumbstickID=UI_AddVirtualStick(&UI, Vec2(config.renderWidth-264, 200), 64, Vec3(1, 1, 1), UI_CONTROL_VISIBLE, "LOOK");

	UI_AddButton(&UI, Vec2(0.0f, UI.size.y-50.0f), Vec2(100.0f, 50.0f), Vec3(0.25f, 0.25f, 0.25f), UI_CONTROL_VISIBLE, "Random", (UIControlCallback)GenerateWorld);
	UI_AddButton(&UI, Vec2(0.0f, UI.size.y-100.0f), Vec2(100.0f, 50.0f), Vec3(0.25f, 0.25f, 0.25f), UI_CONTROL_VISIBLE, "Fire", (UIControlCallback)Fire);
#endif

	windowID=UI_AddWindow(&UI, Vec2(UI.size.x-450, UI.size.y-50), Vec2(400, 128), Vec3(0.1, 0.1, 0.1), UI_CONTROL_VISIBLE, "Controls");
	{
		UI_Control_t *temp=UI_FindControlByID(&UI, windowID);
		temp->zOrder=1;
		temp=UI_FindControlByID(&UI, temp->checkBox.titleTextID);
		temp->zOrder=1;
	}

	uint32_t playButton=UI_AddButton(&UI,
				 Vec2(0, -50),							// Position
				 Vec2(100, 50),							// Size
				 Vec3(0.25f, 0.25f, 0.25f),				// Color
				 UI_CONTROL_VISIBLE,					// Not hidden
				 "Play",								// Title text
				 StartStreamCallback);					// Callback
	uint32_t pauseButton=UI_AddButton(&UI,
				 Vec2(100, -50),						// Position
				 Vec2(100, 50),							// Size
				 Vec3(0.25f, 0.25f, 0.25f),				// Color
				 UI_CONTROL_VISIBLE,					// Not hidden
				 "Pause",								// Title text
				 StopStreamCallback);					// Callback
	uint32_t prevButton=UI_AddButton(&UI,
				 Vec2(200, -50),						// Position
				 Vec2(100, 50),							// Size
				 Vec3(0.25f, 0.25f, 0.25f),				// Color
				 UI_CONTROL_VISIBLE,					// Not hidden
				 "Prev",								// Title text
				 PrevTrackCallback);					// Callback
	uint32_t nextButton=UI_AddButton(&UI,
				 Vec2(300, -50),						// Position
				 Vec2(100, 50),							// Size
				 Vec3(0.25f, 0.25f, 0.25f),				// Color
				 UI_CONTROL_VISIBLE,					// Not hidden
				 "Next",								// Title text
				 NextTrackCallback);					// Callback
	currentTrack=UI_AddText(&UI, Vec2(0, -58), 16.0f, Vec3b(1.0f), UI_CONTROL_VISIBLE, "NULL");
	volumeID=UI_AddBarGraph(&UI,
				Vec2(0, -96),							// Position
				Vec2(400, 30),							// Size
				Vec3(0.1f, 1.0f, 0.1f),					// Color
				UI_CONTROL_VISIBLE,						// Not hidden
				"Volume",								// Title text
				UI_CONTROL_MODIFIABLE,					// Control is modifiable
				UI_CONTROL_HORIZONTAL,					// Bar is horizontal
				0.0f, 1.0f, 0.125f);					// min/max/initial value
	colorShiftID=UI_AddBarGraph(&UI,
				Vec2(0, -128),							// Position
				Vec2(400, 30),							// Size
				Vec3(0.1f, 0.1f, 1.0f),					// Color
				UI_CONTROL_VISIBLE,						// Not hidden
				"Cloud Color Shift",					// Title text
				UI_CONTROL_MODIFIABLE,					// Control is modifiable
				UI_CONTROL_HORIZONTAL,					// Bar is horizontal
				0.0f, 1.0f, 0.45f);						// min/max/initial value

	UI_WindowAddControl(&UI, windowID, playButton);
	UI_WindowAddControl(&UI, windowID, pauseButton);
	UI_WindowAddControl(&UI, windowID, prevButton);
	UI_WindowAddControl(&UI, windowID, nextButton);
	UI_WindowAddControl(&UI, windowID, currentTrack);
	UI_WindowAddControl(&UI, windowID, volumeID);
	UI_WindowAddControl(&UI, windowID, colorShiftID);

	UI_AddSprite(&UI, Vec2(UI.size.x/2.0f, UI.size.y/2.0f), Vec2(64.0f, 64.0f), Vec3b(1.0f), UI_CONTROL_VISIBLE, &AssetManager_GetAsset(assets, TEXTURE_CROSSHAIR)->image, 0.0f);

	playerHealthID=UI_AddBarGraph(&UI,
								Vec2(5, 5),							// Position
								Vec2(400, 30),							// Size
								Vec3(1.0f, 0.1f, 0.1f),					// Color
								UI_CONTROL_VISIBLE,						// Not hidden
								"Player Health",						// Title text
								UI_CONTROL_READONLY,					// Control is modifiable
								UI_CONTROL_HORIZONTAL,					// Bar is horizontal
								0.0f, 100.0f, 100.0f);					// min/max/initial value

	consoleBackground=UI_AddSprite(&UI, Vec2(UI.size.x/2.0f, 100.0f-24.0f+(16.0f*6.0f/2.0f)), Vec2(UI.size.x, 16.0f*6.0f), Vec3b(1.0f), UI_CONTROL_HIDDEN, &AssetManager_GetAsset(assets, TEXTURE_CONSOLEBG)->image, 0.0f);

	cursorID=UI_AddCursor(&UI, Vec2(0.0f, 0.0f), 16.0f, Vec3b(1.0f), UI_CONTROL_VISIBLE);

	// Other per-frame data
	for(uint32_t i=0;i<FRAMES_IN_FLIGHT;i++)
	{
		// Create needed fence and semaphore for rendering
		// Wait fence for command queue, to signal when we can submit commands again
		vkCreateFence(vkContext.device, &(VkFenceCreateInfo) {.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags=VK_FENCE_CREATE_SIGNALED_BIT }, VK_NULL_HANDLE, &perFrame[i].frameFence);

		// Semaphore for image presentation, to signal when we can present again
		vkCreateSemaphore(vkContext.device, &(VkSemaphoreCreateInfo) {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext=VK_NULL_HANDLE }, VK_NULL_HANDLE, &perFrame[i].completeSemaphore);

		// Per-frame descriptor pool for main thread
		vkCreateDescriptorPool(vkContext.device, &(VkDescriptorPoolCreateInfo)
		{
			.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
			.maxSets=1024, // Max number of descriptor sets that can be allocated from this pool
			.poolSizeCount=4,
			.pPoolSizes=(VkDescriptorPoolSize[])
			{
				{
					.type=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
					.descriptorCount=1024, // Max number of this descriptor type that can be in each descriptor set?
				},
				{
					.type=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
					.descriptorCount=1024,
				},
				{
					.type=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
					.descriptorCount=1024,
				},
				{
					.type=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
					.descriptorCount=1024,
				},
			},
		}, VK_NULL_HANDLE, &perFrame[i].descriptorPool);

		// Create per-frame command pools
		vkCreateCommandPool(vkContext.device, &(VkCommandPoolCreateInfo)
		{
			.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
			.flags=0,
			.queueFamilyIndex=vkContext.graphicsQueueIndex,
		}, VK_NULL_HANDLE, &perFrame[i].commandPool);

		// Allocate the command buffers we will be rendering into
		vkAllocateCommandBuffers(vkContext.device, &(VkCommandBufferAllocateInfo)
		{
			.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
			.commandPool=perFrame[i].commandPool,
			.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,
			.commandBufferCount=1,
		}, &perFrame[i].commandBuffer);

		vkAllocateCommandBuffers(vkContext.device, &(VkCommandBufferAllocateInfo)
		{
			.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
			.commandPool=perFrame[i].commandPool,
			.level=VK_COMMAND_BUFFER_LEVEL_SECONDARY,
			.commandBufferCount=2,
		}, perFrame[i].secCommandBuffer);
	}

	// Set up and initialize threads
	for(uint32_t i=0;i<NUM_THREADS;i++)
	{
		Thread_Init(&thread[i]);
		Thread_AddConstructor(&thread[i], Thread_Constructor, (void *)&threadData[i]);
		Thread_AddDestructor(&thread[i], Thread_Destructor, (void *)&threadData[i]);
		Thread_Start(&thread[i]);
	}

	// Synchronization barrier, count is number of threads+main thread
	ThreadBarrier_Init(&threadBarrier, NUM_THREADS+1);

	// Thread for physics, and sync barrier
	Thread_Init(&threadPhysics);
	Thread_Start(&threadPhysics);
	ThreadBarrier_Init(&physicsThreadBarrier, 2);

	DestroyLoadingScreen(&loadingScreen);

	if(!Zone_VerifyHeap(zone))
		exit(-1);

	DBGPRINTF(DEBUG_WARNING, "\nCurrent vulkan zone memory allocations:\n");
	vkuMemAllocator_Print();

	return true;
}

bool CreateFramebuffers(uint32_t eye)
{
	VkImageFormatProperties imageFormatProps;
	VkResult result;

	config.depthFormat=VK_FORMAT_D32_SFLOAT;
	result=vkGetPhysicalDeviceImageFormatProperties(vkContext.physicalDevice,
													config.depthFormat,
													VK_IMAGE_TYPE_2D,
													VK_IMAGE_TILING_OPTIMAL,
													VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,
													0,
													&imageFormatProps);

	if(result!=VK_SUCCESS)
	{
		config.depthFormat=VK_FORMAT_D24_UNORM_S8_UINT;
		result=vkGetPhysicalDeviceImageFormatProperties(vkContext.physicalDevice, config.depthFormat, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT, 0, &imageFormatProps);

		if(result!=VK_SUCCESS)
		{
			DBGPRINTF(DEBUG_ERROR, "CreateFramebuffers: No suitable depth format found.\n");
			return false;
		}
	}

	vkuCreateTexture2D(&vkContext, &colorImage[eye], config.renderWidth, config.renderHeight, config.colorFormat, config.MSAA);
	vkuCreateTexture2D(&vkContext, &depthImage[eye], config.renderWidth, config.renderHeight, config.depthFormat, config.MSAA);
	vkuCreateTexture2D(&vkContext, &colorResolve[eye], config.renderWidth, config.renderHeight, config.colorFormat, VK_SAMPLE_COUNT_1_BIT);

	VkCommandBuffer commandBuffer=vkuOneShotCommandBufferBegin(&vkContext);
	vkuTransitionLayout(commandBuffer, colorImage[eye].image, 1, 0, 1, 0, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	vkuTransitionLayout(commandBuffer, depthImage[eye].image, 1, 0, 1, 0, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	vkuTransitionLayout(commandBuffer, colorResolve[eye].image, 1, 0, 1, 0, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	vkuOneShotCommandBufferEnd(&vkContext, commandBuffer);

	vkCreateFramebuffer(vkContext.device, &(VkFramebufferCreateInfo)
	{
		.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
		.renderPass=renderPass,
		.attachmentCount=3,
		.pAttachments=(VkImageView[]){ colorImage[eye].imageView, depthImage[eye].imageView, colorResolve[eye].imageView },
		.width=config.renderWidth,
		.height=config.renderHeight,
		.layers=1,
	}, 0, &framebuffer[eye]);

	return true;
}

void DestroyFramebuffers(void)
{
	vkuDestroyImageBuffer(&vkContext, &colorImage[0]);
	vkuDestroyImageBuffer(&vkContext, &depthImage[0]);
	vkuDestroyImageBuffer(&vkContext, &colorResolve[0]);

	vkDestroyFramebuffer(vkContext.device, framebuffer[0], VK_NULL_HANDLE);

	if(config.isVR)
	{
		vkuDestroyImageBuffer(&vkContext, &colorImage[1]);
		vkuDestroyImageBuffer(&vkContext, &depthImage[1]);
		vkuDestroyImageBuffer(&vkContext, &colorResolve[1]);

		vkDestroyFramebuffer(vkContext.device, framebuffer[1], VK_NULL_HANDLE);
	}
}

// Rebuild Vulkan swapchain and related data
void RecreateSwapchain(void)
{
	if(config.isVR)
		return;

	// Wait for the device to complete any pending work
	vkDeviceWaitIdle(vkContext.device);

	// To resize a surface, we need to destroy and recreate anything that's tied to the surface.
	// This is basically just the swapchain, framebuffers, depth buffers, and semaphores (since they can't be just reset like fences).

	for(uint32_t i=0;i<FRAMES_IN_FLIGHT;i++)
	{
		vkDestroyFence(vkContext.device, perFrame[i].frameFence, VK_NULL_HANDLE);
		vkCreateFence(vkContext.device, &(VkFenceCreateInfo) {.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags=VK_FENCE_CREATE_SIGNALED_BIT }, VK_NULL_HANDLE, &perFrame[i].frameFence);

		vkDestroySemaphore(vkContext.device, perFrame[i].completeSemaphore, VK_NULL_HANDLE);
		vkCreateSemaphore(vkContext.device, &(VkSemaphoreCreateInfo) {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext=VK_NULL_HANDLE }, VK_NULL_HANDLE, &perFrame[i].completeSemaphore);
	}

	// swapchain, framebuffer, and depth buffer destruction
	DestroyFramebuffers();
	DestroyCompositeFramebuffers();

	// Recreate the swapchain, vkuCreateSwapchain will see that there is an existing swapchain and deal accordingly.
	vkuCreateSwapchain(&vkContext, &swapchain, VK_TRUE);

	config.renderWidth=max(2, swapchain.extent.width);
	config.renderHeight=max(2, swapchain.extent.height);

	UI.size.x=(float)config.renderWidth;
	UI.size.y=(float)config.renderHeight;

	// Recreate the framebuffer
	CreateFramebuffers(0);
	CreateCompositeFramebuffers(0);

	if(config.isVR)
	{
		CreateFramebuffers(1);
		CreateCompositeFramebuffers(1);
	}
}

// Destroy call from system main
void Destroy(void)
{
	vkDeviceWaitIdle(vkContext.device);

	Lights_Destroy(&lights);

	PhysicsRecorder_Shutdown();

	ClientNetwork_Destroy();

	EntityList_Destroy(&entityList);
	Animation_Destroy(&animationSystem);

	Audio_Destroy();
	SFX_Destroy();
	Music_Destroy();


	if(config.isVR)
		xruDestroy(&xrContext);

	for(uint32_t i=0;i<NUM_THREADS;i++)
		Thread_Destroy(&thread[i]);

	Thread_Destroy(&threadPhysics);

	if(vkContext.pipelineCache)
	{
		DBGPRINTF(DEBUG_INFO, "\nWriting pipeline cache to disk...\n");

		size_t PipelineCacheSize=0;
		vkGetPipelineCacheData(vkContext.device, vkContext.pipelineCache, &PipelineCacheSize, VK_NULL_HANDLE);

		uint8_t *PipelineCacheData=(uint8_t *)Zone_Malloc(zone, PipelineCacheSize);

		if(PipelineCacheData)
		{
			FILE *Stream=fopen("pipelinecache.bin", "wb");

			if(Stream)
			{
				vkGetPipelineCacheData(vkContext.device, vkContext.pipelineCache, &PipelineCacheSize, PipelineCacheData);
				fwrite(PipelineCacheData, 1, PipelineCacheSize, Stream);
				fclose(Stream);
				Zone_Free(zone, PipelineCacheData);
			}
			else
			{
				Zone_Free(zone, PipelineCacheData);
				DBGPRINTF(DEBUG_ERROR, "Failed to open file handle to write pipeline cache data.\n");
			}
		}
		else
			DBGPRINTF(DEBUG_ERROR, "Failed to allocate memory for pipeline cache data.\n");
	}

	DestroyLineGraphPipeline();
	DestroyLineGraph(&frameTimes);
	DestroyLineGraph(&audioTimes);
	DestroyLineGraph(&physicsTimes);

	// Compositing pipeline
	DestroyComposite();
	//////////

	// Particle system destruction
	ParticleSystem_Destroy(&particleSystem);
	//////////

	// Skybox destruction
	DestroySkybox();
	//////////

	// Lighting pipeline destruction
	DestroyLighting();
	//////////

	// Debug object pipeline destruction
	DestroyLine();
	DestroySphere();
	DestroyTriangle();
	DestroyCube();
	//////////

	// UI destruction
	UI_Destroy(&UI);
	//////////

	// Font destruction
	Font_Destroy(&font);
	//////////

	// Assets from manager
	AssetManagerDestroy(assets, NUM_ASSETS);
	//////////

	// Shadow map destruction
	DestroyShadow();
	//////////

	// Volume rendering
	DestroyVolume();
	//////////

	vkDestroyRenderPass(vkContext.device, renderPass, VK_NULL_HANDLE);

	// swapchain, framebuffer, and depth buffer destruction
	vkuDestroyImageBuffer(&vkContext, &colorImage[0]);
	vkuDestroyImageBuffer(&vkContext, &colorResolve[0]);
	vkuDestroyImageBuffer(&vkContext, &depthImage[0]);

	vkDestroyFramebuffer(vkContext.device, framebuffer[0], VK_NULL_HANDLE);

	if(config.isVR)
	{
		vkuDestroyImageBuffer(&vkContext, &colorImage[1]);
		vkuDestroyImageBuffer(&vkContext, &colorResolve[1]);
		vkuDestroyImageBuffer(&vkContext, &depthImage[1]);

		vkDestroyFramebuffer(vkContext.device, framebuffer[1], VK_NULL_HANDLE);
	}

	for(uint32_t i=0;i<FRAMES_IN_FLIGHT;i++)
	{
		// Destroy sync objects
		vkDestroyFence(vkContext.device, perFrame[i].frameFence, VK_NULL_HANDLE);

		vkDestroySemaphore(vkContext.device, perFrame[i].completeSemaphore, VK_NULL_HANDLE);

		// Destroy main thread descriptor pools
		vkDestroyDescriptorPool(vkContext.device, perFrame[i].descriptorPool, VK_NULL_HANDLE);

		// Destroy command pools
		vkDestroyCommandPool(vkContext.device, perFrame[i].commandPool, VK_NULL_HANDLE);
	}

	vkuDestroySwapchain(&vkContext, &swapchain);
	//////////

	DBGPRINTF(DEBUG_INFO, "Remaining Vulkan memory blocks:\n");
	vkuMemAllocator_Print();
	vkuMemAllocator_Destroy();
}
