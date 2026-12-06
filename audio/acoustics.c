#include <float.h>
#include <math.h>
#include <string.h>
#include "../system/system.h"
#include "acoustics.h"

#define ACOUSTIC_RAY_EPSILON 0.00001f
#define ACOUSTIC_SURFACE_REFLECTIVITY 0.8f
#define ACOUSTIC_LATE_FIELD_REFLECTIVITY 0.9f
#define ACOUSTIC_DEFAULT_ABSORPTION_LOW 0.08f
#define ACOUSTIC_DEFAULT_ABSORPTION_MID 0.2f
#define ACOUSTIC_DEFAULT_ABSORPTION_HIGH 0.45f
#define ACOUSTIC_OCCLUDED_DIRECT_GAIN 0.08f
#define ACOUSTIC_MAX_SURFACES 48
#define ACOUSTIC_MIN_LATE_REVERB_SECONDS 0.5f
#define ACOUSTIC_MAX_LATE_REVERB_SECONDS 2.0f

typedef struct
{
	const RigidBody_t *body;
	uint32_t faceAxis;
	float faceSign;
	vec3 normal;
	vec3 point;
	float priority;
	float absorption[3];
} AcousticSurface_t;

typedef struct
{
	BVH_t *bvh;
	EntityList_t *entityList;
	const RigidBody_t *sourceBody;
	const RigidBody_t *listenerBody;
	vec3 source;
	vec3 listener;
	float directDistance;
	float maxPathLength;
} AcousticTraceContext_t;

static bool IsFiniteVec3(const vec3 value)
{
	return isfinite(value.x)&&isfinite(value.y)&&isfinite(value.z);
}

static void GetSurfaceAbsorption(const RigidBody_t *body, float absorption[3])
{
	const vec3 configured=body->acousticAbsorption;

	if(configured.x==0.0f&&configured.y==0.0f&&configured.z==0.0f)
	{
		absorption[0]=ACOUSTIC_DEFAULT_ABSORPTION_LOW;
		absorption[1]=ACOUSTIC_DEFAULT_ABSORPTION_MID;
		absorption[2]=ACOUSTIC_DEFAULT_ABSORPTION_HIGH;
		return;
	}

	absorption[0]=isfinite(configured.x)?clampf(configured.x, 0.0f, 1.0f):ACOUSTIC_DEFAULT_ABSORPTION_LOW;
	absorption[1]=isfinite(configured.y)?clampf(configured.y, 0.0f, 1.0f):ACOUSTIC_DEFAULT_ABSORPTION_MID;
	absorption[2]=isfinite(configured.z)?clampf(configured.z, 0.0f, 1.0f):ACOUSTIC_DEFAULT_ABSORPTION_HIGH;
}

static bool SegmentBlocked(BVH_t *bvh, EntityList_t *entityList, const vec3 start, const vec3 end, const RigidBody_t *ignoreA, const RigidBody_t *ignoreB)
{
	vec3 direction=Vec3_Subv(end, start);
	const float distance=Vec3_Normalize(&direction);

	if(distance<=2.0f*ACOUSTIC_RAY_EPSILON)
		return false;

	BVHRayHit_t hit;
	const vec3 rayOrigin=Vec3_Addv(start, Vec3_Muls(direction, ACOUSTIC_RAY_EPSILON));

	return BVH_RaycastIgnoreBodies(bvh, entityList, rayOrigin, direction, distance-2.0f*ACOUSTIC_RAY_EPSILON, ignoreA, ignoreB, &hit);
}

static bool IsReflectionPointOnFace(const RigidBody_t *body, const uint32_t faceAxis, const float faceSign, const vec3 point)
{
	const vec3 localPoint=QuatRotate(QuatInverse(body->orientation), Vec3_Subv(point, body->position));

	for(uint32_t axis=0;axis<3;axis++)
	{
		const float halfSize=body->size.v[axis];
		if(axis==faceAxis)
		{
			if(fabsf(localPoint.v[axis]-faceSign*halfSize)>ACOUSTIC_RAY_EPSILON)
				return false;
		}
		else if(fabsf(localPoint.v[axis])>halfSize+ACOUSTIC_RAY_EPSILON)
			return false;
	}

	return true;
}

