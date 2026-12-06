#ifndef __BVH_H__
#define __BVH_H__

#include "../math/math.h"
#include "entitylist.h"

#define BVH_MAX_NODES (MAX_ENTITY*2)
#define BVH_PATHTRACE_MAX_BOUNCES 32
 
typedef struct
{
    aabb    bounds;
    int32_t left, right;
    int32_t objectIndex;
} BVHNode_t;

typedef struct
{
    uint32_t  numNodes;
    BVHNode_t nodes[BVH_MAX_NODES];
} BVH_t;

typedef struct
{
	float distance;
	vec3 point;
	vec3 normal; /* Normalized outward surface normal. */
	Entity_t *entity;
} BVHRayHit_t;

typedef struct
{
	vec3 origin, direction;
	/* Cumulative distance from the initial ray origin to this hit. */
	float pathLength;
	uint32_t bounce;
	BVHRayHit_t hit;
} BVHPathTraceHit_t;

typedef struct
{
	vec3 origin, direction;
	/* Distance accumulated before this segment missed. */
	float pathLength;
	float remainingDistance;
	uint32_t bounce;
} BVHPathTraceMiss_t;

typedef void (*BVHLeafCallback_t)(Entity_t *a, Entity_t *b);
typedef void (*BVHQueryCallback_t)(Entity_t *entity, void *userdata);
typedef bool (*BVHPathTraceHitCallback_t)(const BVHPathTraceHit_t *hit, void *userdata);
typedef void (*BVHPathTraceMissCallback_t)(const BVHPathTraceMiss_t *miss, void *userdata);

void BVH_Build(BVH_t *bvh, EntityList_t *entityList);
void BVH_Test(BVH_t *bvh, EntityList_t *entityList, BVHLeafCallback_t callback);
void BVH_QuerySphere(BVH_t *bvh, EntityList_t *entityList, vec3 point, float radius, BVHQueryCallback_t callback, void *userdata);
void BVH_QueryAABB(BVH_t *bvh, EntityList_t *entityList, aabb bounds, BVHQueryCallback_t callback, void *userdata);
bool BVH_Raycast(BVH_t *bvh, EntityList_t *entityList, vec3 origin, vec3 direction, float maxDistance, const RigidBody_t *ignore, BVHRayHit_t *hit);
bool BVH_RaycastIgnoreBodies(BVH_t *bvh, EntityList_t *entityList, vec3 origin, vec3 direction, float maxDistance, const RigidBody_t *ignoreA, const RigidBody_t *ignoreB, BVHRayHit_t *hit);
/* maxBounces counts reflections after the initial ray; it is capped by BVH_PATHTRACE_MAX_BOUNCES. */
/* onHit is called for every hit and returning false stops; onMiss is called when a segment misses. */
bool BVH_PathTrace(BVH_t *bvh, EntityList_t *entityList, vec3 origin, vec3 direction, float maxDistance, uint32_t maxBounces, const RigidBody_t *ignore, BVHPathTraceHitCallback_t onHit, BVHPathTraceMissCallback_t onMiss, void *userdata);

#endif
