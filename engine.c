#include <float.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio/acoustics.h"
#include "audio/audio.h"
#include "audio/music.h"
#include "audio/sfx.h"
#include "camera/camera.h"
#include "console/console.h"
#include "font/font.h"
#include "game/asteroids.h"
#include "game/character.h"
#include "game/enemy.h"
#include "game/menu.h"
#include "image/image.h"
#include "input/input.h"
#include "lights/lights.h"
#include "math/math.h"
#include "model/banim.h"
#include "model/bmodel.h"
#include "network/net_entity.h"
#include "network/net_game.h"
#include "network/net_host.h"
#include "network/net_replication.h"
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
#include "engine.h"
#include "render.h"

#define ASSEMBLY_DEF
#include "assembly.h"

// VR context (if running in VR mode)
XruContext_t xrContext;

// Vulkan instance handle and context structs
VkInstance vkInstance;
VkuContext_t vkContext;

// Camera data
Camera_t camera;
frustum cameraFrustum;

static float physicsTime=0.0f;

#define PHYSICS_MAX_STEPS 8

// Main particle system struct
ParticleSystem_t particleSystem;

PhyParticleEmitter_t emitters[MAX_EMITTERS]={ 0 };

BVH_t bvh;

LoadingScreen_t loadingScreen;

Lights_t lights;
uint32_t lightTest1=UINT32_MAX;
uint32_t lightTest2=UINT32_MAX;
uint32_t lightBall=UINT32_MAX;

EntityList_t *entityList;

AnimationSystem_t animationSystem;

Character_t character;
uint32_t characterEntityID=UINT32_MAX;
uint32_t characterAnimID=UINT32_MAX;
IK_t characterIK;

// Thread stuff
typedef struct
{
	uint32_t index;
	float deltaTime;
	bool playAcousticTest;
} PhysicsJob_t;

static PhysicsJob_t physicsJob;
static ThreadWorker_t threadPhysics;
ThreadBarrier_t physicsThreadBarrier;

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

static TrackedAcousticSample_t trackedAcousticSamples[MAX_TRACKED_ACOUSTIC_SAMPLES];
//////

// UI Stuff
Font_t font;
UI_t UI;
GameMenu_t gameMenu;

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

bool isConnected=false;
NetHost_t *client;
NetRepClient_t repClient;
NetEntityClient_t netEntities;
static uint32_t playerStateSequence=0;
static void UpdateNetShots(void);
static uint32_t impulsesApplied=0;
static double playerStateTimer=0.0;

static void GameMenu_MainGame(void *userData)
{
	(void)userData;
	pausePhysics=true;
	GameMenu_ShowMain(&gameMenu);
}

static void GameMenu_NewGame(void *userData)
{
	(void)userData;
	GenerateWorld();
}

static void GameMenu_PauseGame(void *userData)
{
	(void)userData;
	pausePhysics=true;
}

static void GameMenu_ResumeGame(void *userData)
{
	(void)userData;
	pausePhysics=false;
}

static void GameMenu_QuitGame(void *userData)
{
	(void)userData;
	isDone=true;
}

static void PlayAcousticSample(Sample_t *sample, const vec3 source, const RigidBody_t *sourceBody);

static void GameMenu_Boom(void *userData)
{
	(void)userData;
	DBGPRINTF(DEBUG_ERROR, "BOOM.\n");
	PlayAcousticSample(&AssetManager_GetAsset(assets, SOUND_EXPLODE1)->sound, Vec3_Addv(character.body.position, Vec3_Muls(character.facing, 10.0f)), NULL);
}

static const GameMenuActionBinding_t gameMenuActions[]=
{
	{ .name="boom", .callback=GameMenu_Boom },
	{ .name="main", .callback=GameMenu_MainGame },
	{ .name="newgame", .callback=GameMenu_NewGame }
};

Camera_t enemy[NUM_ENEMY];
Enemy_t enemyAI[NUM_ENEMY];

uint32_t fighterTexture[NUM_ENEMY+1]={ 0 };
int32_t enemyView=-1;
uint32_t playerID=UINT32_MAX;

