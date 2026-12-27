#ifndef __NETWORK_H__
#define __NETWORK_H__

#include <stdint.h>
#include <stdbool.h>

typedef int Socket_t;

#define NETWORK_ADDRESS(a, b, c, d) (((uint32_t)(a)<<24)|((uint32_t)(b)<<16)|((uint32_t)(c)<<8)|(uint32_t)(d))

bool Network_Init(void);
void Network_Destroy(void);
Socket_t Network_CreateSocket(void);
bool Network_SocketBind(Socket_t sock, uint32_t address, uint16_t port);
bool Network_SocketSend(Socket_t sock, uint8_t *packet, uint32_t packet_size, uint32_t address, uint16_t port);
int32_t Network_SocketReceive(Socket_t sock, uint8_t *buffer, uint32_t buffer_size, uint32_t *address, uint16_t *port);
bool Network_SocketClose(Socket_t sock);

extern float Network_AvgBytesSent;
extern float Network_AvgBytesReceived;
void Network_UpdateStats(double now);

#endif
