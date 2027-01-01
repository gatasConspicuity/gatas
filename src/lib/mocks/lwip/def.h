#pragma once

#include <arpa/inet.h>

using err_t = int;
constexpr err_t ERR_OK = 0;
constexpr err_t ERR_MEM = -1;
constexpr err_t ERR_INPROGRESS = -5;
constexpr err_t ERR_VAL = -6;

#define lwip_htonl htonl
#define lwip_ntohl ntohl