static void AddReflection(AudioAcousticResponse_t *response, const AudioAcousticReflection_t reflection)
{
	if(response->reflectionCount<AUDIO_MAX_ACOUSTIC_REFLECTIONS)
	{
		response->reflections[response->reflectionCount++]=reflection;
		return;
	}

	uint32_t weakest=0;

	for(uint32_t i=1;i<response->reflectionCount;i++)
	{
		if(response->reflections[i].gain<response->reflections[weakest].gain)
			weakest=i;
	}

	if(reflection.gain>response->reflections[weakest].gain)
		response->reflections[weakest]=reflection;
}

static float DistanceToFace(const RigidBody_t *body, const uint32_t faceAxis, const float faceSign, const vec3 position)
{
	const vec3 local=QuatRotate(QuatInverse(body->orientation), Vec3_Subv(position, body->position));
	vec3 delta=Vec3b(0.0f);

	for(uint32_t axis=0;axis<3;axis++)
	{
		if(axis==faceAxis)
			delta.v[axis]=local.v[axis]-faceSign*body->size.v[axis];
		else
			delta.v[axis]=copysignf(fmaxf(fabsf(local.v[axis])-body->size.v[axis], 0.0f), local.v[axis]);
	}

	return Vec3_Length(delta);
}

static void AddSurface(AcousticSurface_t surfaces[ACOUSTIC_MAX_SURFACES], uint32_t *surfaceCount, const AcousticSurface_t surface)
{
	uint32_t index=*surfaceCount;

	if(index==ACOUSTIC_MAX_SURFACES)
	{
		index=0;
	
		for(uint32_t i=1;i<*surfaceCount;i++)
		{
			if(surfaces[i].priority>surfaces[index].priority)
				index=i;
		}

		if(surface.priority>=surfaces[index].priority)
			return;
	}
	else
	{
		(*surfaceCount)++;
	}

	surfaces[index]=surface;
}

static uint32_t GatherSurfaces(const AcousticTraceContext_t *context, AcousticSurface_t surfaces[ACOUSTIC_MAX_SURFACES])
{
	uint32_t surfaceCount=0;

	for(uint32_t i=0;i<context->entityList->entityCount;i++)
	{
		const Entity_t *entity=&context->entityList->entities[i];
		const RigidBody_t *body=entity->body;

		if(body==NULL||body==context->sourceBody||body==context->listenerBody||body->type!=RIGIDBODY_OBB||body->invMass!=0.0f||entity->objectType==ENTITYOBJECTTYPE_PROJECTILE)
			continue;

		for(uint32_t faceAxis=0;faceAxis<3;faceAxis++)
		{
			for(int32_t signIndex=-1;signIndex<=1;signIndex+=2)
			{
				const float faceSign=(float)signIndex;
				vec3 localNormal=Vec3b(0.0f);
				localNormal.v[faceAxis]=faceSign;

				const vec3 faceCenter=Vec3_Addv(body->position, QuatRotate(body->orientation, Vec3_Muls(localNormal, body->size.v[faceAxis])));
				const float priority=DistanceToFace(body, faceAxis, faceSign, context->source)+DistanceToFace(body, faceAxis, faceSign, context->listener);

				if(priority>context->maxPathLength)
					continue;

				AcousticSurface_t surface=
				{
					.body=body,
					.faceAxis=faceAxis,
					.faceSign=faceSign,
					.normal=QuatRotate(body->orientation, localNormal),
					.point=faceCenter,
					.priority=priority,
					.absorption={ 0.0f, 0.0f, 0.0f }
				};

				GetSurfaceAbsorption(body, surface.absorption);
				AddSurface(surfaces, &surfaceCount, surface);
			}
		}
	}

	return surfaceCount;
}

static vec3 MirrorPoint(const vec3 point, const AcousticSurface_t *surface)
{
	const float distance=Vec3_Dot(Vec3_Subv(point, surface->point), surface->normal);
	return Vec3_Subv(point, Vec3_Muls(surface->normal, 2.0f*distance));
}

