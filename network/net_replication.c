#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../system/system.h"
#include "net_replication.h"

#define MSG_LIFECYCLE	0xA0	// Reliable: a list of spawns and destroys
#define MSG_UPDATE		0xA1	// Unreliable: tick, then a list of states

#define OP_SPAWN		1
#define OP_DESTROY		2

#define STATE_BYTES		52
#define SPAWN_BYTES		(1+4+4+32+STATE_BYTES)
#define DESTROY_BYTES	(1+4)
#define UPDATE_BYTES	(4+4+STATE_BYTES)

typedef struct
{
	bool alive;
	uint32_t generation, seen;
	double lastSent;
	NetRepInfo_t info;
	NetRepState_t state, sent;
} Tracked_t;

struct NetRepServer_s
{
	NetHost_t *host;
	uint32_t frame, nextGeneration, cursor;
	bool peers[NETHOST_MAX_PEERS];
	uint32_t known[NETHOST_MAX_PEERS][NETREP_MAX_ENTITIES];	// Generation each peer has, 0 = none
	Tracked_t entities[NETREP_MAX_ENTITIES];
};

static uint8_t *Put32(uint8_t *p, uint32_t v)
{
	for(int i=0;i<4;i++)
		*p++=(uint8_t)(v>>(i*8));
	return p;
}

static uint32_t Get32(const uint8_t **p)
{
	uint32_t v=0;
	for(int i=0;i<4;i++)
		v|=(uint32_t)(*(*p)++)<<(i*8);
	return v;
}

// NetRepInfo_t and NetRepState_t are all 32 bit fields
static uint8_t *PutWords(uint8_t *p, const void *data, size_t bytes)
{
	for(size_t i=0;i<bytes;i+=4)
	{
		uint32_t v;
		memcpy(&v, (const uint8_t *)data+i, 4);
		p=Put32(p, v);
	}
	return p;
}

static void GetWords(const uint8_t **p, void *data, size_t bytes)
{
	for(size_t i=0;i<bytes;i+=4)
	{
		uint32_t v=Get32(p);
		memcpy((uint8_t *)data+i, &v, 4);
	}
}

static bool Differs(const float *a, const float *b, float epsilon)
{
	for(int i=0;i<3;i++)
		if(fabsf(a[i]-b[i])>epsilon)
			return true;
	return false;
}

static bool Changed(const NetRepState_t *a, const NetRepState_t *b)
{
	for(int i=0;i<4;i++)
		if(fabsf(a->orientation[i]-b->orientation[i])>0.0005f)
			return true;

	return Differs(a->position, b->position, 0.01f)||Differs(a->velocity, b->velocity, 0.001f)||
		   Differs(a->angularVelocity, b->angularVelocity, 0.001f);
}

NetRepServer_t *NetRepServer_Create(NetHost_t *host)
{
	NetRepServer_t *rep=(NetRepServer_t *)Zone_Calloc(zone, sizeof(NetRepServer_t), 1);

	if(rep)
		rep->host=host;

	return rep;
}

void NetRepServer_Destroy(NetRepServer_t *rep)
{
	Zone_Free(zone, rep);
}

void NetRepServer_AddPeer(NetRepServer_t *rep, uint32_t peer)
{
	memset(rep->known[peer], 0, sizeof(rep->known[peer]));
	rep->peers[peer]=true;
}

void NetRepServer_RemovePeer(NetRepServer_t *rep, uint32_t peer)
{
	rep->peers[peer]=false;
}

void NetRepServer_Begin(NetRepServer_t *rep)
{
	rep->frame++;
}

void NetRepServer_Entity(NetRepServer_t *rep, uint32_t id, const NetRepInfo_t *info, const NetRepState_t *state)
{
	if(id>=NETREP_MAX_ENTITIES)
		return;

	Tracked_t *e=&rep->entities[id];

	if(!e->alive||memcmp(&e->info, info, sizeof(*info))!=0)
	{
		e->alive=true;
		e->generation=++rep->nextGeneration;
		e->info=*info;
		e->sent=*state;
		e->lastSent=0.0;
	}

	e->state=*state;
	e->seen=rep->frame;
}

// Bring one peer's set of entities in line with ours. Anything that
// doesn't fit in the send queue is picked up again next tick.
static void SendLifecycle(NetRepServer_t *rep, uint32_t peer)
{
	uint8_t msg[NETHOST_MAX_MESSAGE]={ MSG_LIFECYCLE };
	uint8_t *p=msg+1;
	uint32_t ids[NETHOST_MAX_MESSAGE/DESTROY_BYTES];
	uint32_t count=0;

	for(uint32_t id=0;id<=NETREP_MAX_ENTITIES;id++)
	{
		const Tracked_t *e=id<NETREP_MAX_ENTITIES?&rep->entities[id]:NULL;
		uint32_t want=(e&&e->alive)?e->generation:0;
		bool differs=e&&rep->known[peer][id]!=want;

		if(count&&(!e||(differs&&(size_t)(p-msg)+SPAWN_BYTES>sizeof(msg))))
		{
			if(!NetHost_Send(rep->host, peer, NET_RELIABLE, msg, (uint32_t)(p-msg)))
				return;

			for(uint32_t i=0;i<count;i++)
				rep->known[peer][ids[i]]=rep->entities[ids[i]].alive?rep->entities[ids[i]].generation:0;

			p=msg+1;
			count=0;
		}

		if(!differs)
			continue;

		if(want)
		{
			*p++=OP_SPAWN;
			p=Put32(p, id);
			p=Put32(p, want);
			p=PutWords(p, &e->info, sizeof(e->info));
			p=PutWords(p, &e->state, sizeof(e->state));
		}
		else
		{
			*p++=OP_DESTROY;
			p=Put32(p, id);
		}

		ids[count++]=id;
	}
}

