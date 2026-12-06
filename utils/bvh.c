#include <stdbool.h>
#include <stdint.h>
#include <float.h>
#include <assert.h>
#include "bvh.h"
#include "../system/system.h"
#include "../math/math.h"
#include "../utils/entitylist.h"

static int32_t indices[MAX_ENTITY];

typedef struct
{
    int32_t nodeIndex, start, count;
} BVHBuildStackObj_t;

#define BUILD_STACK_MAX 64
static BVHBuildStackObj_t buildStack[BUILD_STACK_MAX];

void BVH_Build(BVH_t *bvh, EntityList_t *entityList)
{
	bvh->numNodes=0;

	if(entityList->entityCount==0)
		return;

	for(uint32_t i=0;i<entityList->entityCount;i++)
		indices[i]=(int32_t)i;

	bvh->numNodes=1;

	int32_t stackTop=0;
	BVHBuildStackObj_t initialWork={ 0, 0, (int32_t)entityList->entityCount };
	buildStack[stackTop++]=initialWork;

	while(stackTop>0)
	{
		BVHBuildStackObj_t work=buildStack[--stackTop];
		BVHNode_t *node=&bvh->nodes[work.nodeIndex];
		aabb nodeBounds=entityList->entities[indices[work.start]].bounds;

		for(int32_t i=1;i<work.count;i++)
		{
			const aabb *b=&entityList->entities[indices[work.start+i]].bounds;
			nodeBounds=(aabb) {
				nodeBounds.min.x<b->min.x?nodeBounds.min.x:b->min.x,
				nodeBounds.min.y<b->min.y?nodeBounds.min.y:b->min.y,
				nodeBounds.min.z<b->min.z?nodeBounds.min.z:b->min.z,
				nodeBounds.max.x>b->max.x?nodeBounds.max.x:b->max.x,
				nodeBounds.max.y>b->max.y?nodeBounds.max.y:b->max.y,
				nodeBounds.max.z>b->max.z?nodeBounds.max.z:b->max.z,
			};
		}

		node->bounds=nodeBounds;

		if(work.count==1)
		{
			node->left=-1;
			node->right=-1;
			node->objectIndex=indices[work.start];
			continue;
		}

		vec3 extent=Vec3_Subv(nodeBounds.max, nodeBounds.min);
		uint32_t axis=(extent.x>=extent.y&&extent.x>=extent.z)?0:(extent.y>=extent.z)?1:2;

		float centroidMin, centroidMax;
		centroidMin=centroidMax=0.5f*(entityList->entities[indices[work.start]].bounds.min.v[axis]+entityList->entities[indices[work.start]].bounds.max.v[axis]);

		for(int32_t i=1;i<work.count;i++)
		{
			float c=0.5f*(entityList->entities[indices[work.start+i]].bounds.min.v[axis]+entityList->entities[indices[work.start+i]].bounds.max.v[axis]);

			if(c<centroidMin)
				centroidMin=c;

			if(c>centroidMax)
				centroidMax=c;
		}

		float splitPos=0.5f*(centroidMin+centroidMax);

		int32_t lo=work.start;
		int32_t hi=work.start+work.count-1;

		while(lo<=hi)
		{
			float c=0.5f*(entityList->entities[indices[lo]].bounds.min.v[axis]+entityList->entities[indices[lo]].bounds.max.v[axis]);;

			if(c<splitPos)
				lo++;
			else
			{
				int32_t tmp=indices[lo];
				indices[lo]=indices[hi];
				indices[hi]=tmp;
				hi--;
			}
		}

		int32_t leftCount=lo-work.start;
		int32_t rightCount=work.count-leftCount;

		if(leftCount==0||rightCount==0)
		{
			leftCount=work.count/2;
			rightCount=work.count-leftCount;
		}

		assert((uint32_t)(bvh->numNodes+2)<=BVH_MAX_NODES&&"BVH node pool exhausted");

		int32_t leftIndex=(int32_t)bvh->numNodes++;
		int32_t rightIndex=(int32_t)bvh->numNodes++;

		bvh->nodes[work.nodeIndex].left=leftIndex;
		bvh->nodes[work.nodeIndex].right=rightIndex;
		bvh->nodes[work.nodeIndex].objectIndex=-1;

		assert(stackTop+2<=BUILD_STACK_MAX&&"BVH build stack overflow");

		buildStack[stackTop++]=(BVHBuildStackObj_t) { leftIndex, work.start, leftCount };
		buildStack[stackTop++]=(BVHBuildStackObj_t) { rightIndex, work.start+leftCount, rightCount };
	}
}

