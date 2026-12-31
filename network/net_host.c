#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../system/system.h"
#include "network.h"
#include "net_host.h"

// Packet: protocol u32, type u8, session u32
// DATA adds: ack u32 (next reliable seq wanted), ackBits u32 (seqs received past ack),
// then messages: channel u8, size u16, [seq u32 if reliable], payload
#define PROTOCOL_ID		0x314E4554u
#define HEADER_SIZE		9
#define DATA_HEADER		(HEADER_SIZE+8)
#define UNRELIABLE_SIZE	(32*1024)
#define INBOX_COUNT		1024
#define INBOX_BYTES		(1024*1024)
#define SIM_COUNT		512

enum
{
	PACKET_CONNECT=1,
	PACKET_ACCEPT,
	PACKET_DISCONNECT,
	PACKET_DATA
};

typedef enum
{
	PEER_FREE,
	PEER_CONNECTING,
	PEER_CONNECTED
} PeerState_e;

typedef struct
{
	bool used;			// Send side: awaiting ack. Receive side: holding data
	double sentTime;	// Negative if never sent

	uint16_t size;
	uint8_t data[NETHOST_MAX_MESSAGE];
} Slot_t;

typedef struct
{
	PeerState_e state;

	NetAddress_t address;

	uint32_t session;

	double lastReceived, lastSent, started;

	bool ackPending;

	uint32_t sendBase, sendNext, recvNext;

	Slot_t send[NETHOST_QUEUE_SIZE];
	Slot_t recv[NETHOST_WINDOW];

	uint8_t unreliable[UNRELIABLE_SIZE];	// size u16, payload
	uint32_t unreliableUsed;
} Peer_t;

typedef struct
{
	NetMsgType_e type;
	uint32_t peer, offset, size;
} Inbox_t;

typedef struct
{
	bool used;
	double due;

	NetAddress_t address;

	uint32_t size;
	uint8_t data[NETHOST_MAX_PACKET];
} SimPacket_t;

struct NetHost_s
{
	Socket_t socket;

	bool listening;

	double now;

	uint32_t largestPacket;

	Peer_t peers[NETHOST_MAX_PEERS];

	Inbox_t inbox[INBOX_COUNT];
	uint32_t inboxHead, inboxCount, inboxUsed;
	uint8_t inboxData[INBOX_BYTES];

	NetSim_t sim;
	uint32_t rng;
	SimPacket_t delayed[SIM_COUNT];
};

static uint8_t *Put8(uint8_t *p, uint8_t v) { *p=v; return p+1; }
static uint8_t *Put16(uint8_t *p, uint16_t v) { p=Put8(p, (uint8_t)v); return Put8(p, (uint8_t)(v>>8)); }
static uint8_t *Put32(uint8_t *p, uint32_t v) { p=Put16(p, (uint16_t)v); return Put16(p, (uint16_t)(v>>16)); }
static uint16_t Get16(const uint8_t *p) { return (uint16_t)(p[0]|(p[1]<<8)); }
static uint32_t Get32(const uint8_t *p) { return (uint32_t)Get16(p)|((uint32_t)Get16(p+2)<<16); }

static float Random(NetHost_t *host)
{
	host->rng^=host->rng<<13;
	host->rng^=host->rng>>17;
	host->rng^=host->rng<<5;
	return (float)(host->rng>>8)/16777216.0f;
}

static void SendNow(NetHost_t *host, NetAddress_t to, uint8_t *data, uint32_t size)
{
	Network_SocketSend(host->socket, data, size, to.host, to.port);
}

// All outgoing packets come through here
static void Transmit(NetHost_t *host, NetAddress_t to, uint8_t *data, uint32_t size)
{
	if(size>host->largestPacket)
		host->largestPacket=size;

	const NetSim_t *sim=&host->sim;

	if(sim->loss>0.0f&&Random(host)<sim->loss)
		return;

	int copies=(sim->duplicate>0.0f&&Random(host)<sim->duplicate)?2:1;

	for(int c=0;c<copies;c++)
	{
		if(sim->delay<=0.0&&sim->jitter<=0.0)
		{
			SendNow(host, to, data, size);
			continue;
		}

		for(uint32_t i=0;i<SIM_COUNT;i++)
		{
			SimPacket_t *d=&host->delayed[i];

			if(d->used)
				continue;

			d->used=true;
			d->due=host->now+sim->delay+sim->jitter*Random(host);
			d->address=to;
			d->size=size;
			memcpy(d->data, data, size);
			break;
		}
	}
}

