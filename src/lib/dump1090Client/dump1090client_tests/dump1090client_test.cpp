#include <catch2/catch_test_macros.hpp>
#include <vector>

#include "../ace/dump1090client.hpp"
#include "mockconfig.h"
#include "poolexhaustion.hpp"

TEST_CASE("Dump1090 connects on Wi-Fi, retries TCP failure and clears partial lines on reconnect")
{
    MockTcp::reset();
    etl::message_bus<4> bus;
    struct Config : MockConfig
    {
        using MockConfig::MockConfig;

        const GATAS::Config::IpPort ipPortBypath(etl::string_view, etl::string_view) const override
        {
            return {0x010200C0u, 30002};
        }
    } config{bus};

    struct Receiver : etl::message_router<Receiver, GATAS::RadioRxManchesterMsg>
    {
        size_t frames = 0;
        void on_receive(const GATAS::RadioRxManchesterMsg &msg)
        {
            CHECK(GATAS::TrafficIngress::Dump1090 == msg.ingress);
            ++frames;
        }
        void on_receive_unknown(const etl::imessage &) {}
    } receiver;
    bus.subscribe(receiver);

    Dump1090Client client{bus, config};
    REQUIRE(GATAS::PostConstruct::OK == client.postConstruct());
    client.start();
    bus.receive(GATAS::Every5SecMsg{});
    REQUIRE(0 == MockTcp::allocated);

    const GATAS::WifiConnectionStateMsg online{GATAS::WifiMode::CLIENT};
    MockTcp::connectResult = ERR_MEM;
    bus.receive(online);
    REQUIRE(1 == MockTcp::allocated);
    REQUIRE_FALSE(MockTcp::pcbs[0].alive);

    MockTcp::connectResult = ERR_OK;
    bus.receive(GATAS::Every5SecMsg{});
    REQUIRE(2 == MockTcp::allocated);
    bus.receive(online);
    bus.receive(GATAS::Every5SecMsg{});
    REQUIRE(2 == MockTcp::allocated);

    const auto connected = [](tcp_pcb &pcb)
    {
        LwipRAIILock lock;
        REQUIRE(pcb.connected != nullptr);
        REQUIRE(ERR_OK == pcb.connected(pcb.arg, &pcb, ERR_OK));
    };
    const auto receive = [](tcp_pcb &pcb, etl::span<uint8_t> bytes)
    {
        LwipRAIILock lock;
        pbuf packet{nullptr, bytes.data(), static_cast<uint16_t>(bytes.size())};
        REQUIRE(ERR_OK == pcb.recv(pcb.arg, &pcb, &packet, ERR_OK));
    };
    auto &first = MockTcp::pcbs[1];
    connected(first);
    uint8_t prefix[] = "*8D407A05581786";
    uint8_t suffix[] = "7D1CE5ECBE8FDD;\r\n";
    receive(first, {prefix, sizeof(prefix) - 1});
    CHECK(0 == receiver.frames);

    MockTcp::disconnect(first);
    bus.receive(GATAS::Every5SecMsg{});
    REQUIRE(3 == MockTcp::allocated);
    auto &second = MockTcp::pcbs[2];
    connected(second);
    receive(second, {suffix, sizeof(suffix) - 1});
    CHECK(0 == receiver.frames);
    receive(second, {prefix, sizeof(prefix) - 1});
    receive(second, {suffix, sizeof(suffix) - 1});
    CHECK(1 == receiver.frames);

    bus.receive(GATAS::WifiConnectionStateMsg{GATAS::WifiMode::NC});
    CHECK_FALSE(second.alive);
    bus.receive(GATAS::Every5SecMsg{});
    CHECK(3 == MockTcp::allocated);
    bus.receive(online);
    CHECK(4 == MockTcp::allocated);
    bus.receive(GATAS::WifiConnectionStateMsg{GATAS::WifiMode::NC});
    CHECK_FALSE(MockTcp::pcbs[3].alive);
}

TEST_CASE("Dump1090 Monitor counts frames dropped when the pool is full")
{
    etl::message_bus<4> bus;
    MockConfig config{bus};
    Dump1090Client client{bus, config};
    auto &pool = BaseModule::getGlobalPool();
    std::vector<void *> blocks;
    PoolExhaustionTest::expect(1);
    while (auto *block = pool.alloc(GATAS::MAX_MODE_S_MESSAGE_LENGTH))
    {
        blocks.push_back(block);
    }
    uint8_t valid[] = "*8D407A055817867D1CE5ECBE8FDD;";
    uint8_t malformed[] = "*8D407A055817867D1CE5ECBE8FDG;";
    PoolExhaustionTest::expect(1);
    client.processNewSentence(valid);
    client.processNewSentence(malformed);
    for (auto *block : blocks)
    {
        pool.release(block);
    }
    client.processNewSentence(valid);

    etl::string<128> output;
    etl::string_stream stream(output);
    client.getData(stream, "");
    CHECK(output.find("\"poolDrops:err\":1") != output.npos);
    CHECK(output.find("\"totalReceived:k\":1") != output.npos);
}