static bool IntersectSurface(const vec3 start, const vec3 end, const AcousticSurface_t *surface, vec3 *point)
{
	const vec3 segment=Vec3_Subv(end, start);
	const float denominator=Vec3_Dot(segment, surface->normal);

	if(fabsf(denominator)<=FLT_EPSILON)
		return false;

	const float fraction=Vec3_Dot(Vec3_Subv(surface->point, start), surface->normal)/denominator;

	if(fraction<=0.0f||fraction>=1.0f)
		return false;

	*point=Vec3_Addv(start, Vec3_Muls(segment, fraction));

	return IsReflectionPointOnFace(surface->body, surface->faceAxis, surface->faceSign, *point);
}

static void AddPath(AudioAcousticResponse_t *response, const AcousticTraceContext_t *context, const vec3 *points, const AcousticSurface_t *const *surfaces, const uint32_t bounceCount)
{
	float pathLength=0.0f;
	vec3 previous=points[0];

	for(uint32_t i=1;i<=bounceCount+1;i++)
	{
		pathLength+=Vec3_Distance(previous, points[i]);
		previous=points[i];
	}

	if(pathLength>context->maxPathLength||pathLength<=context->directDistance)
		return;

	vec3 arrivalDirection=Vec3_Subv(points[bounceCount], points[bounceCount+1]);
	Vec3_Normalize(&arrivalDirection);

	const float baseGain=powf(ACOUSTIC_SURFACE_REFLECTIVITY, (float)bounceCount)*context->directDistance/pathLength;

	AudioAcousticReflection_t reflection=
	{
		.pathLength=pathLength,
		.delayDistance=pathLength-context->directDistance,
		.arrivalDirection=arrivalDirection,
		.bounceCount=bounceCount
	};

	for(uint32_t band=0;band<3;band++)
	{
		float gain=baseGain;

		for(uint32_t bounce=0;bounce<bounceCount;bounce++)
			gain*=sqrtf(1.0f-surfaces[bounce]->absorption[band]);

		reflection.bandGain[band]=gain;
	}

	reflection.gain=reflection.bandGain[1];

	for(uint32_t i=0;i<bounceCount;i++)
		reflection.reflectionPoints[i]=points[i+1];

	AddReflection(response, reflection);
}

static void TraceFirstOrder(const AcousticTraceContext_t *context, const AcousticSurface_t *surface, AudioAcousticResponse_t *response)
{
	const float sourceSide=Vec3_Dot(Vec3_Subv(context->source, surface->point), surface->normal);
	const float listenerSide=Vec3_Dot(Vec3_Subv(context->listener, surface->point), surface->normal);

	if(sourceSide*listenerSide<=ACOUSTIC_RAY_EPSILON*ACOUSTIC_RAY_EPSILON)
		return;

	const vec3 imageSource=MirrorPoint(context->source, surface);
	vec3 reflectionPoint;

	if(!IntersectSurface(imageSource, context->listener, surface, &reflectionPoint))
		return;

	const float pathLength=Vec3_Distance(context->source, reflectionPoint)+Vec3_Distance(reflectionPoint, context->listener);

	if(pathLength>context->maxPathLength||pathLength<=context->directDistance)
		return;

	if(SegmentBlocked(context->bvh, context->entityList, context->source, reflectionPoint, context->sourceBody, context->listenerBody)||SegmentBlocked(context->bvh, context->entityList, reflectionPoint, context->listener, surface->body, context->listenerBody))
		return;

	const vec3 points[]={ context->source, reflectionPoint, context->listener };
	const AcousticSurface_t *pathSurfaces[]={ surface };

	AddPath(response, context, points, pathSurfaces, 1);
}

