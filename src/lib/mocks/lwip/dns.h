#pragma once

#include "def.h"
#include "ip_addr.h"

using dns_found_callback = void (*)(const char *, const ip_addr_t *, void *);
err_t dns_gethostbyname(const char *, ip_addr_t *, dns_found_callback, void *);