static void ReleaseDelayed(NetHost_t *host)
{
	for(uint32_t i=0;i<SIM_COUNT;i++)
	{
		SimPacket_t *d=&host->delayed[i];

		if(d->used&&d->due<=host->now)
		{
			SendNow(host, d->address, d->data, d->size);
			d->used=false;
		}
	}
}

static uint8_t *WriteHeader(uint8_t *p, uint8_t type, uint32_t session)
{
	p=Put32(p, PROTOCOL_ID);
	p=Put8(p, type);
	return Put32(p, session);
}

static void SendControl(NetHost_t *host, NetAddress_t to, uint8_t type, uint32_t session)
{
	uint8_t packet[HEADER_SIZE];
	WriteHeader(packet, type, session);
	Transmit(host, to, packet, HEADER_SIZE);
}

static bool PushInbox(NetHost_t *host, NetMsgType_e type, uint32_t peer, const uint8_t *data, uint32_t size)
{
	// Keep some room back so connect/disconnect notices aren't crowded out by data
	uint32_t limit=(type==NETMSG_DATA)?INBOX_COUNT-2*NETHOST_MAX_PEERS:INBOX_COUNT;

	if(host->inboxCount>=limit||host->inboxUsed+size>INBOX_BYTES)
		return false;

	host->inbox[host->inboxCount++]=(Inbox_t){ type, peer, host->inboxUsed, size };

	if(size)
		memcpy(host->inboxData+host->inboxUsed, data, size);

	host->inboxUsed+=size;

	return true;
}

static void StartPeer(Peer_t *peer, PeerState_e state, NetAddress_t address, uint32_t session, double now)
{
	memset(peer, 0, sizeof(*peer));
	peer->state=state;
	peer->address=address;
	peer->session=session;
	peer->lastReceived=peer->started=now;
	peer->lastSent=-1.0;
}

static void DropPeer(NetHost_t *host, uint32_t id)
{
	host->peers[id].state=PEER_FREE;
	PushInbox(host, NETMSG_DISCONNECT, id, NULL, 0);
}

static int32_t FindPeer(const NetHost_t *host, NetAddress_t address)
{
	for(uint32_t i=0;i<NETHOST_MAX_PEERS;i++)
	{
		const Peer_t *peer=&host->peers[i];

		if(peer->state!=PEER_FREE&&peer->address.host==address.host&&peer->address.port==address.port)
			return (int32_t)i;
	}

	return -1;
}

static void HandleConnect(NetHost_t *host, NetAddress_t from, uint32_t session)
{
	if(!host->listening)
		return;

	int32_t id=FindPeer(host, from);

	if(id>=0&&host->peers[id].session!=session)	// Same address, new run of the client
	{
		DropPeer(host, (uint32_t)id);
		id=-1;
	}

	if(id<0)
	{
		for(uint32_t i=0;i<NETHOST_MAX_PEERS;i++)
		{
			if(host->peers[i].state==PEER_FREE)
			{
				if(!PushInbox(host, NETMSG_CONNECT, i, NULL, 0))
					return;

				StartPeer(&host->peers[i], PEER_CONNECTED, from, session, host->now);
				id=(int32_t)i;
				break;
			}
		}
	}

	if(id>=0)
		SendControl(host, from, PACKET_ACCEPT, session);
}

