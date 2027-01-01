#include "game/enemy.h"
#include "input/input.h"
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
#include "assetmanager.h"
#include "engine.h"
#include "perframe.h"
#include "render.h"

#include "assembly.h"

VkDescriptorPool persistentPool;

// Vulkan swapchain helper struct
VkuSwapchain_t swapchain;

// Per-eye color/depth buffers and Framebuffers objects
VkuImage_t colorImage[2];
VkuImage_t depthImage[2];
VkFramebuffer framebuffer[2];

// Per-frame data
PerFrame_t perFrame[FRAMES_IN_FLIGHT];

ThreadBarrier_t threadBarrier;
ThreadData_t threadData[NUM_THREADS];
ThreadWorker_t thread[NUM_THREADS];

static void CreateDescriptorPool(VkDescriptorPool *descriptorPool)
{
	vkCreateDescriptorPool(vkContext.device, &(VkDescriptorPoolCreateInfo)
	{
		.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.maxSets=1024,
		.poolSizeCount=4,
		.pPoolSizes=(VkDescriptorPoolSize[])
		{
			{ .type=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .descriptorCount=1024 },
			{ .type=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .descriptorCount=1024 },
			{ .type=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount=1024 },
			{ .type=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount=1024 },
		},
	}, VK_NULL_HANDLE, descriptorPool);
}

void BuildCommonDescriptorLayout(uint32_t index, uint32_t eye)
{
	vkuInitDescriptorSet(&perFrame[index].commonSet[eye], vkContext.device);
	vkuDescriptorSet_AddBinding(&perFrame[index].commonSet[eye], 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);
	vkuDescriptorSet_AddBinding(&perFrame[index].commonSet[eye], 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);
	vkuDescriptorSet_AddBinding(&perFrame[index].commonSet[eye], 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);
	vkuDescriptorSet_AddBinding(&perFrame[index].commonSet[eye], 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);
	vkuDescriptorSet_AddBinding(&perFrame[index].commonSet[eye], 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);
	vkuDescriptorSet_AddBinding(&perFrame[index].commonSet[eye], 5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT);
	vkuDescriptorSet_AddBinding(&perFrame[index].commonSet[eye], 6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT);
	vkuAssembleDescriptorSetLayout(&perFrame[index].commonSet[eye]);
}

