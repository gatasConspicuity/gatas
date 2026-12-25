#include <catch2/catch_test_macros.hpp>

#include "ace/tcpclient.hpp"
#include "../ace/airconnect.hpp"
#include "ace/messagerouter.hpp"
#include "mockconfig.h"

TEST_CASE("AirConnect accepts never wait for a producer and reject full lists", "[airconnect][locking]")
{
    MockTcp::reset();
    GATAS::ThreadSafeBus<8> bus;
    MockConfig config{bus};
    AirConnect airConnect{bus, config};
    BaseModule &module = airConnect;
    REQUIRE(module.postConstruct() == GATAS::PostConstruct::OK);
    module.start();
    bus.receive(GATAS::WifiConnectionStateMsg{GATAS::WifiMode::AP});
    auto &listener = MockTcp::pcbs[0];
    tcp_pcb incoming;

    xSemaphoreTakeValue = pdFALSE;
    xSemaphoreTakeWait = 1000;
    {
        LwipRAIILock lock;
        REQUIRE(listener.accept(listener.arg, &incoming, ERR_OK) == ERR_MEM);
    }
    REQUIRE(xSemaphoreTakeWait == 0);
    REQUIRE(incoming.arg == nullptr);

    xSemaphoreTakeValue = pdTRUE;
    for (size_t i = 1; i <= GATAS_MAXIMUM_TCP_CLIENTS; ++i)
    {
        LwipRAIILock lock;
        REQUIRE(listener.accept(listener.arg, &MockTcp::pcbs[i], ERR_OK) == ERR_OK);
    }
    {
        LwipRAIILock lock;
        REQUIRE(listener.accept(listener.arg, &incoming, ERR_OK) == ERR_MEM);
    }
    REQUIRE(incoming.arg == nullptr);

    // Failed mutex acquisition must not append NMEA or traverse the list.
    xSemaphoreTakeValue = pdFALSE;
    const GATAS::NMEAString sentence{"$GPGGA,123456789012345678901234567890123456789012345678901234567890"};
    for (unsigned i = 0; i < 8; ++i)
    {
        bus.receive(GATAS::DataPortMsg{sentence});
    }
    xSemaphoreTakeValue = pdTRUE;
    bus.receive(GATAS::DataPortMsg{sentence});
    REQUIRE(MockTcp::writes == 0);

    for (size_t i = 1; i <= GATAS_MAXIMUM_TCP_CLIENTS; ++i)
    {
        MockTcp::disconnect(MockTcp::pcbs[i]);
    }
    bus.receive(GATAS::Every5SecMsg{});
    {
        LwipRAIILock lock;
        REQUIRE(listener.accept(listener.arg, &incoming, ERR_OK) == ERR_OK);
    }
    MockTcp::disconnect(incoming);
    bus.receive(GATAS::Every5SecMsg{});
    xSemaphoreTakeValue = pdFALSE;
}