// Drop acked messages and slide the send window
static void HandleAcks(Peer_t *peer, uint32_t ack, uint32_t ackBits)
{
	// Ignore acks for things never sent (also rejects stale, reordered acks)
	if(ack-peer->sendBase>peer->sendNext-peer->sendBase)
		return;

	for(uint32_t seq=peer->sendBase;seq!=ack;seq++)
		peer->send[seq%NETHOST_QUEUE_SIZE].used=false;

	for(uint32_t i=0;i<NETHOST_WINDOW;i++)
	{
		uint32_t seq=ack+1+i;

		if((ackBits&(1u<<i))&&seq-ack<peer->sendNext-ack)
			peer->send[seq%NETHOST_QUEUE_SIZE].used=false;
	}

	peer->sendBase=ack;

	while(peer->sendBase!=peer->sendNext&&!peer->send[peer->sendBase%NETHOST_QUEUE_SIZE].used)
		peer->sendBase++;
}

// Hand over any reliable messages that are now in order
static void DeliverReliable(NetHost_t *host, uint32_t id)
{
	Peer_t *peer=&host->peers[id];

	while(true)
	{
		Slot_t *slot=&peer->recv[peer->recvNext%NETHOST_WINDOW];

		// If the inbox is full, leave it unacked and try again next frame
		if(!slot->used||!PushInbox(host, NETMSG_DATA, id, slot->data, slot->size))
			return;

		slot->used=false;
		peer->recvNext++;
		peer->ackPending=true;
	}
}

static void HandleData(NetHost_t *host, uint32_t id, const uint8_t *p, const uint8_t *end)
{
	Peer_t *peer=&host->peers[id];

	if(end-p<8)
		return;

	HandleAcks(peer, Get32(p), Get32(p+4));
	p+=8;

	while(end-p>=3)
	{
		uint8_t channel=p[0];
		uint16_t size=Get16(p+1);
		p+=3;

		uint32_t seq=0;

		if(channel==NET_RELIABLE)
		{
			if(end-p<4)
				return;

			seq=Get32(p);
			p+=4;
		}

		if(size>NETHOST_MAX_MESSAGE||end-p<size)
			return;

		if(channel==NET_RELIABLE)
		{
			peer->ackPending=true;	// Re-ack duplicates too

			if(seq-peer->recvNext<NETHOST_WINDOW)
			{
				Slot_t *slot=&peer->recv[seq%NETHOST_WINDOW];
				slot->used=true;
				slot->size=size;
				memcpy(slot->data, p, size);
				DeliverReliable(host, id);
			}
		}
		else
			PushInbox(host, NETMSG_DATA, id, p, size);

		p+=size;
	}
}

static void HandlePacket(NetHost_t *host, NetAddress_t from, const uint8_t *data, uint32_t size)
{
	if(size<HEADER_SIZE||size>NETHOST_MAX_PACKET||Get32(data)!=PROTOCOL_ID)
		return;

	uint8_t type=data[4];
	uint32_t session=Get32(data+5);

	if(type==PACKET_CONNECT)
	{
		HandleConnect(host, from, session);
		return;
	}

	int32_t id=FindPeer(host, from);

	if(id<0||host->peers[id].session!=session)
		return;

	Peer_t *peer=&host->peers[id];
	peer->lastReceived=host->now;

	if(type==PACKET_DISCONNECT)
	{
		DropPeer(host, (uint32_t)id);
		return;
	}

	if(peer->state==PEER_CONNECTING)
	{
		// DATA also proves we were accepted, in case ACCEPT was lost or late
		if((type!=PACKET_ACCEPT&&type!=PACKET_DATA)||!PushInbox(host, NETMSG_CONNECT, (uint32_t)id, NULL, 0))
			return;

		peer->state=PEER_CONNECTED;
	}

	if(type==PACKET_DATA)
		HandleData(host, (uint32_t)id, data+HEADER_SIZE, data+size);
}

