#include "audio/audio.h"
#include "model/bmodel.h"
#include "system/system.h"
#include "utils/loadingscreen.h"
#include "vulkan/vulkan.h"
#include "engine.h"
#include "render.h"
#include "assetmanager.h"

// Layout is:
// { asset index, asset type, asset filename, asset loading flags }
// Index mapping is done through assetIndices to access asset by enum name for fast lookup.
// Example: To get SOUND_PEW1, use asset[assetIndices[SOUND_PEW1].sound...
// This will probably change later, just not sure of a less bad way of doing it right now.
AssetManager_t assets[]=
{
	{ TEXTURE_ASTEROID1,        	ASSET_TEXTURE,		"assets/textures/asteroid1.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_ASTEROID1_NORMAL, 	ASSET_TEXTURE,		"assets/textures/asteroid1_n.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_ASTEROID2,        	ASSET_TEXTURE,		"assets/textures/asteroid2.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_ASTEROID2_NORMAL, 	ASSET_TEXTURE,		"assets/textures/asteroid2_n.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_ASTEROID3,        	ASSET_TEXTURE,		"assets/textures/asteroid3.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_ASTEROID3_NORMAL, 	ASSET_TEXTURE,		"assets/textures/asteroid3_n.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_ASTEROID4,        	ASSET_TEXTURE,		"assets/textures/asteroid4.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_ASTEROID4_NORMAL, 	ASSET_TEXTURE,		"assets/textures/asteroid4_n.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_FIGHTER1,         	ASSET_TEXTURE,		"assets/textures/crono782.qoi",		IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_FIGHTER1_NORMAL,  	ASSET_TEXTURE,		"assets/textures/null_normal.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_FIGHTER2,         	ASSET_TEXTURE,		"assets/textures/cubik.qoi",		IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_FIGHTER2_NORMAL,  	ASSET_TEXTURE,		"assets/textures/null_normal.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_FIGHTER3,         	ASSET_TEXTURE,		"assets/textures/freelancer.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_FIGHTER3_NORMAL,  	ASSET_TEXTURE,		"assets/textures/null_normal.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_FIGHTER4,         	ASSET_TEXTURE,		"assets/textures/idolknight.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_FIGHTER4_NORMAL,  	ASSET_TEXTURE,		"assets/textures/null_normal.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_FIGHTER5,         	ASSET_TEXTURE,		"assets/textures/krulspeld1.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_FIGHTER5_NORMAL,  	ASSET_TEXTURE,		"assets/textures/null_normal.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_FIGHTER6,         	ASSET_TEXTURE,		"assets/textures/psionic.qoi",		IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_FIGHTER6_NORMAL,  	ASSET_TEXTURE,		"assets/textures/null_normal.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_FIGHTER7,         	ASSET_TEXTURE,		"assets/textures/thor.qoi",			IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_FIGHTER7_NORMAL,  	ASSET_TEXTURE,		"assets/textures/null_normal.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_FIGHTER8,         	ASSET_TEXTURE,		"assets/textures/wilko.qoi",		IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_FIGHTER8_NORMAL,  	ASSET_TEXTURE,		"assets/textures/null_normal.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_CUBE,             	ASSET_TEXTURE,		"assets/textures/null.qoi",			IMAGE_MIPMAP|IMAGE_BILINEAR },
	{ TEXTURE_CUBE_NORMAL,      	ASSET_TEXTURE,		"assets/textures/null_normal.qoi",	IMAGE_MIPMAP|IMAGE_BILINEAR|IMAGE_NORMALIZE },
	{ TEXTURE_FOX,					ASSET_TEXTURE,		"assets/fox.tga",					IMAGE_NEAREST },
	{ TEXTURE_CROSSHAIR,        	ASSET_TEXTURE,		"assets/crosshair.qoi",				IMAGE_NONE },
	{ TEXTURE_CONSOLEBG,			ASSET_TEXTURE,		"assets/splash.qoi",				IMAGE_NONE },

	{ MODEL_ASTEROID1,          	ASSET_MODEL,		"assets/models/asteroid1.bmodel" },
	{ MODEL_ASTEROID2,          	ASSET_MODEL,		"assets/models/asteroid2.bmodel" },
	{ MODEL_ASTEROID3,          	ASSET_MODEL,		"assets/models/asteroid3.bmodel" },
	{ MODEL_ASTEROID4,          	ASSET_MODEL,		"assets/models/asteroid4.bmodel" },
	{ MODEL_FIGHTER,            	ASSET_MODEL,		"assets/models/fighter1.bmodel" },
	{ MODEL_CUBE,               	ASSET_MODEL,		"assets/models/cube.bmodel" },
	{ MODEL_SPHERE,					ASSET_MODEL,		"assets/models/sphere.bmodel" },
	{ MODEL_TEST,					ASSET_MODEL,		"assets/models/test.bmodel" },

	{ ANIMATION_TEST_CROSS,			ASSET_ANIMATION,	"assets/animations/test_cross.banim" },
	{ ANIMATION_TEST_CROUCH_IDLE,	ASSET_ANIMATION,	"assets/animations/test_crouch_idle.banim" },
	{ ANIMATION_TEST_CROUCH_WALK,	ASSET_ANIMATION, 	"assets/animations/test_crouch_walk.banim" },
	{ ANIMATION_TEST_DANCE,			ASSET_ANIMATION,	"assets/animations/test_dance.banim" },
	{ ANIMATION_TEST_FALL,			ASSET_ANIMATION,	"assets/animations/test_fall.banim" },
	{ ANIMATION_TEST_IDLE,			ASSET_ANIMATION,	"assets/animations/test_idle.banim" },
	{ ANIMATION_TEST_JAB,			ASSET_ANIMATION,	"assets/animations/test_jab.banim" },
	{ ANIMATION_TEST_JUMP,			ASSET_ANIMATION,	"assets/animations/test_jump.banim" },
	{ ANIMATION_TEST_LAND,			ASSET_ANIMATION,	"assets/animations/test_land.banim" },
	{ ANIMATION_TEST_RUN,			ASSET_ANIMATION,	"assets/animations/test_run.banim" },
	{ ANIMATION_TEST_WALK, 			ASSET_ANIMATION,	"assets/animations/test_walk.banim" },

	{ SOUND_PEW1,					ASSET_SOUND,		"assets/sounds/pew1.wav" },
	{ SOUND_PEW2,					ASSET_SOUND,		"assets/sounds/pew2.wav" },
	{ SOUND_PEW3,					ASSET_SOUND,		"assets/sounds/pew3.wav" },
	{ SOUND_STONE1,					ASSET_SOUND,		"assets/sounds/stone1.wav" },
	{ SOUND_STONE2,					ASSET_SOUND,		"assets/sounds/stone2.wav" },
	{ SOUND_STONE3,					ASSET_SOUND,		"assets/sounds/stone3.wav" },
	{ SOUND_CRASH,					ASSET_SOUND,		"assets/sounds/crash.wav" },
	{ SOUND_EXPLODE1,				ASSET_SOUND,		"assets/sounds/explode1.qoa" },
	{ SOUND_EXPLODE2,				ASSET_SOUND,		"assets/sounds/explode2.qoa" },
	{ SOUND_EXPLODE3,				ASSET_SOUND,		"assets/sounds/explode3.qoa" },
};

GlobalMesh_t globalMesh;

static bool BuildGlobalMeshPool(void)
{
	size_t vertexTotal=0;
	size_t indexTotal=0;
	size_t largestStaging=0;

	// First pass to find total size for buffers, find largest needed staging buffer, and set up base vertex and first index
	for(uint32_t i=0;i<NUM_ASSETS;i++)
	{
		if(assets[i].type==ASSET_MODEL)
		{
			BModel_t *model=&assets[i].model;

			model->baseVertex=vertexTotal;
			vertexTotal+=model->numVertex;
			largestStaging=max(largestStaging, sizeof(float)*28*model->numVertex);

			for(uint32_t j=0;j<model->numMesh;j++)
			{
				const uint32_t numIndex=model->mesh[j].numFace*3;

				model->mesh[j].firstIndex=indexTotal;
				indexTotal+=numIndex;

				largestStaging=max(largestStaging, sizeof(uint32_t)*numIndex);
			}
		}
	}

	// Allocate a single staging buffer from the larest known needed size
	VkuBuffer_t staging;
	if(!vkuCreateHostBuffer(&vkContext, &staging, largestStaging, VK_BUFFER_USAGE_TRANSFER_SRC_BIT))
		return false;

	// Allocate the global GPU pools
	if(!vkuCreateGPUBuffer(&vkContext, &globalMesh.vertices, sizeof(float)*28*vertexTotal, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT))
		return false;

	if(!vkuCreateGPUBuffer(&vkContext, &globalMesh.indices, sizeof(uint32_t)*indexTotal, VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT))
		return false;

	// Second pass to copy actual data
	for(uint32_t i=0;i<NUM_ASSETS;i++)
	{
		if(assets[i].type==ASSET_MODEL)
		{
			const BModel_t *model=&assets[i].model;

			float *fPtr=(float *)staging.memory->mappedPointer;

			for(uint32_t j=0;j<model->numVertex;j++)
			{
				*fPtr++=model->vertex[3*j+0];
				*fPtr++=model->vertex[3*j+1];
				*fPtr++=model->vertex[3*j+2];
				*fPtr++=1.0f;

				*fPtr++=model->UV[2*j+0];
				*fPtr++=1.0f-model->UV[2*j+1];
				*fPtr++=0.0f;
				*fPtr++=0.0f;

				*fPtr++=model->tangent[3*j+0];
				*fPtr++=model->tangent[3*j+1];
				*fPtr++=model->tangent[3*j+2];
				*fPtr++=0.0f;

				*fPtr++=model->binormal[3*j+0];
				*fPtr++=model->binormal[3*j+1];
				*fPtr++=model->binormal[3*j+2];
				*fPtr++=0.0f;

				*fPtr++=model->normal[3*j+0];
				*fPtr++=model->normal[3*j+1];
				*fPtr++=model->normal[3*j+2];
				*fPtr++=0.0f;

				if(model->weight)
				{
					*(uint32_t *)fPtr++=model->weight[j].bone[0];
					*(uint32_t *)fPtr++=model->weight[j].bone[1];
					*(uint32_t *)fPtr++=model->weight[j].bone[2];
					*(uint32_t *)fPtr++=model->weight[j].bone[3];

					*fPtr++=model->weight[j].weight[0];
					*fPtr++=model->weight[j].weight[1];
					*fPtr++=model->weight[j].weight[2];
					*fPtr++=model->weight[j].weight[3];
				}
				else
				{
					*(uint32_t *)fPtr++=0;
					*(uint32_t *)fPtr++=0;
					*(uint32_t *)fPtr++=0;
					*(uint32_t *)fPtr++=0;

					*fPtr++=0.0f;
					*fPtr++=0.0f;
					*fPtr++=0.0f;
					*fPtr++=0.0f;
				}
			}

			VkCommandBuffer command=vkuOneShotCommandBufferBegin(&vkContext);
			vkCmdCopyBuffer(command, staging.buffer, globalMesh.vertices.buffer, 1, &(VkBufferCopy)
			{
				.dstOffset=sizeof(float)*28*model->baseVertex,
				.size=model->numVertex*28*sizeof(float),
				.srcOffset=0
			});
			vkuOneShotCommandBufferEnd(&vkContext, command);

			for(uint32_t j=0;j<model->numMesh;j++)
			{
				memcpy(staging.memory->mappedPointer, model->mesh[j].face, sizeof(uint32_t)*3*model->mesh[j].numFace);

				command=vkuOneShotCommandBufferBegin(&vkContext);
				vkCmdCopyBuffer(command, staging.buffer, globalMesh.indices.buffer, 1, &(VkBufferCopy)
				{
					.dstOffset=sizeof(uint32_t)*model->mesh[j].firstIndex,
					.size=model->mesh[j].numFace*3*sizeof(uint32_t),
					.srcOffset=0
				});
				vkuOneShotCommandBufferEnd(&vkContext, command);
			}
		}
	}

	vkuDestroyBuffer(&vkContext, &staging);

	return true;
}

GlobalMaterial_t globalMaterial;

bool AddGlobalMaterial(uint32_t tex0, uint32_t tex1)
{
	if(globalMaterial.numMaterials>=MAX_GLOBAL_MATERIALS)
		return false;

	const uint32_t i=globalMaterial.numMaterials;

	globalMaterial.materials[i].textureIDs[0]=tex0;
	globalMaterial.materials[i].textureIDs[1]=tex1;

	vkuInitDescriptorSet(&globalMaterial.materials[i].descriptorSet, vkContext.device);
	vkuDescriptorSet_AddBinding(&globalMaterial.materials[i].descriptorSet, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT);
	vkuDescriptorSet_AddBinding(&globalMaterial.materials[i].descriptorSet, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT);
	vkuAssembleDescriptorSetLayout(&globalMaterial.materials[i].descriptorSet);

	globalMaterial.numMaterials++;

	return true;
}

bool BuildGlobalMaterialDescriptors(void)
{
	for(uint32_t i=0;i<globalMaterial.numMaterials;i++)
	{
		VkuImage_t *tex0=&AssetManager_GetAsset(assets, globalMaterial.materials[i].textureIDs[0])->image;
		VkuImage_t *tex1=&AssetManager_GetAsset(assets, globalMaterial.materials[i].textureIDs[1])->image;

		if(!vkuDescriptorSet_UpdateBindingImageInfo(&globalMaterial.materials[i].descriptorSet, 0, tex0->sampler, tex0->imageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
			return false;

		if(!vkuDescriptorSet_UpdateBindingImageInfo(&globalMaterial.materials[i].descriptorSet, 1, tex1->sampler, tex1->imageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
			return false;

		if(!vkuAllocateUpdateDescriptorSet(&globalMaterial.materials[i].descriptorSet, persistentPool))
			return false;
	}

	return true;
}

uint32_t assetIndices[NUM_ASSETS]={ 0 };

AssetManager_t *AssetManager_GetAsset(AssetManager_t *assets, uint32_t ID)
{
	return &assets[assetIndices[ID]];
}

bool AssetManagerLoad(AssetManager_t *assets, uint32_t numAssets)
{
	for(uint32_t i=0;i<numAssets;i++)
	{
		if(assets[i].filename!=NULL)
		{
			DBGPRINTF(DEBUG_INFO, "Loading %s...\n", assets[i].filename);
			bool result=true;

			switch(assets[i].type)
			{
				case ASSET_TEXTURE:
				{
					result=Image_Upload(&vkContext, &assets[i].image, assets[i].filename, assets[i].flags);
					break;
				}

				case ASSET_MODEL:
				{
					result=LoadBModel(&assets[i].model, assets[i].filename);

					if(result)
						BuildMemoryBuffersBModel(&vkContext, &assets[i].model);
					break;
				}

				case ASSET_ANIMATION:
				{
					result=LoadBAnim(&assets[i].animation, assets[i].filename);
					break;
				}

				case ASSET_SOUND:
				{
					result=Audio_LoadStatic(assets[i].filename, &assets[i].sound);
					break;
				}

				default:
					DBGPRINTF(DEBUG_ERROR, "Unknown asset type.\n");
			}

			if(!result)
			{
				DBGPRINTF(DEBUG_ERROR, "Init: Failed to load %s\n", assets[i].filename);
				return false;
			}

			LoadingScreenAdvance(&loadingScreen);
		}

		assetIndices[assets[i].index]=i;
	}

	BuildGlobalMeshPool();

	return true;
}

void AssetManagerDestroy(AssetManager_t *assets, uint32_t numAssets)
{
	for(uint32_t i=0;i<numAssets;i++)
	{
		switch(assets[i].type)
		{
			case ASSET_TEXTURE:
			{
				vkuDestroyImageBuffer(&vkContext, &assets[i].image);
				break;
			}

			case ASSET_MODEL:
			{
				vkuDestroyBuffer(&vkContext, &assets[i].model.boneBuffer);
				// vkuDestroyBuffer(&vkContext, &assets[i].model.vertexBuffer);

				// for(uint32_t j=0;j<assets[i].model.numMesh;j++)
				// 	vkuDestroyBuffer(&vkContext, &assets[i].model.mesh[j].indexBuffer);

				FreeBModel(&assets[i].model);
				break;
			}

			case ASSET_ANIMATION:
			{
				FreeBAnim(&assets[i].animation);
				break;
			}

			case ASSET_SOUND:
			{
				Zone_Free(zone, assets[i].sound.data);
				break;
			}

			default:
				DBGPRINTF(DEBUG_ERROR, "Unknown asset type.\n");
		}
	}

	vkuDestroyBuffer(&vkContext, &globalMesh.vertices);
	vkuDestroyBuffer(&vkContext, &globalMesh.indices);

	for(uint32_t i=0;i<globalMaterial.numMaterials;i++)
		vkDestroyDescriptorSetLayout(vkContext.device, globalMaterial.materials[i].descriptorSet.layouts[0], NULL);
}
