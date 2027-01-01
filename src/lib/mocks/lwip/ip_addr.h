#pragma once

#include <cstdint>

struct ip_addr
{
    uint32_t addr = 0;
};

using ip_addr_t = ip_addr;

constexpr int IPADDR_TYPE_ANY = 0;

inline bool ip_addr_cmp(const ip_addr_t *left, const ip_addr_t *right)
{
    return left != nullptr && right != nullptr && left->addr == right->addr;
}
