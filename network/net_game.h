#ifndef __NET_GAME_H__
#define __NET_GAME_H__

// Game messages shared by client and server.
// First byte must not be 0xA0 or 0xA1 (used by replication).
#include <stdint.h>
#include "net_replication.h"

#define NETGAME_YOUR_ID			0x01	// Server to client, reliable
#define NETGAME_PLAYER_STATE	0x02	// Client to server, unreliable
#define NETGAME_IMPULSE			0x03	// Server to client, reliable
#define NETGAME_FIRE			0x04	// Client to server, reliable
#define NETGAME_SEED			0x05	// Server to client, reliable
#define NETGAME_STATE_RATE		(1.0/60.0)

typedef struct
{
	uint32_t type, seed;
} NetGameSeed_t;

typedef struct
{
	uint32_t type, entityID;
} NetGameYourID_t;

typedef struct
{
	uint32_t type, sequence;
	uint32_t impulses;	// How many impulse messages the client has applied
	NetRepState_t state;
} NetGamePlayerState_t;

typedef struct
{
	uint32_t type;
	float velocity[3], angularVelocity[3];	// Changes to add, not new values
} NetGameImpulse_t;

typedef struct
{
	uint32_t type;
	float position[3], velocity[3];
} NetGameFire_t;

#endif
