#pragma once

#include <cstdint>

#include "ip_addr.h"
#include "pbuf.h"

struct udp_pcb {};
using udp_recv_fn = void (*)(void *, udp_pcb *, pbuf *, const ip_addr_t *, uint16_t);

udp_pcb *udp_new_ip_type(int);
void udp_recv(udp_pcb *, udp_recv_fn, void *);
void udp_remove(udp_pcb *);
err_t udp_sendto(udp_pcb *, pbuf *, const ip_addr_t *, uint16_t);