LineGraph_t frameTimes, audioTimes, physicsTimes;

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

	for(uint32_t i=0;i<entityList->entityCount;i++)
	{
		if(entityList->entities[i].body==sourceBody&&!entityList->entities[i].remove)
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
		Audio_UpdateSampleAcoustic(tracked->handle, tracked->source, listener, &bvh, entityList, sourceBody, GetAcousticListenerBody(), &response);

		tracked->lastSource=tracked->source;
		tracked->lastListener=listener;
		tracked->nextPeriodicRefreshAt=now+ACOUSTIC_PERIODIC_REFRESH_INTERVAL;
	}
}

static void PlayAcousticSample(Sample_t *sample, const vec3 source, const RigidBody_t *sourceBody)
{
	AudioAcousticResponse_t response;
	const vec3 listener=camera.body.position;
	const AudioAcousticHandle_t handle=Audio_PlaySampleAcousticTracked(sample, false, 1.0f, source, listener, &bvh, entityList, sourceBody, GetAcousticListenerBody(), &response);

	if(handle.channel==UINT32_MAX)
		return;

	TrackAcousticSample(handle, sample, source, sourceBody, listener);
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

	BVH_QueryAABB(&bvh, entityList, (aabb) { Vec3_Subs(volume->position, extent), Vec3_Adds(volume->position, extent) }, HeadroomCallback, &query);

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

	if(!BVH_Raycast(&bvh, entityList, origin, Vec3_Muls(up, -1.0f), reach, body, &hit))
		return false;

	// How much higher or lower than flat the ground is under this foot, in model units
	const float groundDelta=Vec3_Dot(Vec3_Subv(hit.point, ground), up)/WORLD_SCALE;

	target->position=Vec3_Addv(chainTip, Vec3_Muls(ik->up, groundDelta));

	return true;
}

static void CharacterSetupIK(Animator_t *animator)
{
	static const char *legL[]={ "thigh_l", "calf_l", "foot_l" };
	static const char *legR[]={ "thigh_r", "calf_r", "foot_r" };

	IK_Init(&characterIK, animator);
	IK_AddChain(&characterIK, legL, 3, CharacterFootTarget, &character);
	IK_AddChain(&characterIK, legR, 3, CharacterFootTarget, &character);

	IK_SetBody(&characterIK, "pelvis", IK_BODY_LOWEST);
}