typedef struct
{
	int32_t a;
	int32_t b;
} BVHPairStackObj_t;

#define TEST_STACK_MAX (MAX_ENTITY*4)
static BVHPairStackObj_t testStack[TEST_STACK_MAX];

void BVH_Test(BVH_t *bvh, EntityList_t *entityList, BVHLeafCallback_t callback)
{
	if(bvh->numNodes==0||entityList->entityCount==0)
		return;

	int32_t stackTop=0;

	testStack[stackTop++]=(BVHPairStackObj_t) { 0, 0 };

	while(stackTop>0)
	{
		BVHPairStackObj_t pair=testStack[--stackTop];

		const BVHNode_t *a=&bvh->nodes[pair.a];
		const BVHNode_t *b=&bvh->nodes[pair.b];

		if(!((a->bounds.min.x<=b->bounds.max.x)&
			 (a->bounds.max.x>=b->bounds.min.x)&
			 (a->bounds.min.y<=b->bounds.max.y)&
			 (a->bounds.max.y>=b->bounds.min.y)&
			 (a->bounds.min.z<=b->bounds.max.z)&
			 (a->bounds.max.z>=b->bounds.min.z)))
			continue;

		int leafA=(a->left==-1);
		int leafB=(b->left==-1);

		if(leafA&&leafB)
		{
			if(a->objectIndex!=b->objectIndex)
				callback(&entityList->entities[a->objectIndex], &entityList->entities[b->objectIndex]);
		}
		else if(pair.a==pair.b)
		{
			int32_t l=a->left;
			int32_t r=a->right;

			assert(stackTop+3<=TEST_STACK_MAX&&"BVH test stack overflow");

			testStack[stackTop++]=(BVHPairStackObj_t) { l, l };
			testStack[stackTop++]=(BVHPairStackObj_t) { r, r };
			testStack[stackTop++]=(BVHPairStackObj_t) { l, r };
		}
		else if(leafA)
		{
			assert(stackTop+2<=TEST_STACK_MAX&&"BVH test stack overflow");

			testStack[stackTop++]=(BVHPairStackObj_t) { pair.a, b->left };
			testStack[stackTop++]=(BVHPairStackObj_t) { pair.a, b->right };
		}
		else if(leafB)
		{
			assert(stackTop+2<=TEST_STACK_MAX&&"BVH test stack overflow");

			testStack[stackTop++]=(BVHPairStackObj_t) { a->left, pair.b };
			testStack[stackTop++]=(BVHPairStackObj_t) { a->right, pair.b };
		}
		else
		{
			assert(stackTop+2<=TEST_STACK_MAX&&"BVH test stack overflow – increase TEST_STACK_MAX");

			if((2.0f*Vec3_LengthSq(Vec3_Subv(a->bounds.max, a->bounds.min)))>=(2.0f*Vec3_LengthSq(Vec3_Subv(b->bounds.max, b->bounds.min))))
			{
				testStack[stackTop++]=(BVHPairStackObj_t) { a->left, pair.b };
				testStack[stackTop++]=(BVHPairStackObj_t) { a->right, pair.b };
			}
			else
			{
				testStack[stackTop++]=(BVHPairStackObj_t) { pair.a, b->left };
				testStack[stackTop++]=(BVHPairStackObj_t) { pair.a, b->right };
			}
		}
	}
}

#define QUERY_STACK_MAX 64
static int32_t BVHQueryStackObj[QUERY_STACK_MAX];

static inline bool SphereAABBOverlap(vec3 point, float radius, aabb bounds)
{
	float distSq=0.0f;

	for(uint32_t i=0;i<3;i++)
	{
		float v=point.v[i];

		if(v<bounds.min.v[i])
		{
			float d=bounds.min.v[i]-v;
			distSq+=d*d;
		}
		else if(v>bounds.max.v[i])
		{
			float d=v-bounds.max.v[i];
			distSq+=d*d;
		}
	}

	return distSq<=(radius*radius);
}

