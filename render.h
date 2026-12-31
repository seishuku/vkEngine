#ifndef __RENDER_H__
#define __RENDER_H__

#include <stdbool.h>
#include <stdint.h>
#include "math/math.h"
#include "physics/physics.h"
#include "system/threads.h"
#include "vulkan/vulkan.h"
#include "perframe.h"

extern VkuSwapchain_t swapchain;

extern VkuImage_t colorImage[2];
extern VkuImage_t depthImage[2];
extern VkFramebuffer framebuffer[2];

extern PerFrame_t perFrame[FRAMES_IN_FLIGHT];

extern VkDescriptorPool persistentPool;

#define NUM_THREADS 2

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

extern ThreadBarrier_t threadBarrier;
extern ThreadData_t threadData[NUM_THREADS];
extern ThreadWorker_t thread[NUM_THREADS];

matrix CubeTransform(const RigidBody_t *body);
matrix SphereTransform(const RigidBody_t *body);
matrix AsteroidTransform(const RigidBody_t *body);
matrix FighterTransform(const RigidBody_t *body);

void BuildCommonDescriptorLayout(uint32_t index, uint32_t eye);
void UpdateAndAllocateCommonDescriptor(uint32_t index, uint32_t eye);

bool RenderCreateFramebuffers(uint32_t eye);
void RenderDestroyFramebuffers(void);
void RenderCreateFrameResources(void);
void RenderDestroyFrameResources(void);
void RenderRecreateSwapchain(void);

bool RenderBeginFrame(uint32_t index, uint32_t *imageIndex);
bool RenderEndFrame(uint32_t index, uint32_t *imageIndex);
void Render(uint32_t index, uint32_t eye);

void Thread_Constructor(void *arg);
void Thread_Destructor(void *arg);

#endif
