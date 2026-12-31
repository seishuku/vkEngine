#include <stdbool.h>
#include <stdint.h>
#include "../../system/system.h"
#include "../../utils/pipeline.h"
#include "../../utils/postprocess.h"
#include "../../vulkan/vulkan.h"
#include "../../engine.h"
#include "../../perframe.h"
#include "summed_area.h"

typedef struct
{
	VkRenderPass renderPass;
	Pipeline_t pipeline;
	VkFramebuffer framebuffer[2][2];
	VkuImage_t image[2][2];
	const VkuImage_t *inputImage[2];
	const VkuImage_t *outputImage[2];
	uint32_t width, height;
} SummedAreaData_t;

static SummedAreaData_t summedAreaData;

static bool SummedArea_Create(PostProcessEffect_t *self)
{
	SummedAreaData_t *data=(SummedAreaData_t *)self->data;
	VkFormatProperties formatProperties;

	vkGetPhysicalDeviceFormatProperties(vkContext.physicalDevice, VK_FORMAT_R32G32B32A32_SFLOAT, &formatProperties);
	const VkFormatFeatureFlags requiredFeatures=VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;

	if((formatProperties.optimalTilingFeatures&requiredFeatures)!=requiredFeatures)
	{
		DBGPRINTF(DEBUG_ERROR, "Summed-area table requires sampled color-attachment support for VK_FORMAT_R32G32B32A32_SFLOAT.\n");
		return false;
	}

	if(vkCreateRenderPass(vkContext.device, &(VkRenderPassCreateInfo)
	{
		.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
		.attachmentCount=1,
		.pAttachments=(VkAttachmentDescription[])
		{
			{
				.format=VK_FORMAT_R32G32B32A32_SFLOAT,
				.samples=VK_SAMPLE_COUNT_1_BIT,
				.loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,
				.storeOp=VK_ATTACHMENT_STORE_OP_STORE,
				.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,
				.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,
				.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED,
				.finalLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			}
		},
		.subpassCount=1,
		.pSubpasses=&(VkSubpassDescription)
		{
			.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS,
			.colorAttachmentCount=1,
			.pColorAttachments=&(VkAttachmentReference)
			{
				.attachment=0,
				.layout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			}
		},
		.dependencyCount=2,
		.pDependencies=(VkSubpassDependency[])
		{
			{
				.srcSubpass=VK_SUBPASS_EXTERNAL,
				.dstSubpass=0,
				.srcStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				.dstStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				.srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				.dependencyFlags=0,
			},
			{
				.srcSubpass=0,
				.dstSubpass=VK_SUBPASS_EXTERNAL,
				.srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				.dstStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				.dstAccessMask=VK_ACCESS_SHADER_READ_BIT,
				.dependencyFlags=0,
			}
		},
	}, VK_NULL_HANDLE, &data->renderPass)!=VK_SUCCESS)
		return false;

	if(!CreatePipeline(&vkContext, &data->pipeline, data->renderPass, "assets/pipelines/summed_area.pipeline", 0, NULL))
		return false;

	return true;
}

static void SummedArea_Destroy(PostProcessEffect_t *self)
{
	SummedAreaData_t *data=(SummedAreaData_t *)self->data;

	DestroyPipeline(&vkContext, &data->pipeline);
	vkDestroyRenderPass(vkContext.device, data->renderPass, VK_NULL_HANDLE);
}

static bool SummedArea_CreateFramebuffers(PostProcessEffect_t *self, uint32_t width, uint32_t height)
{
	SummedAreaData_t *data=(SummedAreaData_t *)self->data;
	data->width=(width+1)/2;
	data->height=(height+1)/2;
	const uint32_t numEyes=config.isVR?2:1;

	for(uint32_t eye=0;eye<numEyes;eye++)
	{
		for(uint32_t index=0;index<2;index++)
		{
			if(!vkuCreateTexture2D(&vkContext, &data->image[eye][index], data->width, data->height, VK_FORMAT_R32G32B32A32_SFLOAT, VK_SAMPLE_COUNT_1_BIT))
				return false;

			if(vkCreateFramebuffer(vkContext.device, &(VkFramebufferCreateInfo)
			{
				.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
				.renderPass=data->renderPass,
				.attachmentCount=1,
				.pAttachments=(VkImageView[]){ data->image[eye][index].imageView },
				.width=data->width,
				.height=data->height,
				.layers=1,
			}, VK_NULL_HANDLE, &data->framebuffer[eye][index])!=VK_SUCCESS)
				return false;
		}
	}

	return true;
}

