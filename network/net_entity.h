#ifndef __NET_ENTITY_H__
#define __NET_ENTITY_H__

// Connects replication to the engine's Entity_t and RigidBody_t
#include "../utils/entitylist.h"
#include "net_replication.h"

// Server: call once per network tick
void NetEntity_Gather(NetRepServer_t *rep, EntityList_t *list, double now);

typedef struct
{
	EntityList_t *list;
	// Add an entity using this body (model, textures, transform are up to the game),
	// returning its local ID, or UINT32_MAX on failure
	uint32_t (*create)(uint32_t objectType, uint32_t modelID, RigidBody_t *body);
	uint32_t ownedID;	// Server ID this client controls (its state isn't overwritten), UINT32_MAX for none

	uint32_t localID[NETREP_MAX_ENTITIES];
	RigidBody_t bodies[NETREP_MAX_ENTITIES];
} NetEntityClient_t;

NetRepCallbacks_t NetEntity_Callbacks(NetEntityClient_t *client);

#endif
