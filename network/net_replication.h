#ifndef __NET_REPLICATION_H__
#define __NET_REPLICATION_H__

#include <stdint.h>
#include <stdbool.h>
#include "net_host.h"

#define NETREP_MAX_ENTITIES	10240	// Entity IDs must be below this
#define NETREP_REFRESH		1.0		// Resend unchanged entities this often (seconds)

typedef struct
{
	float position[3];
	float velocity[3];
	float orientation[4];
	float angularVelocity[3];
} NetRepState_t;

// Set once at spawn. If any of it changes, the entity is respawned on clients.
typedef struct
{
	uint32_t objectType, modelID, bodyType;
	float dims[3];
	float mass, inertia;
} NetRepInfo_t;

typedef struct NetRepServer_s NetRepServer_t;

NetRepServer_t *NetRepServer_Create(NetHost_t *host);
void NetRepServer_Destroy(NetRepServer_t *rep);
void NetRepServer_AddPeer(NetRepServer_t *rep, uint32_t peer);		// On NETMSG_CONNECT
void NetRepServer_RemovePeer(NetRepServer_t *rep, uint32_t peer);	// On NETMSG_DISCONNECT

// Each network tick: Begin, Entity for every live entity, End.
// Spawns and destroys are worked out from what appears and disappears.
void NetRepServer_Begin(NetRepServer_t *rep);
void NetRepServer_Entity(NetRepServer_t *rep, uint32_t id, const NetRepInfo_t *info, const NetRepState_t *state);
void NetRepServer_End(NetRepServer_t *rep, double now);

typedef struct
{
	void *user;
	bool (*spawn)(void *user, uint32_t id, const NetRepInfo_t *info, const NetRepState_t *state);
	void (*update)(void *user, uint32_t id, const NetRepState_t *state);
	void (*destroy)(void *user, uint32_t id);
} NetRepCallbacks_t;

typedef struct
{
	NetRepCallbacks_t callbacks;
	struct { bool alive; uint32_t generation, tick; } entities[NETREP_MAX_ENTITIES];
} NetRepClient_t;

void NetRepClient_Init(NetRepClient_t *rep, NetRepCallbacks_t callbacks);
bool NetRepClient_Message(NetRepClient_t *rep, const NetMsg_t *msg);	// False if not a replication message
void NetRepClient_Reset(NetRepClient_t *rep);	// Destroys everything, use on disconnect

#endif