static void SummedArea_DestroyFramebuffers(PostProcessEffect_t *self)
{
	SummedAreaData_t *data=(SummedAreaData_t *)self->data;
	const uint32_t numEyes=config.isVR?2:1;

	for(uint32_t eye=0;eye<numEyes;eye++)
	{
		for(uint32_t index=0;index<2;index++)
		{
			if(data->framebuffer[eye][index])
				vkDestroyFramebuffer(vkContext.device, data->framebuffer[eye][index], VK_NULL_HANDLE);

			vkuDestroyImageBuffer(&vkContext, &data->image[eye][index]);
		}
	}
}

static void SummedArea_DrawPass(SummedAreaData_t *data, VkCommandBuffer commandBuffer, uint32_t frameIndex, uint32_t eye, const VkuImage_t *source, uint32_t outputIndex, int32_t stepX, int32_t stepY, uint32_t downsample)
{
	vkCmdBeginRenderPass(commandBuffer, &(VkRenderPassBeginInfo)
	{
		.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		.renderPass=data->renderPass,
		.framebuffer=data->framebuffer[eye][outputIndex],
		.renderArea={ { 0, 0 }, { data->width, data->height } },
	}, VK_SUBPASS_CONTENTS_INLINE);

	vkCmdSetViewport(commandBuffer, 0, 1, &(VkViewport) { 0.0f, 0.0f, (float)data->width, (float)data->height, 0.0f, 1.0f });
	vkCmdSetScissor(commandBuffer, 0, 1, &(VkRect2D) { { 0, 0 }, { data->width, data->height } });
	vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, data->pipeline.pipeline.pipeline);

	vkuDescriptorSet_UpdateBindingImageInfo(&data->pipeline.descriptorSet, 0, source->sampler, source->imageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	vkuAllocateUpdateDescriptorSet(&data->pipeline.descriptorSet, perFrame[frameIndex].descriptorPool);
	vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, data->pipeline.pipelineLayout, 0, 1, &data->pipeline.descriptorSet.descriptorSet, 0, VK_NULL_HANDLE);

	struct
	{
		int32_t stepX, stepY;
		uint32_t downsample, padding;
	} PC={ stepX, stepY, downsample, 0 };

	vkCmdPushConstants(commandBuffer, data->pipeline.pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PC), &PC);
	vkCmdDraw(commandBuffer, 3, 1, 0, 0);
	vkCmdEndRenderPass(commandBuffer);
}

static void SummedArea_Draw(PostProcessEffect_t *self, VkCommandBuffer commandBuffer, uint32_t frameIndex, uint32_t eye)
{
	SummedAreaData_t *data=(SummedAreaData_t *)self->data;
	const VkuImage_t *source=data->inputImage[eye];
	uint32_t outputIndex=0;

	SummedArea_DrawPass(data, commandBuffer, frameIndex, eye, source, outputIndex, 0, 0, 1);
	source=&data->image[eye][outputIndex];
	outputIndex^=1;

	for(uint32_t step=1;step<data->width;step<<=1)
	{
		SummedArea_DrawPass(data, commandBuffer, frameIndex, eye, source, outputIndex, (int32_t)step, 0, 0);
		source=&data->image[eye][outputIndex];
		outputIndex^=1;
	}

	for(uint32_t step=1;step<data->height;step<<=1)
	{
		SummedArea_DrawPass(data, commandBuffer, frameIndex, eye, source, outputIndex, 0, (int32_t)step, 0);
		source=&data->image[eye][outputIndex];
		outputIndex^=1;
	}

	data->outputImage[eye]=source;
}

static void SummedArea_SetInput(PostProcessEffect_t *self, const VkuImage_t *image, uint32_t eye)
{
	SummedAreaData_t *data=(SummedAreaData_t *)self->data;
	data->inputImage[eye]=image;
}

static const VkuImage_t *SummedArea_GetOutput(PostProcessEffect_t *self, uint32_t eye)
{
	SummedAreaData_t *data=(SummedAreaData_t *)self->data;
	return data->outputImage[eye];
}

PostProcessEffect_t summedAreaEffect=
{
	.name="Summed Area Table",
	.Create=SummedArea_Create,
	.Destroy=SummedArea_Destroy,
	.CreateFramebuffers=SummedArea_CreateFramebuffers,
	.DestroyFramebuffers=SummedArea_DestroyFramebuffers,
	.Draw=SummedArea_Draw,
	.SetInput=SummedArea_SetInput,
	.GetOutput=SummedArea_GetOutput,
	.enabled=true,
	.data=&summedAreaData,
};
