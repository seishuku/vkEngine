#include "network.h"
#include "../system/system.h"

#ifdef WIN32
#include <winsock.h>
#else
#include <sys/socket.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <errno.h>
#endif

const uint32_t Network_ReceiveBufferSize=1024*1024;
const uint32_t Network_SendBufferSize=1024*1024;

bool Network_Init(void)
{
#ifdef WIN32
	WSADATA WSAData;

	// Initialize Winsock
	if(WSAStartup(MAKEWORD(2, 2), &WSAData)!=0)
	{
		DBGPRINTF(DEBUG_ERROR, "Network_Init(): WSAStartup failed: %d\n", WSAGetLastError());
		return false;
	}
#endif

	return true;
}

void Network_Destroy(void)
{
#ifdef WIN32
	WSACleanup();
#endif
}

Socket_t Network_CreateSocket(void)
{
	Socket_t sock=(Socket_t)socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

	if(sock==-1)
	{
		DBGPRINTF(DEBUG_ERROR, "Network_CreateSocket() failed.\n");
		return -1;
	}

	if(setsockopt(sock, SOL_SOCKET, SO_RCVBUF, (const char *)&Network_ReceiveBufferSize, sizeof(uint32_t))==-1)
		DBGPRINTF(DEBUG_ERROR, "Network_CreateSocket() SO_RCVBUF set option failed.\n");

	if(setsockopt(sock, SOL_SOCKET, SO_SNDBUF, (const char *)&Network_SendBufferSize, sizeof(uint32_t))==-1)
		DBGPRINTF(DEBUG_ERROR, "Network_CreateSocket() SO_SNDBUF set option failed.\n");

	// put socket in non-blocking mode
#ifdef WIN32
	u_long enabled=1;
	if(ioctlsocket(sock, FIONBIO, &enabled)==-1)
	{
		DBGPRINTF(DEBUG_ERROR, "Network_CreateSocket() FIONBIO enable failed.\n");
		Network_SocketClose(sock);
		return -1;
	}
#else
	int flags=fcntl(sock, F_GETFL, 0);
	if(flags==-1||fcntl(sock, F_SETFL, flags|O_NONBLOCK)==-1)
	{
		DBGPRINTF(DEBUG_ERROR, "Network_CreateSocket() O_NONBLOCK enable failed.\n");
		Network_SocketClose(sock);
		return -1;
	}
#endif

	return sock;
}

bool Network_SocketBind(Socket_t sock, uint32_t address, uint16_t port)
{
	struct sockaddr_in sockaddr_in;

	sockaddr_in.sin_family=AF_INET;
	sockaddr_in.sin_addr.s_addr=htonl(address);
	sockaddr_in.sin_port=htons(port);

	if(bind(sock, (struct sockaddr *)&sockaddr_in, sizeof(sockaddr_in))==-1)
	{
		DBGPRINTF(DEBUG_ERROR, "Network_SocketBind() failed.");
		return false;
	}

	return true;
}

static uint64_t Network_BytesSent=0;
static uint64_t Network_BytesReceived=0;

bool Network_SocketSend(Socket_t sock, uint8_t *packet, uint32_t packet_size, uint32_t address, uint16_t port)
{
	struct sockaddr_in server_address;

	server_address.sin_family=AF_INET;
	server_address.sin_addr.s_addr=htonl(address);
	server_address.sin_port=htons(port);

	if(sendto(sock, (const char *)packet, packet_size, 0, (struct sockaddr *)&server_address, sizeof(server_address))==-1)
	{
		DBGPRINTF(DEBUG_ERROR, "Network_SocketSend() failed.\n");
		return false;
	}

	Network_BytesSent+=packet_size;

	return true;
}

int32_t Network_SocketReceive(Socket_t sock, uint8_t *buffer, uint32_t buffer_size, uint32_t *address, uint16_t *port)
{
	struct sockaddr_in from;
#ifdef WIN32
	int from_size=sizeof(from);
	int32_t bytes_received=recvfrom(sock, (char *)buffer, buffer_size, 0, (struct sockaddr *)&from, &from_size);
#else
	socklen_t from_size=sizeof(from);
	int32_t bytes_received=recvfrom(sock, (char *)buffer, buffer_size, MSG_DONTWAIT, (struct sockaddr *)&from, &from_size);
#endif

	if(bytes_received<0)
		return -1;

	*address=ntohl(from.sin_addr.s_addr);
	*port=ntohs(from.sin_port);
	Network_BytesReceived+=(uint64_t)bytes_received;

	return bytes_received;
}

bool Network_SocketClose(Socket_t sock)
{
#ifdef WIN32
	if(closesocket(sock))
		return false;
#else
	if(close(sock))
		return false;
#endif

	return true;
}

float Network_AvgBytesSent=0.0f;
float Network_AvgBytesReceived=0.0f;

#define RATE_BUCKET		0.1		// Seconds per bucket
#define RATE_BUCKETS	20		// 2 second window

void Network_UpdateStats(double now)
{
	static uint64_t sent[RATE_BUCKETS], received[RATE_BUCKETS];
	static uint32_t index=0, filled=0;
	static double next=0.0;

	if(next==0.0)
		next=now+RATE_BUCKET;

	if(now<next)
		return;

	while(now>=next)
	{
		sent[index]=Network_BytesSent;
		received[index]=Network_BytesReceived;
		Network_BytesSent=0;
		Network_BytesReceived=0;

		index=(index+1)%RATE_BUCKETS;

		if(filled<RATE_BUCKETS)
			filled++;

		next+=RATE_BUCKET;
	}

	uint64_t totalSent=0, totalReceived=0;

	for(uint32_t i=0;i<filled;i++)
	{
		totalSent+=sent[i];
		totalReceived+=received[i];
	}

	const float seconds=(float)(filled*RATE_BUCKET);

	Network_AvgBytesSent=totalSent/seconds;
	Network_AvgBytesReceived=totalReceived/seconds;
}