void BVH_QuerySphere(BVH_t *bvh, EntityList_t *entityList, vec3 point, float radius, BVHQueryCallback_t callback, void *userdata)
{
	if(bvh->numNodes==0||entityList->entityCount==0)
		return;

	int32_t stackTop=0;
	BVHQueryStackObj[stackTop++]=0; // Start at root

	while(stackTop>0)
	{
		int32_t nodeIndex=BVHQueryStackObj[--stackTop];
		const BVHNode_t *node=&bvh->nodes[nodeIndex];

		// Cull this node if query sphere doesn't overlap its bounds
		if(!SphereAABBOverlap(point, radius, node->bounds))
			continue;

		// If leaf, run callback, otherwise descend into children
		if(node->left==-1)
			callback(&entityList->entities[node->objectIndex], userdata);
		else
		{
			assert(stackTop+2<=QUERY_STACK_MAX&&"BVH query stack overflow");
			BVHQueryStackObj[stackTop++]=node->left;
			BVHQueryStackObj[stackTop++]=node->right;
		}
	}
}

static inline bool AABBAABBOverlap(aabb a, aabb b)
{
	return (a.min.v[0]<=b.max.v[0]&&a.max.v[0]>=b.min.v[0])&&
	       (a.min.v[1]<=b.max.v[1]&&a.max.v[1]>=b.min.v[1])&&
	       (a.min.v[2]<=b.max.v[2]&&a.max.v[2]>=b.min.v[2]);
}

void BVH_QueryAABB(BVH_t *bvh, EntityList_t *entityList, aabb bounds, BVHQueryCallback_t callback, void *userdata)
{
	if(bvh->numNodes==0||entityList->entityCount==0)
		return;

	int32_t stackTop=0;
	BVHQueryStackObj[stackTop++]=0; // Start at root

	while(stackTop>0)
	{
		int32_t nodeIndex=BVHQueryStackObj[--stackTop];
		const BVHNode_t *node=&bvh->nodes[nodeIndex];

		// Cull this node if query AABB doesn't overlap its bounds
		if(!AABBAABBOverlap(bounds, node->bounds))
			continue;

		// If leaf, run callback, otherwise descend into children
		if(node->left==-1)
			callback(&entityList->entities[node->objectIndex], userdata);
		else
		{
			assert(stackTop+2<=QUERY_STACK_MAX&&"BVH query stack overflow");
			BVHQueryStackObj[stackTop++]=node->left;
			BVHQueryStackObj[stackTop++]=node->right;
		}
	}
}

// I don't love this setup... It does work though.
typedef struct
{
	vec3 origin, direction;
	float best;
	const RigidBody_t *ignoreA, *ignoreB;
	Entity_t *entity;
	vec3 normal;
} BVHRayQuery_t;

typedef struct
{
	int32_t nodeIndex;
	float distance;
} BVHRayStackObj_t;

static bool RayAABBIntersect(const vec3 origin, const vec3 direction, const aabb bounds, const float maxDistance, float *distance)
{
	float nearDistance=0.0f;
	float farDistance=maxDistance;

	for(uint32_t axis=0;axis<3;axis++)
	{
		if(direction.v[axis]==0.0f)
		{
			if(origin.v[axis]<bounds.min.v[axis]||origin.v[axis]>bounds.max.v[axis])
				return false;

			continue;
		}

		const float inverseDirection=1.0f/direction.v[axis];
		float t0=(bounds.min.v[axis]-origin.v[axis])*inverseDirection;
		float t1=(bounds.max.v[axis]-origin.v[axis])*inverseDirection;

		if(t0>t1)
		{
			const float temp=t0;
			t0=t1;
			t1=temp;
		}

		nearDistance=fmaxf(nearDistance, t0);
		farDistance=fminf(farDistance, t1);

		if(nearDistance>farDistance)
			return false;
	}

	*distance=nearDistance;
	return true;
}

