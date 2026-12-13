#ifndef __ENGINE_H__
#define __ENGINE_H__

#include <stdbool.h>
#include <stdint.h>
#include "camera/camera.h"
#include "console/console.h"
#include "font/font.h"
#include "lights/lights.h"
#include "math/math.h"
#include "physics/particle.h"
#include "physics/physics.h"
#include "pipelines/linegraph.h"
#include "ui/ui.h"
#include "utils/animation.h"
#include "utils/entitylist.h"
#include "utils/loadingscreen.h"
#include "vr/vr.h"
#include "vulkan/vulkan.h"

extern bool isControlPressed;
extern bool pausePhysics;

extern Camera_t camera;

extern VkInstance vkInstance;
extern VkuContext_t vkContext;

extern XruContext_t xrContext;

extern VkuSwapchain_t swapchain;
extern VkuImage_t depthImage[2];

extern Font_t font;
extern UI_t UI;

extern uint32_t consoleBackground;
extern uint32_t colorShiftID;
extern uint32_t cursorID;

#ifdef ANDROID
extern uint32_t leftThumbstickID;
extern uint32_t rightThumbstickID;
#endif

extern int32_t enemyView;

extern EntityList_t entityList;

extern AnimationSystem_t animationSystem;

extern Lights_t lights;

extern LoadingScreen_t loadingScreen;

#ifndef MAX_EMITTERS
#define MAX_EMITTERS 1000
#endif

typedef struct
{
	RigidBody_t body;
	uint32_t emitterID, entityID;
	float life;
} PhyParticleEmitter_t;

extern PhyParticleEmitter_t emitters[MAX_EMITTERS];

extern ParticleSystem_t particleSystem;

extern Console_t console;

extern LineGraph_t frameTimes, audioTimes, physicsTimes;

matrix CubeTransform(const RigidBody_t *body);
matrix SphereTransform(const RigidBody_t *body);
matrix AsteroidTransform(const RigidBody_t *body);
matrix FighterTransform(const RigidBody_t *body);

void GenerateWorld(void);

void RecreateSwapchain(void);
bool CreateFramebuffers(uint32_t eye);

#endif