// Build up random data for skybox and asteroid field
void GenerateWorld(void)
{
	if(isConnected&&camera.mode==CAMERA_MODE_CHARACTER)
	{
		camera.body.position=character.body.position;
		camera.body.orientation=character.body.orientation;
	}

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

	if(!isConnected)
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

	EntityList_Clear(entityList);
	playerID=UINT32_MAX;
	Animation_Clear(&animationSystem);

	character.active=false;
	characterEntityID=UINT32_MAX;
	characterAnimID=UINT32_MAX;

	if(isConnected)
	{
		CameraSetFlight(&camera);
	}
	else
	{
		const BModel_t *model=&AssetManager_GetAsset(assets, MODEL_TEST)->model;
		const float height=(model->bBoxMax.y-model->bBoxMin.y)*WORLD_SCALE;

		const vec3 spawn=Vec3_Addv(bodies[BODY_MAIN_FLOOR_PLATFORM].position, Vec3(0.0f, bodies[BODY_MAIN_FLOOR_PLATFORM].size.y+height*0.5f+2.0f, bodies[BODY_MAIN_FLOOR_PLATFORM].size.z*0.75f));

		Character_Init(&character, spawn, Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, -1.0f), height);
		character.headroomFunc=CharacterHeadroom;

		characterEntityID=EntityList_Add(entityList, &character.body, false, MODEL_TEST, TEXTURE_CUBE, TEXTURE_CUBE_NORMAL, ENTITYOBJECTTYPE_PLAYER, CharacterTransform);
		characterAnimID=EntityList_AddAnimator(entityList, characterEntityID);

		Animator_t *animator=Animation_Get(&animationSystem, characterAnimID);

		if(animator)
			CharacterSetupIK(animator);

		character.active=true;

		CameraFollowBody(&camera, &character.body, Character_GetEyeOffset(&character), 0.0f);
		camera.orbitDistance=30.0f;
	}

	// Set up entities to be processed
	if(!isConnected)
	{
		for(uint32_t i=0;i<numAsteroids;i++)
			asteroidModels[i].entityID=EntityList_Add(entityList, &asteroids[i], false, asteroidModels[i].modelID, asteroidModels[i].tex0ID, asteroidModels[i].tex1ID, ENTITYOBJECTTYPE_FIELD, AsteroidTransform);

		for(uint32_t i=0;i<sizeof(bodies)/sizeof(RigidBody_t);i++)
		{
			if(bodies[i].type==RIGIDBODY_OBB)
				EntityList_Add(entityList, &bodies[i], false, MODEL_CUBE, TEXTURE_CUBE, TEXTURE_CUBE_NORMAL, ENTITYOBJECTTYPE_FIELD, CubeTransform);
			else if(bodies[i].type==RIGIDBODY_SPHERE)
				EntityList_Add(entityList, &bodies[i], false, MODEL_SPHERE, TEXTURE_CUBE, TEXTURE_CUBE_NORMAL, ENTITYOBJECTTYPE_FIELD, SphereTransform);
			else if(bodies[i].type==RIGIDBODY_CAPSULE)
				EntityList_Add(entityList, &bodies[i], true, 0, 0, 0, ENTITYOBJECTTYPE_FIELD, NULL);
		}

		// for(uint32_t i=0;i<NUM_ENEMY;i++)
		// 	EntityList_Add(entityList, &enemy[i].body, false, MODEL_FIGHTER, TEXTURE_FIGHTER1+(2*fighterTexture[i]+0), TEXTURE_FIGHTER1+(2*fighterTexture[i]+1), ENTITYOBJECTTYPE_PLAYER, FighterTransform);

		for(uint32_t i=0;i<entityList->entityCount;i++)
		{
			Entity_t *entity=&entityList->entities[i];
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

// Emitter callback for the launched emitter's particles
void emitterCallback(uint32_t index, uint32_t numParticles, Particle_t *particle)
{
	particle->position=Vec3b(0.0f);

	// Simple -1.0 to 1.0 random spherical pattern, scaled by 100, fairly short lifespan.
	vec3 velocity=Vec3(RandFloat()*2.0f-1.0f, RandFloat()*2.0f-1.0f, RandFloat()*2.0f-1.0f);
	Vec3_Normalize(&velocity);
	particle->velocity=Vec3_Muls(velocity, 10.0f);

	particle->life=RandFloat()*0.25f+0.01f;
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
				EntityList_Remove(entityList, physicsEmitter->entityID);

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
		if(!isConnected)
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
				for(uint32_t i=0;i<entityList->entityCount;i++)
				{
					PhysicsRecorder_LogEntity(&entityList->entities[i]);

					PhysicsIntegrate(entityList->entities[i].body, dt);
				}

				// Run broadphase collision with BVH
				memset(manifoldList, 0, sizeof(manifoldList));
				numManifolds=0;

				EntityList_RecalculateBounds(entityList);
				EntityList_Rebuild(entityList);

				BVH_Build(&bvh, entityList);
				UpdateTrackedAcousticSamples(camera.body.position);

#if 1
				// Fire "laser beam"
				if(isControlPressed)
				{
					const float laserRange=10000000000.0f;
					BVHRayHit_t hit;

					if(BVH_Raycast(&bvh, entityList, Vec3_Addv(camera.body.position, Vec3_Muls(camera.forward, camera.body.radius)), camera.forward, laserRange, NULL, &hit)&&hit.distance>0.0f)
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
				for(uint32_t i=0;i<entityList->entityCount;i++)
				{
					if(entityList->entities[i].isAttractor)
						BVH_QueryAABB(&bvh, entityList, PadAABB(entityList->entities[i].bounds, entityList->entities[i].influenceRadius), AttractorQuery, &entityList->entities[i]);
				}

				BVH_Test(&bvh, entityList, TestCollision);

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
			NetEntity_Smooth(&netEntities, &repClient, dt);
			UpdateNetShots();

			EntityList_RecalculateBounds(entityList);
			EntityList_Rebuild(entityList);
		}

		// Keep the flight camera and active character body moving when local simulation is paused or networked.
		if(pausePhysics||isConnected)
		{
			PhysicsIntegrate(&camera.body, dt);

			if(character.active)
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

// Particle trails for projectiles the server owns
static struct
{
	bool used;
	uint32_t entityID, emitterID;
	const RigidBody_t *body;
} netShots[MAX_EMITTERS];

void Net_Fire(vec3 position, vec3 velocity)
{
	NetGameFire_t fire={ .type=NETGAME_FIRE };
	memcpy(fire.position, &position, sizeof(fire.position));
	memcpy(fire.velocity, &velocity, sizeof(fire.velocity));

	if(client)
		NetHost_Send(client, 0, NET_RELIABLE, &fire, sizeof(fire));
}

static void AddNetShot(uint32_t entityID, const RigidBody_t *body)
{
	for(uint32_t i=0;i<MAX_EMITTERS;i++)
	{
		if(netShots[i].used)
			continue;

		vec3 color=Vec3(RandFloat(), RandFloat(), RandFloat());
		Vec3_Normalize(&color);

		const uint32_t emitterID=ParticleSystem_AddEmitter(&particleSystem, body->position, Vec3_Muls(body->velocity, 0.75f), Vec3b(0.0f), Vec3_Muls(color, 100.0f), 5.0f, 500, PARTICLE_EMITTER_CONTINOUS, emitterCallback);

		if(emitterID==UINT32_MAX)
			return;

		netShots[i].used=true;
		netShots[i].entityID=entityID;
		netShots[i].emitterID=emitterID;
		netShots[i].body=body;

		Audio_PlaySample(&AssetManager_GetAsset(assets, RandRange(SOUND_PEW1, SOUND_PEW3))->sound, false, 1.0f, body->position);
		return;
	}
}

// Move trails with their projectiles, and drop them when the projectile is gone
static void UpdateNetShots(void)
{
	for(uint32_t i=0;i<MAX_EMITTERS;i++)
	{
		if(!netShots[i].used)
			continue;

		const Entity_t *entity=EntityList_FindByID(entityList, netShots[i].entityID);

		if(!entity||entity->remove||entity->body!=netShots[i].body)
		{
			ParticleSystem_DeleteEmitter(&particleSystem, netShots[i].emitterID);
			netShots[i].used=false;
			continue;
		}

		for(uint32_t j=0;j<List_GetCount(&particleSystem.emitters);j++)
		{
			ParticleEmitter_t *emitter=(ParticleEmitter_t *)List_GetPointer(&particleSystem.emitters, j);

			if(emitter->ID==netShots[i].emitterID)
			{
				emitter->position=netShots[i].body->position;
				break;
			}
		}
	}
}

static uint32_t CreateNetEntity(uint32_t objectType, uint32_t modelID, RigidBody_t *body)
{
	// Other players: modelID is their client number
	if(objectType==ENTITYOBJECTTYPE_PLAYER)
	{
		const uint32_t texture=TEXTURE_FIGHTER1+2*(modelID%8);

		return EntityList_Add(entityList, body, false, MODEL_FIGHTER, texture+0, texture+1, ENTITYOBJECTTYPE_PLAYER, FighterTransform);
	}

	if(objectType==ENTITYOBJECTTYPE_PROJECTILE)
	{
		const uint32_t entityID=EntityList_Add(entityList, body, true, 0, 0, 0, ENTITYOBJECTTYPE_PROJECTILE, NULL);

		if(entityID!=UINT32_MAX)
			AddNetShot(entityID, body);

		return entityID;
	}

	uint32_t model=MODEL_ASTEROID1+modelID;
	uint32_t tex0ID=TEXTURE_ASTEROID1+(2*modelID+0);
	uint32_t tex1ID=TEXTURE_ASTEROID1+(2*modelID+1);

	EntityTransformFunc transform=NULL;

	if(objectType==ENTITYOBJECTTYPE_FIELD)
		transform=AsteroidTransform;

	return EntityList_Add(entityList, body, false, model, tex0ID, tex1ID, (EntityObjectType_e)objectType, transform);
}

static void Net_Disconnect(void)
{
	if(!client)
		return;

	NetHost_Destroy(client);
	client=NULL;

	if(isConnected)
	{
		NetRepClient_Reset(&repClient);
		UpdateNetShots();	// Removes their trails
		isConnected=false;	// Must be cleared before regenerating
		GenerateWorld();
	}
}

void NetLoop(void)
{
	if(client)
	{
		bool lost=false;
		double now=GetClock();

		NetHost_Receive(client, now);
		NetMsg_t msg={ 0 };

		while(NetHost_Poll(client, &msg))
		{
			if(msg.type==NETMSG_CONNECT)
			{
				// Clears the local world and switches to the flight camera
				isConnected=true;
			}
			else if(msg.size==sizeof(NetGameSeed_t)&&msg.data[0]==NETGAME_SEED)
			{
				NetGameSeed_t seedMessage;
				memcpy(&seedMessage, msg.data, sizeof(seedMessage));

				DBGPRINTF(DEBUG_INFO, "Seed: %d\n", seedMessage.seed);
				RandomSeed(seedMessage.seed);
				GenerateWorld();
				lights.lights.size=0;

				netEntities.list=entityList;
				netEntities.create=CreateNetEntity;
				netEntities.ownedID=UINT32_MAX;
				NetRepClient_Init(&repClient, NetEntity_Callbacks(&netEntities));
				playerStateSequence=0;
				impulsesApplied=0;
			}
			else if(msg.type==NETMSG_DISCONNECT)
				lost=true;
			else if(msg.size==sizeof(NetGameYourID_t)&&msg.data[0]==NETGAME_YOUR_ID)
			{
				NetGameYourID_t yourID;
				memcpy(&yourID, msg.data, sizeof(yourID));
				netEntities.ownedID=yourID.entityID;
			}
			else if(msg.size==sizeof(NetGameImpulse_t)&&msg.data[0]==NETGAME_IMPULSE)
			{
				NetGameImpulse_t impulse;
				memcpy(&impulse, msg.data, sizeof(impulse));

				camera.body.velocity=Vec3_Addv(camera.body.velocity, Vec3(impulse.velocity[0], impulse.velocity[1], impulse.velocity[2]));
				camera.body.angularVelocity=Vec3_Addv(camera.body.angularVelocity, Vec3(impulse.angularVelocity[0], impulse.angularVelocity[1], impulse.angularVelocity[2]));
				impulsesApplied++;
			}
			else
				NetRepClient_Message(&repClient, &msg);
		}

		if(lost)
			Net_Disconnect();
		else
		{
			// Report where we are
			if(isConnected&&now>=playerStateTimer)
			{
				playerStateTimer=now+NETGAME_STATE_RATE;

				NetGamePlayerState_t report={ .type=NETGAME_PLAYER_STATE, .sequence=++playerStateSequence, .impulses=impulsesApplied };
				memcpy(report.state.position, &camera.body.position, sizeof(report.state.position));
				memcpy(report.state.velocity, &camera.body.velocity, sizeof(report.state.velocity));
				memcpy(report.state.orientation, &camera.body.orientation, sizeof(report.state.orientation));
				memcpy(report.state.angularVelocity, &camera.body.angularVelocity, sizeof(report.state.angularVelocity));

				NetHost_Send(client, 0, NET_UNRELIABLE, &report, sizeof(report));
			}

			NetHost_Flush(client, now);
		}
	}
}

// Render call from system main event loop
void MainLoop(void)
{
	static uint32_t index=0, imageIndex[3]={ 0, 0, 0 };
	static bool acousticTestKeyWasPressed=false;

	NetLoop();

	const float frameDt=fmaxf(fDeltaTime, 0.0001f);

	physicsJob.index=index;
	physicsJob.deltaTime=frameDt;
	const bool acousticTestKeyPressed=Input_IsKeyPressed(KB_F9);
	physicsJob.playAcousticTest=acousticTestKeyPressed&&!acousticTestKeyWasPressed;
	acousticTestKeyWasPressed=acousticTestKeyPressed;
	Thread_AddJob(&threadPhysics, Thread_Physics, &physicsJob);

	//FluidStep();

	if(!RenderBeginFrame(index, imageIndex))
	{
		// Wait for physics to finish, then dump the frame and start over
		ThreadBarrier_Wait(&physicsThreadBarrier);

		index=(index+1)%FRAMES_IN_FLIGHT;
		return;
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
		EntityList_SetNoRender(entityList, playerID, !camera.thirdPerson);
		oldThirdPerson=camera.thirdPerson;
	}

	UI_UpdateBarGraphValue(&UI, playerHealthID, playerHealth);

#if 0
	// Enemy stats overlay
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

	// Run frustum culling
	// TODO: This create a slight race condition while the physics thread is still running
	//           and the camera frustum and instance data may have a +/-1 frame delay of stale data.
	//       Seems ok for now, but may change later.
	// TODO: Combine both eye frustums when in VR mode.
	matrix mvp=MatrixMult(MatrixMult(perFrame[index].view, perFrame[index].headPose[0]), perFrame[index].projection[0]);
	frustum cameraFrustum=Frustum_ExtractPlanes(mvp);
	EntityList_FrustumCull(entityList, cameraFrustum);
	EntityList_UpdateInstances(entityList, index);

	Lights_UpdateSSBO(&lights, index);
	Lights_UpdateShadowMaps(&lights, perFrame[index].commandBuffer, entityList, index, perFrame[index].descriptorPool);

	// Update shadow depth map
	ShadowUpdateMap(perFrame[index].commandBuffer, entityList, index, perFrame[index].descriptorPool);

	Render(index, 0);

	if(config.isVR)
		Render(index, 1);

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
		UI_Draw(&UI, perFrame[index].commandBuffer, perFrame[index].descriptorPool, mvp, fDeltaTime);

		// Draw text
		Font_Print(&font, 16.0f, 0.0f, (float)xrContext.uiSwapchain.extent.height-16.0f, "FPS: %0.1f\n\x1B[33mFrame time: %0.3fms\nAudio time: %0.3fms\nPhysics time: %0.3fms", fps, fDeltaTime*1000.0f, audioTime*1000.0f, physicsTime*1000.0f);

		Font_Draw(&font, perFrame[index].commandBuffer, mvp);

		DrawLineGraph(perFrame[index].commandBuffer, &frameTimes, mvp);
		DrawLineGraph(perFrame[index].commandBuffer, &audioTimes, mvp);
		DrawLineGraph(perFrame[index].commandBuffer, &physicsTimes, mvp);

		vkCmdEndRenderPass(perFrame[index].commandBuffer);
	}

	// Reset the font text collection for the next frame
	Font_Reset(&font);

	// Wait for physics to finish before submitting frame
	ThreadBarrier_Wait(&physicsThreadBarrier);

	RenderEndFrame(index, imageIndex);

	UpdateLineGraph(&frameTimes, fDeltaTime, fDeltaTime);
	UpdateLineGraph(&audioTimes, audioTime, fDeltaTime);
	UpdateLineGraph(&physicsTimes, physicsTime, fDeltaTime);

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

		Net_Disconnect();	// Drop any existing connection first
		client=NetHost_Create();

		if(!client)
		{
			DBGPRINTF(DEBUG_ERROR, "NetHost_Create failed.\n");

			return;
		}

		if(!NetHost_Connect(client, (NetAddress_t) { .host=NETWORK_ADDRESS(a, b, c, d), .port=4545 }))
		{
			DBGPRINTF(DEBUG_ERROR, "NetHost_Connected failed.\n");
			NetHost_Destroy(client);

			return;			
		}
	}
}

void Console_CmdDisconnect(Console_t *console, const char *param)
{
	Net_Disconnect();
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
		if(isConnected)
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

		characterEntityID=EntityList_Add(entityList, &character.body, true, MODEL_TEST, TEXTURE_CUBE, TEXTURE_CUBE_NORMAL, ENTITYOBJECTTYPE_PLAYER, CharacterTransform);
		characterAnimID=EntityList_AddAnimator(entityList, characterEntityID);

		Animator_t *animator=Animation_Get(&animationSystem, characterAnimID);

		if(animator)
			CharacterSetupIK(animator);

		if(playerID!=UINT32_MAX)
		{
			EntityList_Remove(entityList, playerID);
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

		EntityList_Remove(entityList, characterEntityID);
		characterEntityID=UINT32_MAX;
		characterAnimID=UINT32_MAX;

		playerID=EntityList_Add(entityList, &camera.body, !camera.thirdPerson, MODEL_FIGHTER, TEXTURE_FIGHTER1+(2*fighterTexture[NUM_ENEMY]+0), TEXTURE_FIGHTER1+(2*fighterTexture[NUM_ENEMY]+1), ENTITYOBJECTTYPE_PLAYER, FighterTransform);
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
		EntityList_SetNoRender(entityList, characterEntityID, firstPerson);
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

	entityList=EntityList_Init();

	if(entityList==NULL)
		return false;

	Animation_Init(&animationSystem);

	// Load assets
	if(!AssetManagerLoad(assets, NUM_ASSETS))
		return false;

	AddGlobalMaterial(TEXTURE_ASTEROID1, TEXTURE_ASTEROID1_NORMAL);
	AddGlobalMaterial(TEXTURE_ASTEROID2, TEXTURE_ASTEROID2_NORMAL);
	AddGlobalMaterial(TEXTURE_ASTEROID3, TEXTURE_ASTEROID3_NORMAL);
	AddGlobalMaterial(TEXTURE_ASTEROID4, TEXTURE_ASTEROID4_NORMAL);
	AddGlobalMaterial(TEXTURE_FIGHTER1,  TEXTURE_FIGHTER1_NORMAL);
	AddGlobalMaterial(TEXTURE_FIGHTER2,  TEXTURE_FIGHTER2_NORMAL);
	AddGlobalMaterial(TEXTURE_FIGHTER3,  TEXTURE_FIGHTER3_NORMAL);
	AddGlobalMaterial(TEXTURE_FIGHTER4,  TEXTURE_FIGHTER4_NORMAL);
	AddGlobalMaterial(TEXTURE_FIGHTER5,  TEXTURE_FIGHTER5_NORMAL);
	AddGlobalMaterial(TEXTURE_FIGHTER6,  TEXTURE_FIGHTER6_NORMAL);
	AddGlobalMaterial(TEXTURE_FIGHTER7,  TEXTURE_FIGHTER7_NORMAL);
	AddGlobalMaterial(TEXTURE_FIGHTER8,  TEXTURE_FIGHTER8_NORMAL);
	AddGlobalMaterial(TEXTURE_CUBE,      TEXTURE_CUBE_NORMAL);

	for(uint32_t i=0;i<FRAMES_IN_FLIGHT;i++)
	{
		for(uint32_t j=0;j<(config.isVR?2:1);j++)
			BuildCommonDescriptorLayout(i, j);
	}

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
	RenderCreateFramebuffers(0);
	CreateCompositeFramebuffers(0);

	// Second eye framebuffer for VR
	if(config.isVR)
	{
		RenderCreateFramebuffers(1);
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
			.friction=0.5f,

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
		uiWidth=config.windowWidth;
		uiHeight=config.windowHeight;
		uiRenderPass=compositeRenderPass;
	}

	LoadingScreenAdvance(&loadingScreen);
	CreateLineGraphPipeline(uiRenderPass);
	CreateLineGraph(&frameTimes, 200, 0.1f, 0.0f, 1.0f/30.0f, Vec2(200.0f, 16.0f), Vec2(120.0f, uiHeight-32.0f), Vec4(0.5f, 0.5f, 0.0f, 1.0f));
	CreateLineGraph(&audioTimes, 200, 0.1f, 0.0f, 1.0f/30.0f, Vec2(200.0f, 16.0f), Vec2(120.0f, uiHeight-48.0f), Vec4(0.5f, 0.5f, 0.0f, 1.0f));
	CreateLineGraph(&physicsTimes, 200, 0.1f, 0.0f, 1.0f/30.0f, Vec2(200.0f, 16.0f), Vec2(120.0f, uiHeight-64.0f), Vec4(0.5f, 0.5f, 0.0f, 1.0f));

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
	rightThumbstickID=UI_AddVirtualStick(&UI, Vec2(uiWidth-264, 200), 64, Vec3(1, 1, 1), UI_CONTROL_VISIBLE, "LOOK");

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

	if(!GameMenu_LoadDescription(&gameMenu, &UI, "assets/game.menu", (GameMenuCallbacks_t)
	{
		.onPause=GameMenu_PauseGame,
		.onResume=GameMenu_ResumeGame,
		.onQuit=GameMenu_QuitGame,
		.actions=gameMenuActions,
		.actionCount=sizeof(gameMenuActions)/sizeof(gameMenuActions[0]),
	})||!GameMenu_Hide(&gameMenu))
	{
		DBGPRINTF(DEBUG_ERROR, "Init: Failed to initialize the game menu.\n");
		return false;
	}

	RenderCreateFrameResources();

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

// Destroy call from system main
void Destroy(void)
{
	vkDeviceWaitIdle(vkContext.device);

	Net_Disconnect();

	Lights_Destroy(&lights);

	PhysicsRecorder_Shutdown();

	EntityList_Destroy(entityList);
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
	GameMenu_Destroy(&gameMenu);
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
	RenderDestroyFramebuffers();
	RenderDestroyFrameResources();

	vkuDestroySwapchain(&vkContext, &swapchain);
	//////////

	DBGPRINTF(DEBUG_INFO, "Remaining Vulkan memory blocks:\n");
	vkuMemAllocator_Print();
	vkuMemAllocator_Destroy();
}