static void SendUpdates(NetRepServer_t *rep, double now)
{
	uint8_t msg[NETHOST_MAX_MESSAGE]={ MSG_UPDATE };
	uint8_t *start=Put32(msg+1, rep->frame), *p=start;
	uint32_t ids[NETHOST_MAX_MESSAGE/UPDATE_BYTES];
	uint32_t count=0, first=rep->cursor;

	for(uint32_t n=0;n<=NETREP_MAX_ENTITIES;n++)
	{
		bool end=n==NETREP_MAX_ENTITIES;
		uint32_t id=(first+n)%NETREP_MAX_ENTITIES;
		Tracked_t *e=&rep->entities[id];
		bool want=!end&&e->alive&&(Changed(&e->state, &e->sent)||now-e->lastSent>=NETREP_REFRESH);

		if(count&&(end||(want&&(size_t)(p-msg)+UPDATE_BYTES>sizeof(msg))))
		{
			// Each peer only gets the records for entities it has
			for(uint32_t peer=0;peer<NETHOST_MAX_PEERS;peer++)
			{
				if(!rep->peers[peer])
					continue;

				uint8_t out[NETHOST_MAX_MESSAGE];
				memcpy(out, msg, (size_t)(start-msg));
				uint8_t *o=out+(start-msg);

				for(uint32_t i=0;i<count;i++)
				{
					if(rep->known[peer][ids[i]]==rep->entities[ids[i]].generation)
					{
						memcpy(o, start+i*UPDATE_BYTES, UPDATE_BYTES);
						o+=UPDATE_BYTES;
					}
				}

				if(o!=out+(start-msg)&&!NetHost_Send(rep->host, peer, NET_UNRELIABLE, out, (uint32_t)(o-out)))
				{
					rep->cursor=ids[0];	// Out of room, resume here next tick
					return;
				}
			}

			for(uint32_t i=0;i<count;i++)
			{
				rep->entities[ids[i]].sent=rep->entities[ids[i]].state;
				rep->entities[ids[i]].lastSent=now;
			}

			p=start;
			count=0;
		}

		if(want)
		{
			p=Put32(p, id);
			p=Put32(p, e->generation);
			p=PutWords(p, &e->state, sizeof(e->state));
			ids[count++]=id;
		}
	}
}

void NetRepServer_End(NetRepServer_t *rep, double now)
{
	for(uint32_t id=0;id<NETREP_MAX_ENTITIES;id++)
	{
		if(rep->entities[id].alive&&rep->entities[id].seen!=rep->frame)
			rep->entities[id].alive=false;
	}

	for(uint32_t peer=0;peer<NETHOST_MAX_PEERS;peer++)
	{
		if(rep->peers[peer])
			SendLifecycle(rep, peer);
	}

	SendUpdates(rep, now);
}

void NetRepClient_Init(NetRepClient_t *rep, NetRepCallbacks_t callbacks)
{
	memset(rep, 0, sizeof(*rep));
	rep->callbacks=callbacks;
}

static void ClientDestroy(NetRepClient_t *rep, uint32_t id)
{
	if(!rep->entities[id].alive)
		return;

	rep->entities[id].alive=false;
	rep->callbacks.destroy(rep->callbacks.user, id);
}

void NetRepClient_Reset(NetRepClient_t *rep)
{
	for(uint32_t id=0;id<NETREP_MAX_ENTITIES;id++)
		ClientDestroy(rep, id);
}

bool NetRepClient_Message(NetRepClient_t *rep, const NetMsg_t *msg)
{
	if(msg->type!=NETMSG_DATA||msg->size<1||(msg->data[0]!=MSG_LIFECYCLE&&msg->data[0]!=MSG_UPDATE))
		return false;

	const uint8_t *p=msg->data+1, *end=msg->data+msg->size;

	if(msg->data[0]==MSG_LIFECYCLE)
	{
		while(end-p>=DESTROY_BYTES)
		{
			uint8_t op=*p++;
			uint32_t id=Get32(&p);

			if(id>=NETREP_MAX_ENTITIES||(op!=OP_SPAWN&&op!=OP_DESTROY))
				break;

			ClientDestroy(rep, id);

			if(op==OP_DESTROY)
				continue;

			if(end-p<SPAWN_BYTES-DESTROY_BYTES)
				break;

			NetRepInfo_t info;
			NetRepState_t state;
			uint32_t generation=Get32(&p);
			GetWords(&p, &info, sizeof(info));
			GetWords(&p, &state, sizeof(state));

			if(rep->callbacks.spawn(rep->callbacks.user, id, &info, &state))
			{
				rep->entities[id].alive=true;
				rep->entities[id].generation=generation;
				rep->entities[id].tick=0;
			}
		}
	}
	else if(end-p>=4)
	{
		uint32_t tick=Get32(&p);

		while(end-p>=UPDATE_BYTES)
		{
			NetRepState_t state;
			uint32_t id=Get32(&p), generation=Get32(&p);
			GetWords(&p, &state, sizeof(state));

			// Ignore unknown, previous-life and out of order states
			if(id<NETREP_MAX_ENTITIES&&rep->entities[id].alive&&rep->entities[id].generation==generation&&
			   (int32_t)(tick-rep->entities[id].tick)>0)
			{
				rep->entities[id].tick=tick;
				rep->callbacks.update(rep->callbacks.user, id, &state);
			}
		}
	}

	return true;
}
