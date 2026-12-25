#include "../bitutils.hpp"


std::size_t Count1s(const uint8_t *Byte, std::size_t Bytes)
{
    std::size_t Count=0;
    for( ; Bytes>0; Bytes--)
    {
        Count += __builtin_popcount(*Byte++);
    }
    return Count;
}