static void TraceSecondOrder(const AcousticTraceContext_t *context, const AcousticSurface_t *first, const AcousticSurface_t *second, AudioAcousticResponse_t *response)
{
	if(first->body==second->body&&first->faceAxis==second->faceAxis&&first->faceSign==second->faceSign)
		return;

	const vec3 imageSourceFirst=MirrorPoint(context->source, first);
	const vec3 imageSourceSecond=MirrorPoint(imageSourceFirst, second);
	vec3 secondPoint, firstPoint;

	if(!IntersectSurface(context->listener, imageSourceSecond, second, &secondPoint)||!IntersectSurface(secondPoint, imageSourceFirst, first, &firstPoint))
		return;

	const float pathLength=Vec3_Distance(context->source, firstPoint)+Vec3_Distance(firstPoint, secondPoint)+Vec3_Distance(secondPoint, context->listener);

	if(pathLength>context->maxPathLength||pathLength<=context->directDistance)
		return;

	if(SegmentBlocked(context->bvh, context->entityList, context->source, firstPoint, context->sourceBody, first->body)||
	   SegmentBlocked(context->bvh, context->entityList, firstPoint, secondPoint, first->body, second->body)||
	   SegmentBlocked(context->bvh, context->entityList, secondPoint, context->listener, second->body, context->listenerBody))
		return;

	const vec3 points[]={ context->source, firstPoint, secondPoint, context->listener };
	const AcousticSurface_t *pathSurfaces[]={ first, second };

	AddPath(response, context, points, pathSurfaces, 2);
}

static void BuildLateReverb(AudioAcousticResponse_t *response)
{
	if(response->reflectionCount==0)
		return;

	float reflectionEnergy=0.0f;
	float weightedSegmentLength=0.0f;
	float weightedStartDistance=0.0f;
	float totalWeight=0.0f;

	for(uint32_t i=0;i<response->reflectionCount;i++)
	{
		const AudioAcousticReflection_t *reflection=&response->reflections[i];
		const float weight=reflection->gain*reflection->gain;

		reflectionEnergy+=weight;
		weightedSegmentLength+=weight*reflection->pathLength/(float)(reflection->bounceCount+1);
		weightedStartDistance+=weight*reflection->delayDistance;
		totalWeight+=weight;
	}

	if(totalWeight<=FLT_EPSILON)
		return;

	response->lateReverbStartDistance=weightedStartDistance/totalWeight;

	const float meanSegmentLength=weightedSegmentLength/totalWeight;
	const float dbLossPerBounce=-20.0f*log10f(ACOUSTIC_LATE_FIELD_REFLECTIVITY);
	const float meanFreeTime=meanSegmentLength/(343.0f*WORLD_SCALE);

	response->lateReverbDecaySeconds=fminf(ACOUSTIC_MAX_LATE_REVERB_SECONDS, fmaxf(ACOUSTIC_MIN_LATE_REVERB_SECONDS, meanFreeTime*60.0f/dbLossPerBounce));
	response->lateReverbGain=fminf(sqrtf(reflectionEnergy)*0.5f, 0.5f);
}

bool Audio_BuildAcousticResponse(BVH_t *bvh, EntityList_t *entityList, const vec3 source, const vec3 listener, const RigidBody_t *sourceBody, const RigidBody_t *listenerBody, const float maxPathLength, AudioAcousticResponse_t *response)
{
	if(bvh==NULL||entityList==NULL||response==NULL||!IsFiniteVec3(source)||!IsFiniteVec3(listener)||!isfinite(maxPathLength)||maxPathLength<=0.0f)
		return false;

	memset(response, 0, sizeof(*response));

	response->source=source;
	response->listener=listener;

	const float directDistance=Vec3_Distance(source, listener);

	if(directDistance<=ACOUSTIC_RAY_EPSILON)
	{
		response->directGain=1.0f;
		return true;
	}

	const AcousticTraceContext_t context=
	{
		.bvh=bvh,
		.entityList=entityList,
		.sourceBody=sourceBody,
		.listenerBody=listenerBody,
		.source=source,
		.listener=listener,
		.directDistance=directDistance,
		.maxPathLength=maxPathLength
	};

	response->directGain=SegmentBlocked(context.bvh, context.entityList, context.source, context.listener, context.sourceBody, context.listenerBody)?ACOUSTIC_OCCLUDED_DIRECT_GAIN:1.0f;

	AcousticSurface_t surfaces[ACOUSTIC_MAX_SURFACES];
	const uint32_t surfaceCount=GatherSurfaces(&context, surfaces);

	for(uint32_t i=0;i<surfaceCount;i++)
		TraceFirstOrder(&context, &surfaces[i], response);

	for(uint32_t first=0;first<surfaceCount;first++)
	{
		for(uint32_t second=0;second<surfaceCount;second++)
			TraceSecondOrder(&context, &surfaces[first], &surfaces[second], response);
	}

	BuildLateReverb(response);

	return true;
}