void UpdateAndAllocateCommonDescriptor(uint32_t index, uint32_t eye)
{
	vkuDescriptorSet_UpdateBindingBufferInfo(&perFrame[index].commonSet[eye], 0, perFrame[index].mainUBOBuffer[eye].buffer, 0, VK_WHOLE_SIZE);
	vkuDescriptorSet_UpdateBindingBufferInfo(&perFrame[index].commonSet[eye], 1, perFrame[index].skyboxUBOBuffer[eye].buffer, 0, VK_WHOLE_SIZE);
	vkuDescriptorSet_UpdateBindingBufferInfo(&perFrame[index].commonSet[eye], 2, animationSystem.perFrame[index].paletteBuffer.buffer, 0, VK_WHOLE_SIZE);
	vkuDescriptorSet_UpdateBindingBufferInfo(&perFrame[index].commonSet[eye], 3, lights.buffer[index].buffer, 0, VK_WHOLE_SIZE);
	vkuDescriptorSet_UpdateBindingBufferInfo(&perFrame[index].commonSet[eye], 4, lights.shadowBuffer[index].buffer, 0, VK_WHOLE_SIZE);
	vkuDescriptorSet_UpdateBindingImageInfo(&perFrame[index].commonSet[eye],  5, lights.shadowDepth.sampler, lights.shadowDepth.imageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	vkuDescriptorSet_UpdateBindingImageInfo(&perFrame[index].commonSet[eye],  6, shadowDepth.sampler, shadowDepth.imageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

	vkuAllocateUpdateDescriptorSet(&perFrame[index].commonSet[eye], persistentPool);
}

void RenderCreateFrameResources(void)
{
	CreateDescriptorPool(&persistentPool);

	for(uint32_t i=0;i<FRAMES_IN_FLIGHT;i++)
	{
		vkCreateFence(vkContext.device, &(VkFenceCreateInfo)
		{
			.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
			.flags=VK_FENCE_CREATE_SIGNALED_BIT,
		}, VK_NULL_HANDLE, &perFrame[i].frameFence);

		vkCreateSemaphore(vkContext.device, &(VkSemaphoreCreateInfo)
		{
			.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
		}, VK_NULL_HANDLE, &perFrame[i].completeSemaphore);

		CreateDescriptorPool(&perFrame[i].descriptorPool);

		vkCreateCommandPool(vkContext.device, &(VkCommandPoolCreateInfo)
		{
			.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
			.queueFamilyIndex=vkContext.graphicsQueueIndex,
		}, VK_NULL_HANDLE, &perFrame[i].commandPool);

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

		for(uint32_t j=0;j<(config.isVR?2:1);j++)
			UpdateAndAllocateCommonDescriptor(i, j);
	}

	BuildGlobalMaterialDescriptors();
}

void RenderDestroyFrameResources(void)
{
	for(uint32_t i=0;i<FRAMES_IN_FLIGHT;i++)
	{
		for(uint32_t j=0;j<(config.isVR?2:1);j++)
			vkDestroyDescriptorSetLayout(vkContext.device, perFrame[i].commonSet[j].layouts[perFrame[i].commonSet[j].ownLayout], NULL);

		vkDestroyFence(vkContext.device, perFrame[i].frameFence, VK_NULL_HANDLE);
		vkDestroySemaphore(vkContext.device, perFrame[i].completeSemaphore, VK_NULL_HANDLE);
		vkDestroyDescriptorPool(vkContext.device, perFrame[i].descriptorPool, VK_NULL_HANDLE);
		vkDestroyCommandPool(vkContext.device, perFrame[i].commandPool, VK_NULL_HANDLE);
	}

	vkDestroyDescriptorPool(vkContext.device, persistentPool, NULL);
}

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

bool RenderCreateFramebuffers(uint32_t eye)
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
			DBGPRINTF(DEBUG_ERROR, "RenderCreateFramebuffers: No suitable depth format found.\n");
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

void RenderDestroyFramebuffers(void)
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
void RenderRecreateSwapchain(void)
{
	if(config.isVR)
		return;

	const float renderScaleX=swapchain.extent.width?(float)config.renderWidth/swapchain.extent.width:1.0f;
	const float renderScaleY=swapchain.extent.height?(float)config.renderHeight/swapchain.extent.height:1.0f;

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
	RenderDestroyFramebuffers();
	DestroyCompositeFramebuffers();

	// Recreate the swapchain, vkuCreateSwapchain will see that there is an existing swapchain and deal accordingly.
	vkuCreateSwapchain(&vkContext, &swapchain, VK_TRUE);

	config.renderWidth=max(2, (uint32_t)(swapchain.extent.width*renderScaleX));
	config.renderHeight=max(2, (uint32_t)(swapchain.extent.height*renderScaleY));

	UI.size.x=(float)config.windowWidth;
	UI.size.y=(float)config.windowHeight;

	// Recreate the framebuffer
	RenderCreateFramebuffers(0);
	CreateCompositeFramebuffers(0);

	if(config.isVR)
	{
		RenderCreateFramebuffers(1);
		CreateCompositeFramebuffers(1);
	}
}

bool RenderBeginFrame(uint32_t index, uint32_t *imageIndex)
{
	vkWaitForFences(vkContext.device, 1, &perFrame[index].frameFence, VK_TRUE, UINT64_MAX);

	// Handle VR frame start
	if(config.isVR)
	{
		if(xrContext.exitRequested)
		{
			isDone=true;
			return false;
		}

		if(!xruStartFrame(&xrContext, imageIndex))
		{
			xruEndFrame(&xrContext);
			return false;
		}

		perFrame[index].projection[0]=xruGetEyeProjection(&xrContext, 0);
		perFrame[index].projection[1]=xruGetEyeProjection(&xrContext, 1);

		perFrame[index].headPose[0]=xruGetHeadPose(&xrContext, 0);
		perFrame[index].headPose[1]=xruGetHeadPose(&xrContext, 1);
	}
	else
	// Handle non-VR frame start
	{
		VkResult result=vkAcquireNextImageKHR(vkContext.device, swapchain.swapchain, UINT64_MAX, perFrame[index].completeSemaphore, VK_NULL_HANDLE, &imageIndex[0]);

		if(result!=VK_SUCCESS)
		{
			if(result==VK_ERROR_OUT_OF_DATE_KHR||result==VK_SUBOPTIMAL_KHR)
			{
				DBGPRINTF(DEBUG_WARNING, "Swapchain out of date or suboptimal... Rebuilding.\n");
				RenderRecreateSwapchain();
			}
			else
				DBGPRINTF(DEBUG_ERROR, "vkAcquireNextImageKHR failed with error code %d\n", result);

			return false;
		}

#ifdef ANDROID
		perFrame[index].projection[0]=MatrixMult(MatrixInfPerspective(90.0f, (float)config.renderWidth/config.renderHeight, 0.01f), MatrixRotate(PI/2.0f, 0.0f, 0.0f, 1.0f));
#else
		perFrame[index].projection[0]=MatrixInfPerspective(90.0f, (float)config.renderWidth/config.renderHeight, 0.01f);
#endif
		perFrame[index].headPose[0]=MatrixIdentity();
	}

	// Reset the frame fence and command pool (and thus the command buffer)
	vkResetFences(vkContext.device, 1, &perFrame[index].frameFence);
	vkResetDescriptorPool(vkContext.device, perFrame[index].descriptorPool, 0);
	vkResetCommandPool(vkContext.device, perFrame[index].commandPool, 0);

	vkBeginCommandBuffer(perFrame[index].commandBuffer, &(VkCommandBufferBeginInfo)
	{
		.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT
	});

	return true;
}

bool RenderEndFrame(uint32_t index, uint32_t *imageIndex)
{
	vkEndCommandBuffer(perFrame[index].commandBuffer);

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

	VkResult result=vkQueueSubmit(vkContext.graphicsQueue, 1, &SubmitInfo, perFrame[index].frameFence);

	if(result!=VK_SUCCESS)
		DBGPRINTF(DEBUG_ERROR, "vkQueueSubmit failed with error code %d\n", result);

	// Handle VR frame end
	if(config.isVR)
	{
		xruEndFrame(&xrContext);
	}
	else
	// Handle non-VR frame end
	{
		// And present it to the screen
		VkResult result=vkQueuePresentKHR(vkContext.graphicsQueue, &(VkPresentInfoKHR)
		{
			.sType=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
			.waitSemaphoreCount=1,
			.pWaitSemaphores=&swapchain.waitSemaphore[imageIndex[0]],
			.swapchainCount=1,
			.pSwapchains=&swapchain.swapchain,
			.pImageIndices=&imageIndex[0],
		});

		if(result!=VK_SUCCESS)
		{
			if(result==VK_ERROR_OUT_OF_DATE_KHR||result==VK_SUBOPTIMAL_KHR)
				DBGPRINTF(DEBUG_WARNING, "vkQueuePresent out of date or suboptimal...\n");
			else
				DBGPRINTF(DEBUG_ERROR, "vkQueuePresent failed with error code %d\n", result);
		}
	}

	return true;
}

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

			CreateDescriptorPool(&data->perFrame[Frame].descriptorPool[eye]);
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

	////// Primary objects using lighting pipeline
	DrawLighting(data->perFrame[data->index].secCommandBuffer[data->eye], entityList, data->index, data->eye);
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
void Render(uint32_t index, uint32_t eye)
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