static vec3 RayHitNormal(const RigidBody_t *body, const vec3 point)
{
	vec3 normal=Vec3b(0.0f);

	switch(body->type)
	{
		case RIGIDBODY_SPHERE:
			normal=Vec3_Subv(point, body->position);
			break;

		case RIGIDBODY_CAPSULE:
		{
			vec3 axis=QuatRotate(body->orientation, Vec3(0.0f, 1.0f, 0.0f));
			Vec3_Normalize(&axis);

			const float axial=clampf(Vec3_Dot(Vec3_Subv(point, body->position), axis), -body->radiusHeight.y, body->radiusHeight.y);
			const vec3 closestPoint=Vec3_Addv(body->position, Vec3_Muls(axis, axial));
			normal=Vec3_Subv(point, closestPoint);
			break;
		}

		case RIGIDBODY_OBB:
		{
			const vec3 localPoint=QuatRotate(QuatInverse(body->orientation), Vec3_Subv(point, body->position));
			const float faceDistance[3]=
			{
				fabsf(fabsf(localPoint.x)-body->size.x),
				fabsf(fabsf(localPoint.y)-body->size.y),
				fabsf(fabsf(localPoint.z)-body->size.z)
			};

			uint32_t axis=0;
			if(faceDistance[1]<faceDistance[axis])
				axis=1;
			if(faceDistance[2]<faceDistance[axis])
				axis=2;

			vec3 localNormal=Vec3b(0.0f);
			localNormal.v[axis]=localPoint.v[axis]>=0.0f?1.0f:-1.0f;
			normal=QuatRotate(body->orientation, localNormal);
			break;
		}

		default:
			break;
	}

	if(Vec3_LengthSq(normal)>FLT_EPSILON)
		Vec3_Normalize(&normal);

	return normal;
}

static void RayQueryEntity(BVHRayQuery_t *query, Entity_t *entity)
{
	const RigidBody_t *body=entity->body;

	if(!body||body==query->ignoreA||body==query->ignoreB||entity->objectType==ENTITYOBJECTTYPE_PROJECTILE)
		return;

	float t=-1.0f;

	switch(body->type)
	{
		case RIGIDBODY_SPHERE:
			t=RaySphereIntersect(query->origin, query->direction, body->position, body->radius);
			break;

		case RIGIDBODY_CAPSULE:
			t=RayCapsuleIntersect(query->origin, query->direction, body->position, body->radiusHeight.x, body->radiusHeight.y, body->orientation);
			break;

		case RIGIDBODY_OBB:
			t=RayOBBIntersect(query->origin, query->direction, body->position, body->size, body->orientation);
			break;

		default:
			break;
	}

	if(t>=0.0f&&t<query->best)
	{
		query->best=t;
		query->entity=entity;
		query->normal=RayHitNormal(body, Vec3_Addv(query->origin, Vec3_Muls(query->direction, t)));
	}
}