static void FlushPeer(NetHost_t *host, Peer_t *peer)
{
	uint8_t packet[NETHOST_MAX_PACKET];
	uint8_t *p=WriteHeader(packet, PACKET_DATA, peer->session);

	uint32_t ackBits=0;

	for(uint32_t i=0;i<NETHOST_WINDOW-1;i++)
	{
		uint32_t seq=peer->recvNext+1+i;

		if(peer->recv[seq%NETHOST_WINDOW].used)
			ackBits|=1u<<i;
	}

	p=Put32(p, peer->recvNext);
	p=Put32(p, ackBits);

	uint8_t *start=p;
	bool sentAny=false;

// Send the packet if the next message won't fit
#define RESERVE(bytes) \
	if((uint32_t)(p-packet)+(bytes)>NETHOST_MAX_PACKET) \
	{ \
		Transmit(host, peer->address, packet, (uint32_t)(p-packet)); \
		sentAny=true; \
		p=start; \
	}

	for(uint32_t seq=peer->sendBase;seq!=peer->sendNext&&seq-peer->sendBase<NETHOST_WINDOW;seq++)
	{
		Slot_t *slot=&peer->send[seq%NETHOST_QUEUE_SIZE];

		if(!slot->used||(slot->sentTime>=0.0&&host->now-slot->sentTime<NETHOST_RESEND))
			continue;

		RESERVE(7u+slot->size);
		p=Put8(p, NET_RELIABLE);
		p=Put16(p, slot->size);
		p=Put32(p, seq);
		memcpy(p, slot->data, slot->size);
		p+=slot->size;
		slot->sentTime=host->now;
	}

	for(uint32_t offset=0;offset<peer->unreliableUsed;)
	{
		uint16_t size=Get16(peer->unreliable+offset);
		offset+=2;

		RESERVE(3u+size);
		p=Put8(p, NET_UNRELIABLE);
		p=Put16(p, size);
		memcpy(p, peer->unreliable+offset, size);
		p+=size;
		offset+=size;
	}
#undef RESERVE

	peer->unreliableUsed=0;

	if(p!=start||(!sentAny&&(peer->ackPending||host->now-peer->lastSent>=NETHOST_KEEPALIVE)))
	{
		Transmit(host, peer->address, packet, (uint32_t)(p-packet));
		sentAny=true;
	}

	if(sentAny)
	{
		peer->lastSent=host->now;
		peer->ackPending=false;
	}
}

NetHost_t *NetHost_Create(void)
{
	NetHost_t *host=(NetHost_t *)Zone_Calloc(zone, sizeof(NetHost_t), 1);

	if(!host)
		return NULL;

	Network_Init();
	host->socket=Network_CreateSocket();
	host->rng=1;

	if(host->socket==-1)
	{
		Network_Destroy();
		Zone_Free(zone, host);
		return NULL;
	}

	return host;
}

void NetHost_Destroy(NetHost_t *host)
{
	if(!host)
		return;

	for(uint32_t i=0;i<NETHOST_MAX_PEERS;i++)
		NetHost_Disconnect(host, i);

	Network_SocketClose(host->socket);
	Network_Destroy();
	Zone_Free(zone, host);
}

bool NetHost_Listen(NetHost_t *host, uint16_t port)
{
	host->listening=Network_SocketBind(host->socket, 0, port);
	return host->listening;
}

bool NetHost_Connect(NetHost_t *host, NetAddress_t server)
{
	static uint32_t counter=0;

	if(host->listening||host->peers[0].state!=PEER_FREE)
		return false;

	uint32_t session=(uint32_t)time(NULL)^(uint32_t)clock()^(++counter*2654435761u);
	StartPeer(&host->peers[0], PEER_CONNECTING, server, session, -1.0);

	return true;
}

// Local disconnects don't generate a NETMSG_DISCONNECT
void NetHost_Disconnect(NetHost_t *host, uint32_t id)
{
	if(id>=NETHOST_MAX_PEERS||host->peers[id].state==PEER_FREE)
		return;

	Peer_t *peer=&host->peers[id];
	NetSim_t sim=host->sim;

	// Goodbye skips the simulator; sent a few times in case of real loss
	memset(&host->sim, 0, sizeof(host->sim));

	for(int i=0;i<3;i++)
		SendControl(host, peer->address, PACKET_DISCONNECT, peer->session);

	host->sim=sim;
	peer->state=PEER_FREE;
}

