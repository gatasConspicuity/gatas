#include <catch2/catch_session.hpp>
#include <catch2/catch_test_case_info.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <cstdio>

#include "../lib/mocks/poolexhaustion.hpp"

namespace
{
    bool poolCheckFailed = false;

    class PoolExhaustionListener : public Catch::EventListenerBase
    {
    public:
        using Catch::EventListenerBase::EventListenerBase;

        void testCasePartialStarting(const Catch::TestCaseInfo &, uint64_t) override
        {
            PoolExhaustionTest::observed.store(0, std::memory_order_relaxed);
            PoolExhaustionTest::expected = 0;
        }

        void testCasePartialEnded(const Catch::TestCaseStats &stats, uint64_t) override
        {
            const auto observed = PoolExhaustionTest::observed.load(std::memory_order_relaxed);
            const auto expected = PoolExhaustionTest::expected;
            if (observed != expected)
            {
                std::fprintf(stderr, "%s: expected %zu pool exhaustions, observed %zu\n",
                             stats.testInfo->name.c_str(), expected, observed);
                poolCheckFailed = true;
            }
        }
    };
}

CATCH_REGISTER_LISTENER(PoolExhaustionListener)

int main(int argc, char **argv)
{
    const int result = Catch::Session().run(argc, argv);
    return result == 0 && poolCheckFailed ? 1 : result;
}
