#pragma once

#include <cstdint>

#include "def.h"

struct pbuf
{
    pbuf *next = nullptr;
    void *payload = nullptr;
    uint16_t len = 0;
    uint16_t tot_len = 0;
    uint8_t bytes[256]{};
};

constexpr int PBUF_TRANSPORT = 0;
constexpr int PBUF_POOL = 0;

pbuf *pbuf_alloc(int, uint16_t, int);
uint8_t pbuf_free(pbuf *);
err_t pbuf_take(pbuf *, const void *, uint16_t);
uint16_t pbuf_copy_partial(const pbuf *, void *, uint16_t, uint16_t);
