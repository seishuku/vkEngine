#ifndef __ASSETMANAGER_H__
#define __ASSETMANAGER_H__

#include "vulkan/vulkan.h"
#include "model/bmodel.h"
#include "model/banim.h"
#include "audio/audio.h"

typedef enum
{
	TEXTURE_ASTEROID1=0, TEXTURE_ASTEROID1_NORMAL,
	TEXTURE_ASTEROID2,   TEXTURE_ASTEROID2_NORMAL,
	TEXTURE_ASTEROID3,   TEXTURE_ASTEROID3_NORMAL,
	TEXTURE_ASTEROID4,   TEXTURE_ASTEROID4_NORMAL,
	TEXTURE_FIGHTER1,    TEXTURE_FIGHTER1_NORMAL,
	TEXTURE_FIGHTER2,    TEXTURE_FIGHTER2_NORMAL,
	TEXTURE_FIGHTER3,    TEXTURE_FIGHTER3_NORMAL,
	TEXTURE_FIGHTER4,    TEXTURE_FIGHTER4_NORMAL,
	TEXTURE_FIGHTER5,    TEXTURE_FIGHTER5_NORMAL,
	TEXTURE_FIGHTER6,    TEXTURE_FIGHTER6_NORMAL,
	TEXTURE_FIGHTER7,    TEXTURE_FIGHTER7_NORMAL,
	TEXTURE_FIGHTER8,    TEXTURE_FIGHTER8_NORMAL,
	TEXTURE_CUBE,        TEXTURE_CUBE_NORMAL,
	TEXTURE_FOX,
	TEXTURE_CROSSHAIR,
	TEXTURE_CONSOLEBG,

	MODEL_ASTEROID1,
	MODEL_ASTEROID2,
	MODEL_ASTEROID3,
	MODEL_ASTEROID4,
	MODEL_FIGHTER,
	MODEL_CUBE,
	MODEL_SPHERE,
	MODEL_TEST,

	ANIMATION_TEST_CROSS,
	ANIMATION_TEST_CROUCH_IDLE,
	ANIMATION_TEST_CROUCH_WALK,
	ANIMATION_TEST_DANCE,
	ANIMATION_TEST_FALL,
	ANIMATION_TEST_IDLE,
	ANIMATION_TEST_JAB,
	ANIMATION_TEST_JUMP,
	ANIMATION_TEST_LAND,
	ANIMATION_TEST_RUN,
	ANIMATION_TEST_WALK,

	SOUND_PEW1,
	SOUND_PEW2,
	SOUND_PEW3,
	SOUND_STONE1,
	SOUND_STONE2,
	SOUND_STONE3,
	SOUND_CRASH,
	SOUND_EXPLODE1,
	SOUND_EXPLODE2,
	SOUND_EXPLODE3,

	NUM_ASSETS
} AssetIDs;

typedef enum
{
	ASSET_TEXTURE=0,
	ASSET_MODEL,
	ASSET_ANIMATION,
	ASSET_SOUND,
	NUM_ASSETTYPE
} AssetType;

typedef struct
{
	uint32_t index;
	AssetType type;
	const char *filename;
	uint32_t flags;
	union
	{
		VkuImage_t image;
		BModel_t model;
		BAnim_t animation;
		Sample_t sound;
	};
} AssetManager_t;

extern AssetManager_t assets[];

AssetManager_t *AssetManager_GetAsset(AssetManager_t *assets, uint32_t ID);

bool AssetManagerLoad(AssetManager_t *assets, uint32_t numAssets);
void AssetManagerDestroy(AssetManager_t *assets, uint32_t numAssets);

typedef struct
{
	VkuBuffer_t vertices;
	VkuBuffer_t indices;
} GlobalMesh_t;

extern GlobalMesh_t globalMesh;

#define MAX_GLOBAL_MATERIALS 128

typedef struct
{
	uint32_t numMaterials;
	struct
	{
		uint32_t textureIDs[2];
	} materials[MAX_GLOBAL_MATERIALS];

	VkDescriptorSetLayout layout;
	VkDescriptorSet descriptorSet;
} GlobalMaterial_t;

extern GlobalMaterial_t globalMaterial;

bool AddGlobalMaterial(uint32_t tex0, uint32_t tex1);
bool BuildGlobalMaterialDescriptors(void);

#endif
