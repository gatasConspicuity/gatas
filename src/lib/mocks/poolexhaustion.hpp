#pragma once

#include <atomic>
#include <cstddef>

namespace PoolExhaustionTest
{
    inline std::atomic<std::size_t> observed{0};
    inline std::size_t expected = 0;

    inline void expect(std::size_t count)
    {
        expected += count;
    }
}
