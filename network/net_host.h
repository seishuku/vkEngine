#ifndef __NET_HOST_H__
#define __NET_HOST_H__

#include <stdint.h>
#include <stdbool.h>

#define NETHOST_MAX_PEERS		16
#define NETHOST_MAX_PACKET		1200
#define NETHOST_MAX_MESSAGE		1024
#define NETHOST_QUEUE_SIZE		256		// Unacked reliable messages per peer
#define NETHOST_WINDOW			32		// Reliable messages in flight per peer
#define NETHOST_RESEND			0.1
#define NETHOST_CONNECT_RETRY	0.25
#define NETHOST_CONNECT_TIMEOUT	5.0
#define NETHOST_TIMEOUT			10.0
#define NETHOST_KEEPALIVE		0.1

typedef struct NetHost_s NetHost_t;

typedef struct
{
	uint32_t host;
	uint16_t port;
} NetAddress_t;

// Reliable: arrives once, in order.
// Unreliable: may be lost, duplicated or reordered.
typedef enum { NET_UNRELIABLE, NET_RELIABLE } NetChannel_e;

typedef enum { NETMSG_NONE, NETMSG_CONNECT, NETMSG_DISCONNECT, NETMSG_DATA } NetMsgType_e;

typedef enum { NETSTATE_DISCONNECTED, NETSTATE_CONNECTING, NETSTATE_CONNECTED } NetState_e;

typedef struct
{
	NetMsgType_e type;
	uint32_t peer;
	const uint8_t *data;	// Valid until the next NetHost_Receive
	uint32_t size;
} NetMsg_t;

// Fault injection on outgoing packets, for testing
typedef struct
{
	float loss, duplicate;	// Probability 0..1
	double delay, jitter;	// Seconds
	uint32_t seed;
} NetSim_t;

NetHost_t *NetHost_Create(void);
void NetHost_Destroy(NetHost_t *host);		// Also tells peers goodbye

bool NetHost_Listen(NetHost_t *host, uint16_t port);
bool NetHost_Connect(NetHost_t *host, NetAddress_t server);	// Server is peer 0
void NetHost_Disconnect(NetHost_t *host, uint32_t peer);
NetState_e NetHost_GetState(const NetHost_t *host, uint32_t peer); // Client: peer 0

void NetHost_Receive(NetHost_t *host, double now);
bool NetHost_Poll(NetHost_t *host, NetMsg_t *msg);
bool NetHost_Send(NetHost_t *host, uint32_t peer, NetChannel_e channel, const void *data, uint32_t size);
void NetHost_Flush(NetHost_t *host, double now);

void NetHost_SetSim(NetHost_t *host, NetSim_t sim);
uint32_t NetHost_LargestPacket(const NetHost_t *host);

#endif