bool BVH_RaycastIgnoreBodies(BVH_t *bvh, EntityList_t *entityList, vec3 origin, vec3 direction, float maxDistance, const RigidBody_t *ignoreA, const RigidBody_t *ignoreB, BVHRayHit_t *hit)
{
	if(bvh->numNodes==0||entityList->entityCount==0||maxDistance<0.0f)
		return false;

	BVHRayStackObj_t stack[QUERY_STACK_MAX];
	int32_t stackTop=0;
	float rootDistance;

	if(!RayAABBIntersect(origin, direction, bvh->nodes[0].bounds, maxDistance, &rootDistance))
		return false;

	stack[stackTop++]=(BVHRayStackObj_t) { 0, rootDistance };

	BVHRayQuery_t query={ origin, direction, maxDistance, ignoreA, ignoreB, NULL, Vec3b(0.0f) };

	while(stackTop>0)
	{
		const BVHRayStackObj_t current=stack[--stackTop];

		if(current.distance>query.best)
			continue;

		const BVHNode_t *node=&bvh->nodes[current.nodeIndex];

		if(node->left==-1)
		{
			RayQueryEntity(&query, &entityList->entities[node->objectIndex]);
			continue;
		}

		float leftDistance, rightDistance;
		const bool hitLeft=RayAABBIntersect(origin, direction, bvh->nodes[node->left].bounds, query.best, &leftDistance);
		const bool hitRight=RayAABBIntersect(origin, direction, bvh->nodes[node->right].bounds, query.best, &rightDistance);

		if(hitLeft&&hitRight)
		{
			assert(stackTop+2<=QUERY_STACK_MAX&&"BVH raycast stack overflow");

			if(leftDistance<=rightDistance)
			{
				stack[stackTop++]=(BVHRayStackObj_t) { node->right, rightDistance };
				stack[stackTop++]=(BVHRayStackObj_t) { node->left, leftDistance };
			}
			else
			{
				stack[stackTop++]=(BVHRayStackObj_t) { node->left, leftDistance };
				stack[stackTop++]=(BVHRayStackObj_t) { node->right, rightDistance };
			}
		}
		else if(hitLeft||hitRight)
		{
			assert(stackTop+1<=QUERY_STACK_MAX&&"BVH raycast stack overflow");
			stack[stackTop++]=(BVHRayStackObj_t) { hitLeft?node->left:node->right, hitLeft?leftDistance:rightDistance };
		}
	}

	if(!query.entity)
		return false;

	hit->distance=query.best;
	hit->point=Vec3_Addv(origin, Vec3_Muls(direction, query.best));
	hit->normal=query.normal;
	hit->entity=query.entity;

	return true;
}

bool BVH_Raycast(BVH_t *bvh, EntityList_t *entityList, vec3 origin, vec3 direction, float maxDistance, const RigidBody_t *ignore, BVHRayHit_t *hit)
{
	return BVH_RaycastIgnoreBodies(bvh, entityList, origin, direction, maxDistance, ignore, NULL, hit);
}

bool BVH_PathTrace(BVH_t *bvh, EntityList_t *entityList, vec3 origin, vec3 direction, float maxDistance, const uint32_t maxBounces, const RigidBody_t *ignore, BVHPathTraceHitCallback_t onHit, BVHPathTraceMissCallback_t onMiss, void *userdata)
{
	if(bvh==NULL||entityList==NULL||!isfinite(maxDistance)||maxDistance<=0.0f||
	   !isfinite(origin.x)||!isfinite(origin.y)||!isfinite(origin.z)||
	   !isfinite(direction.x)||!isfinite(direction.y)||!isfinite(direction.z)||
	   maxBounces>BVH_PATHTRACE_MAX_BOUNCES)
		return false;

	const float directionLength=Vec3_Length(direction);
	if(!isfinite(directionLength)||directionLength<=FLT_EPSILON)
		return false;

	direction=Vec3_Muls(direction, 1.0f/directionLength);

	const float rayOffset=1.0e-3f;
	float pathLength=0.0f;
	uint32_t bounce=0;

	for(;;)
	{
		BVHRayHit_t hit;
		if(!BVH_Raycast(bvh, entityList, origin, direction, maxDistance, ignore, &hit))
		{
			if(onMiss)
			{
				const BVHPathTraceMiss_t miss=
				{
					.origin=origin,
					.direction=direction,
					.pathLength=pathLength,
					.remainingDistance=maxDistance,
					.bounce=bounce
				};
				onMiss(&miss, userdata);
			}

			return true;
		}

		pathLength+=hit.distance;
		const BVHPathTraceHit_t traceHit=
		{
			.origin=origin,
			.direction=direction,
			.pathLength=pathLength,
			.bounce=bounce,
			.hit=hit
		};

		if(onHit&&!onHit(&traceHit, userdata))
			return true;

		if(bounce>=maxBounces||Vec3_LengthSq(hit.normal)<=FLT_EPSILON)
			return true;

		const float remainingDistance=maxDistance-hit.distance-rayOffset;
		if(remainingDistance<=0.0f)
			return true;

		direction=Vec3_Reflect(hit.normal, direction);
		const float reflectedLength=Vec3_Normalize(&direction);
		if(!isfinite(reflectedLength)||reflectedLength<=FLT_EPSILON)
			return true;
		origin=Vec3_Addv(hit.point, Vec3_Muls(direction, rayOffset));
		maxDistance=remainingDistance;
		bounce++;
	}
}
