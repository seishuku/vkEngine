#include <string.h>
#include "net_entity.h"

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

	memset(body, 0, sizeof(*body));
	body->type=(RigidBodyType_e)info->bodyType;
	memcpy(&body->size, info->dims, sizeof(info->dims));
	body->mass=info->mass;
	body->invMass=info->mass>0.0f?1.0f/info->mass:0.0f;
	body->inertia=info->inertia;
	body->invInertia=info->inertia>0.0f?1.0f/info->inertia:0.0f;
	Apply(body, state);

	client->localID[id]=client->create(info->objectType, info->modelID, body);

	return client->localID[id]!=UINT32_MAX;
}

static void Update(void *user, uint32_t id, const NetRepState_t *state)
{
	NetEntityClient_t *client=(NetEntityClient_t *)user;

	if(id!=client->ownedID)
		Apply(&client->bodies[id], state);
}

static void Destroy(void *user, uint32_t id)
{
	NetEntityClient_t *client=(NetEntityClient_t *)user;

	EntityList_Remove(client->list, client->localID[id]);
}

NetRepCallbacks_t NetEntity_Callbacks(NetEntityClient_t *client)
{
	return (NetRepCallbacks_t){ client, Spawn, Update, Destroy };
}
