#ifndef __PERFRAME_H__
#define __PERFRAME_H__

#include "vulkan/vulkan.h"
#include "math/math.h"
#include "pipelines/skybox.h"
#include "pipelines/shadow.h"

typedef struct
{
	matrix HMD;
	matrix projection;
	matrix view;

	matrix lightMVP[NUM_CASCADES];
	vec4 lightColor;
	vec4 lightDirection;

	// Ugh, stupid alignment requirements
	struct
	{
		float x;
		float padding[3];
	} cascadeSplits[NUM_CASCADES+1];
} Main_UBO_t;

typedef struct
{
	// CPU side matrices
	matrix view;
	matrix projection[2];
	matrix headPose[2];

	// Skybox per-frame, per-eye data
	Skybox_UBO_t *skyboxUBO[2];
	VkuBuffer_t skyboxUBOBuffer[2];
	//////

	// Main render per-frame, per-eye data
	Main_UBO_t *mainUBO[2];
	VkuBuffer_t mainUBOBuffer[2];
	//////

	// Descriptor pool
	VkDescriptorPool descriptorPool;

	VkuDescriptorSet_t commonSet[2];

	// Command buffer
	VkCommandPool commandPool;
	VkCommandBuffer commandBuffer;
	VkCommandBuffer secCommandBuffer[2];

	// Fences/semaphores
	VkFence frameFence;
	VkSemaphore completeSemaphore;
} PerFrame_t;

#define FRAMES_IN_FLIGHT 3
extern PerFrame_t perFrame[FRAMES_IN_FLIGHT];

#endif
