#include <catch2/catch_test_macros.hpp>
#include <vector>

#include "../ace/dump1090client.hpp"
#include "adsbdecoder.hpp"
#include "mockconfig.h"

TEST_CASE("Dump1090 Monitor counts frames dropped when the pool is full")
{
    etl::message_bus<4> bus;
    MockConfig config{bus};
    Dump1090Client client{bus, config};
    auto &pool = BaseModule::getGlobalPool();
    std::vector<void *> blocks;
    while (auto *block = pool.alloc(GATAS::MAX_MODE_S_MESSAGE_LENGTH))
    {
        blocks.push_back(block);
    }
    uint8_t valid[] = "*8D407A055817867D1CE5ECBE8FDD;";
    uint8_t malformed[] = "*8D407A055817867D1CE5ECBE8FDG;";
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

namespace
{
    class TrafficReceiver : public etl::message_router<TrafficReceiver, GATAS::IngressAircraftPositionMsg,
                                                        GATAS::RadioRxManchesterMsg>
    {
    public:
        size_t frames = 0;
        etl::optional<GATAS::AircraftPositionInfo> position;
        int16_t rssiDbm = 0;

        void on_receive(const GATAS::RadioRxManchesterMsg &)
        {
            ++frames;
        }

        void on_receive(const GATAS::IngressAircraftPositionMsg &msg)
        {
            position = msg.position;
            rssiDbm = msg.rssidBm;
        }

        void on_receive_unknown(const etl::imessage &) {}
    };

    class DefaultConfig : public MockConfig
    {
    public:
        using MockConfig::MockConfig;

        int32_t valueByPath(int32_t fallback, etl::string_view, etl::string_view) const override
        {
            return fallback;
        }
    };
}

TEST_CASE("Dump1090 lines reach the ADS-B decoder through the message bus")
{
    etl::message_bus<4> bus;
    DefaultConfig config{bus};
    GATAS::OwnshipState state;
    GATAS::OwnshipPositionInfo ownship{};
    ownship.lat = 52.1f;
    ownship.lon = 4.8f;
    ownship.ellipseHeight = 1'097;
    state.location.store(ownship);

    Dump1090Client client{bus, config};
    ADSBDecoder decoder{bus, config, state};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(GATAS::PostConstruct::OK == client.postConstruct());
    REQUIRE(GATAS::PostConstruct::OK == decoder.postConstruct());
    decoder.start();
    bus.receive(GATAS::AdapativeRadiusMsg{1'000'000});
    TrafficReceiver receiver;
    bus.subscribe(receiver);

    uint8_t badMarker[] = "*8D407A055817867D1CE5ECBE8FDD!";
    uint8_t badHex[] = "*8D407A055817867D1CE5ECBE8FDG;";
    client.processNewSentence(badMarker);
    client.processNewSentence(badHex);
    REQUIRE(0 == receiver.frames);

    uint8_t odd[] = "*8D407A055817867D1CE5ECBE8FDD;";
    uint8_t even[] = "*8D407A0558178312D6EEFAca54eb;";
    uint8_t velocity[] = "*8D407A059908E102980C93715499;";
    client.processNewSentence(odd);
    client.processNewSentence(even);
    client.processNewSentence(velocity);

    REQUIRE(3 == receiver.frames);
    REQUIRE(receiver.position);
    CHECK(0x407A05u == receiver.position->address);
    CHECK(1'097 == receiver.position->pressureAlt);
    CHECK(GATAS::TrafficIngress::Dump1090 == receiver.position->ingress);
    CHECK(INT16_MIN == receiver.rssiDbm);
    bus.unsubscribe(receiver);
}
