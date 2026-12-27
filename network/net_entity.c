#include <string.h>
#include <math.h>
#include "net_entity.h"

#define SMOOTH_RATE		15.0f	// How fast errors are corrected, higher is snappier
#define SNAP_DISTANCE	10.0f	// Errors bigger than this jump straight there
#define MAX_PREDICT		1.5f	// Stop predicting if updates stop arriving

_Static_assert(sizeof(vec3)==3*sizeof(float)&&sizeof(vec4)==4*sizeof(float), "vector types must be packed floats");

void NetEntity_Gather(NetRepServer_t *rep, EntityList_t *list, double now)
{
	NetRepServer_Begin(rep);

	for(uint32_t i=0;i<list->entityCount;i++)
	{
		const Entity_t *entity=&list->entities[i];
		const RigidBody_t *body=entity->body;

		if(!body||entity->remove)
			continue;

		NetRepInfo_t info={ (uint32_t)entity->objectType, entity->modelID, (uint32_t)body->type, { 0 }, body->mass, body->inertia };
		memcpy(info.dims, &body->size, sizeof(info.dims));	// Covers the whole union

		NetRepState_t state;
		memcpy(state.position, &body->position, sizeof(state.position));
		memcpy(state.velocity, &body->velocity, sizeof(state.velocity));
		memcpy(state.orientation, &body->orientation, sizeof(state.orientation));
		memcpy(state.angularVelocity, &body->angularVelocity, sizeof(state.angularVelocity));

		NetRepServer_Entity(rep, entity->ID, &info, &state);
	}

	NetRepServer_End(rep, now);
}

static void Apply(RigidBody_t *body, const NetRepState_t *state)
{
	memcpy(&body->position, state->position, sizeof(state->position));
	memcpy(&body->velocity, state->velocity, sizeof(state->velocity));
	memcpy(&body->orientation, state->orientation, sizeof(state->orientation));
	memcpy(&body->angularVelocity, state->angularVelocity, sizeof(state->angularVelocity));
}

static bool Spawn(void *user, uint32_t id, const NetRepInfo_t *info, const NetRepState_t *state)
{
	NetEntityClient_t *client=(NetEntityClient_t *)user;
	RigidBody_t *body=&client->bodies[id];

	if(id==client->ownedID)
	{
		client->localID[id]=UINT32_MAX;	// The game already has its own ship
		return true;
	}

	memset(body, 0, sizeof(*body));
	body->type=(RigidBodyType_e)info->bodyType;
	memcpy(&body->size, info->dims, sizeof(info->dims));
	body->mass=info->mass;
	body->invMass=info->mass>0.0f?1.0f/info->mass:0.0f;
	body->inertia=info->inertia;
	body->invInertia=info->inertia>0.0f?1.0f/info->inertia:0.0f;
	Apply(body, state);
	client->targets[id]=*body;
	client->age[id]=0.0f;

	client->localID[id]=client->create(info->objectType, info->modelID, body);

	return client->localID[id]!=UINT32_MAX;
}

static void Update(void *user, uint32_t id, const NetRepState_t *state)
{
	NetEntityClient_t *client=(NetEntityClient_t *)user;

	Apply(&client->targets[id], state);
	client->age[id]=0.0f;
}

static void Destroy(void *user, uint32_t id)
{
	NetEntityClient_t *client=(NetEntityClient_t *)user;

	if(client->localID[id]!=UINT32_MAX)
		EntityList_Remove(client->list, client->localID[id]);
}

static void Correct(RigidBody_t *body, const RigidBody_t *target, float amount)
{
	const vec3 error=Vec3_Subv(target->position, body->position);

	if(Vec3_Dot(error, error)>SNAP_DISTANCE*SNAP_DISTANCE)
		amount=1.0f;

	body->position=Vec3_Addv(body->position, Vec3_Muls(error, amount));

	// q and -q are the same rotation, blend the short way around
	vec4 q=target->orientation;

	if(body->orientation.x*q.x+body->orientation.y*q.y+body->orientation.z*q.z+body->orientation.w*q.w<0.0f)
		q=Vec4_Muls(q, -1.0f);

	body->orientation=Vec4_Lerp(body->orientation, q, amount);
	Vec4_Normalize(&body->orientation);

	body->velocity=target->velocity;
	body->angularVelocity=target->angularVelocity;
}

void NetEntity_Smooth(NetEntityClient_t *client, const NetRepClient_t *rep, float dt)
{
	const float amount=1.0f-expf(-SMOOTH_RATE*dt);

	for(uint32_t id=0;id<NETREP_MAX_ENTITIES;id++)
	{
		if(!rep->entities[id].alive||id==client->ownedID)
			continue;

		// Move both forward, then close the remaining gap, so steady motion doesn't lag
		if(client->age[id]<MAX_PREDICT)
		{
			client->age[id]+=dt;
			PhysicsIntegrate(&client->bodies[id], dt);
			PhysicsIntegrate(&client->targets[id], dt);
		}

		Correct(&client->bodies[id], &client->targets[id], amount);
	}
}

NetRepCallbacks_t NetEntity_Callbacks(NetEntityClient_t *client)
{
	return (NetRepCallbacks_t){ client, Spawn, Update, Destroy };
}
