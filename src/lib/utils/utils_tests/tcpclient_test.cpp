#include <catch2/catch_test_macros.hpp>

#include "ace/tcpclient.hpp"

TEST_CASE("TCP startup, reconnect and cleanup keep raw API sequences locked", "[tcp][locking]")
{
    MockTcp::reset();
    TcpClient client{{0x01020304, 2000}, {}, {}};
    REQUIRE(client.start());
    auto &pcb = MockTcp::pcbs[0];
    {
        LwipRAIILock lock;
        REQUIRE(pcb.connected(pcb.arg, &pcb, ERR_OK) == ERR_OK);
    }
    REQUIRE(client.isConnected());
    const uint8_t data[] = {1, 2, 3};
    REQUIRE(client.write(data, true));
    REQUIRE(MockTcp::writes == 1);
    client.stop();
    REQUIRE(client.isDisconnected());
    REQUIRE_FALSE(client.flush());
    client.autoConnect(true);
    REQUIRE_FALSE(client.write(data));
    REQUIRE(MockTcp::allocated == 2);
    client.stop();
    REQUIRE(mockLwipLockDepth == 0);
}

TEST_CASE("Disconnect while entering a write or close never uses the old PCB", "[tcp][locking]")
{
    MockTcp::reset();
    TcpClient client{&MockTcp::pcbs[0], {}};
    mockBeforeLwipLock = [] { MockTcp::disconnect(MockTcp::pcbs[0]); };
    const uint8_t data[] = {1};
    SECTION("write")
    {
        REQUIRE_FALSE(client.write(data));
        REQUIRE(MockTcp::writes == 0);
    }
    SECTION("close")
    {
        client.stop();
    }
    SECTION("flush")
    {
        REQUIRE_FALSE(client.flush());
        REQUIRE(MockTcp::outputs == 0);
    }
    REQUIRE(client.isDisconnected());
    REQUIRE(mockLwipLockDepth == 0);
}

TEST_CASE("TCP startup failures and repeated listener starts release resources", "[tcp][locking]")
{
    MockTcp::reset();
    SECTION("client allocation failure")
    {
        MockTcp::failAllocation = true;
        TcpClient client{{1, 2000}, {}, {}};
        REQUIRE_FALSE(client.start());
        REQUIRE(client.isDisconnected());
    }
    SECTION("connect failure")
    {
        MockTcp::connectResult = ERR_MEM;
        TcpClient client{{1, 2000}, {}, {}};
        REQUIRE_FALSE(client.start());
        REQUIRE_FALSE(MockTcp::pcbs[0].alive);
        REQUIRE(client.isDisconnected());
    }
    SECTION("listener bind failure")
    {
        MockTcp::bindResult = ERR_MEM;
        TcpListener listener{2000, {}};
        REQUIRE_FALSE(listener.start());
        REQUIRE_FALSE(MockTcp::pcbs[0].alive);
    }
    SECTION("listener start is idempotent")
    {
        TcpListener listener{2000, {}};
        REQUIRE(listener.start());
        REQUIRE(listener.start());
        REQUIRE(MockTcp::allocated == 1);
        listener.stop();
        listener.stop();
        REQUIRE_FALSE(MockTcp::pcbs[0].alive);
    }
    REQUIRE(mockLwipLockDepth == 0);
}