void NetHost_Receive(NetHost_t *host, double now)
{
	host->now=now;

	// Reclaim the inbox once it has been drained
	if(host->inboxHead==host->inboxCount)
		host->inboxHead=host->inboxCount=host->inboxUsed=0;

	ReleaseDelayed(host);

	for(uint32_t i=0;i<NETHOST_MAX_PEERS;i++)
	{
		if(host->peers[i].state==PEER_CONNECTED)
			DeliverReliable(host, i);
	}

	uint8_t packet[NETHOST_MAX_PACKET+1];
	NetAddress_t from;
	int32_t size;

	while((size=Network_SocketReceive(host->socket, packet, sizeof(packet), &from.host, &from.port))>=0)
		HandlePacket(host, from, packet, (uint32_t)size);

	for(uint32_t i=0;i<NETHOST_MAX_PEERS;i++)
	{
		Peer_t *peer=&host->peers[i];

		if(peer->state==PEER_CONNECTING)
		{
			if(peer->started<0.0)
				peer->started=peer->lastReceived=now;

			if(now-peer->started>=NETHOST_CONNECT_TIMEOUT)
				DropPeer(host, i);
		}
		else if(peer->state==PEER_CONNECTED&&now-peer->lastReceived>=NETHOST_TIMEOUT)
			DropPeer(host, i);
	}
}

bool NetHost_Poll(NetHost_t *host, NetMsg_t *msg)
{
	if(host->inboxHead==host->inboxCount)
		return false;

	const Inbox_t *in=&host->inbox[host->inboxHead++];
	*msg=(NetMsg_t){ in->type, in->peer, host->inboxData+in->offset, in->size };

	return true;
}

bool NetHost_Send(NetHost_t *host, uint32_t id, NetChannel_e channel, const void *data, uint32_t size)
{
	if(id>=NETHOST_MAX_PEERS||host->peers[id].state!=PEER_CONNECTED||size>NETHOST_MAX_MESSAGE)
		return false;

	Peer_t *peer=&host->peers[id];

	if(channel==NET_RELIABLE)
	{
		if(peer->sendNext-peer->sendBase>=NETHOST_QUEUE_SIZE)
			return false;

		Slot_t *slot=&peer->send[peer->sendNext++%NETHOST_QUEUE_SIZE];
		slot->used=true;
		slot->size=(uint16_t)size;
		slot->sentTime=-1.0;
		memcpy(slot->data, data, size);
	}
	else
	{
		if(peer->unreliableUsed+2+size>UNRELIABLE_SIZE)
			return false;

		uint8_t *p=Put16(peer->unreliable+peer->unreliableUsed, (uint16_t)size);
		memcpy(p, data, size);
		peer->unreliableUsed+=2+size;
	}

	return true;
}

void NetHost_Flush(NetHost_t *host, double now)
{
	host->now=now;

	for(uint32_t i=0;i<NETHOST_MAX_PEERS;i++)
	{
		Peer_t *peer=&host->peers[i];

		if(peer->state==PEER_CONNECTED)
			FlushPeer(host, peer);
		else if(peer->state==PEER_CONNECTING&&(peer->lastSent<0.0||now-peer->lastSent>=NETHOST_CONNECT_RETRY))
		{
			SendControl(host, peer->address, PACKET_CONNECT, peer->session);
			peer->lastSent=now;
		}
	}

	ReleaseDelayed(host);
}

void NetHost_SetSim(NetHost_t *host, NetSim_t sim)
{
	host->sim=sim;
	host->rng=sim.seed?sim.seed:1;
}

uint32_t NetHost_LargestPacket(const NetHost_t *host)
{
	return host->largestPacket;
}

NetState_e NetHost_GetState(const NetHost_t *host, uint32_t peer)
{
	if(peer>=NETHOST_MAX_PEERS)
		return NETSTATE_DISCONNECTED;

	switch(host->peers[peer].state)
	{
		case PEER_CONNECTING: return NETSTATE_CONNECTING;
		case PEER_CONNECTED:  return NETSTATE_CONNECTED;
		default:              return NETSTATE_DISCONNECTED;
	}
}
