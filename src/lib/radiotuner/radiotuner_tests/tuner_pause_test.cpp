#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include "ace/messages.hpp"
#include "mockconfig.h"
#define private public
#include "radiotunerrx_v2.hpp"
#include "radiotunertx_v2.hpp"
#undef private

namespace
{
    struct StopWorker {};
    uint32_t notifications[2];
    size_t notificationCount;
    size_t notificationIndex;
    TickType_t resumedDelay;
    BaseType_t deliverNotifications(uint32_t *value)
    {
        if (notificationIndex == notificationCount)
        {
            resumedDelay = mockTaskNotifyWaitTicks;
            throw StopWorker{};
        }
        *value = notifications[notificationIndex++];
        return pdPASS;
    }
    struct ResetMocks
    {
        ~ResetMocks()
        {
            mockEventWaitMask = UINT32_MAX;
            mockTaskNotifyWaitHook = nullptr;
        }
    };
}

TEST_CASE("Replacing a TX mode with a disabled or invalid mode clears the TX schedule", "[config]")
{
    ResetMocks reset;
    CoreUtils::init();
    etl::message_bus<4> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    ownship.init(CoreUtils::sharedSpinLock());
    RadioTunerTx transmitter(bus, config, ownship);
    transmitter.currentZone = CountryRegulations::Zone::ZONE1;
    GATAS::ProtocolConfig protocol{GATAS::ConspicuityProtocol::FLARM, GATAS::ProtocolMode::TX};
    etl::span<GATAS::ProtocolConfig> protocols(&protocol, 1);
    const char *mode = GENERATE(Catch::Generators::as<const char *>(), nullptr, "", "OFF", "RT", "T", "RX_T");
    transmitter.assignProtocols(protocols);
    REQUIRE_FALSE(transmitter.protocolTxEvents.empty());
    protocol.mode = GATAS::stringToProtocolMode(mode);
    REQUIRE(protocol.mode == GATAS::ProtocolMode::OFF);
    REQUIRE_FALSE(protocol.isRx());
    REQUIRE_FALSE(protocol.isTx());
    transmitter.assignProtocols(protocols);
    REQUIRE(transmitter.protocolTxEvents.empty());
}

TEST_CASE("Timed out tuner pauses release delayed workers", "[pause]")
{
    const bool rx = GENERATE(true, false);
    const bool coalesced = GENERATE(true, false);
    CAPTURE(rx, coalesced);
    ResetMocks reset;
    CoreUtils::init();
    etl::message_bus<4> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    ownship.init(CoreUtils::sharedSpinLock());
    RadioTunerRx receiver(bus, config, ownship);
    RadioTunerTx transmitter(bus, config, ownship);
    mockEventWaitMask = 0; // Inject a pause acknowledgement timeout.
    xTaskNotifyCalled = false;
    if (rx)
    {
        REQUIRE_FALSE(receiver.blockTasks());
        REQUIRE(xTaskNotifyCalled);
        REQUIRE(xTaskNotifyulValue == RadioTunerRx::UNBLOCK);
    }
    else
    {
        GATAS::ProtocolConfig protocol{GATAS::ConspicuityProtocol::OGN, GATAS::ProtocolMode::RX_TX};
        transmitter.assignProtocols(etl::span<GATAS::ProtocolConfig>(&protocol, 1));
        REQUIRE(xTaskNotifyCalled);
        REQUIRE(xTaskNotifyulValue == RadioTunerRx::UNBLOCK);
        REQUIRE(transmitter.protocolTxEvents.empty());
        REQUIRE(transmitter.configuredProtocols.empty());
    }
    const uint32_t block = RadioTunerRx::BLOCK;
    const uint32_t unblock = xTaskNotifyulValue;
    notifications[0] = coalesced ? block | unblock : block;
    notifications[1] = unblock;
    notificationCount = coalesced ? 1 : 2;
    notificationIndex = 0;
    mockTaskNotifyWaitHook = deliverNotifications;
    if (rx)
    {
        REQUIRE_THROWS_AS(RadioTunerRx::radioTuneTask(&receiver), StopWorker);
        REQUIRE(resumedDelay == TASK_DELAY_MS(1000));
    }
    else
    {
        REQUIRE_THROWS_AS(transmitter.radioTuneTask(), StopWorker);
        REQUIRE(resumedDelay == TASK_DELAY_MS(2000));
    }
}

TEST_CASE("RX configuration changes require a successful pause", "[pause][config]")
{
    const bool pauseSucceeds = GENERATE(false, true);
    ResetMocks reset;
    CoreUtils::init();
    etl::message_bus<4> bus;
    MockConfig original(bus);
    class ChangedConfig : public MockConfig
    {
    public:
        using MockConfig::MockConfig;
        const GATAS::Config::GaTasConfiguration gaTasConfig() const override
        {
            auto config = MockConfig::gaTasConfig();
            config.protocols.clear();
            config.protocols.push_back({GATAS::ConspicuityProtocol::FANET, GATAS::ProtocolMode::RX_TX});
            return config;
        }
    } changed(bus);
    GATAS::OwnshipState ownship;
    ownship.init(CoreUtils::sharedSpinLock());
    RadioTunerRx receiver(bus, original, ownship);
    const auto ogn = GATAS::radioProtocolIndex(GATAS::ConspicuityProtocol::OGN);
    receiver.slotReceive[ogn] = 7;
    mockEventWaitMask = pauseSucceeds ? UINT32_MAX : 0;
    receiver.on_receive(GATAS::ConfigUpdatedMsg{changed, Configuration::NAME});
    REQUIRE(receiver.configuredProtocols.size() == 1);
    REQUIRE(receiver.configuredProtocols.front().protocol ==
            (pauseSucceeds ? GATAS::ConspicuityProtocol::FANET : GATAS::ConspicuityProtocol::OGN));
    REQUIRE(receiver.slotReceive[ogn] == (pauseSucceeds ? 0 : 7));
    REQUIRE(xTaskNotifyulValue == RadioTunerRx::UNBLOCK);
}

TEST_CASE("TX retry preserves earlier deadlines and honors each HDR window", "[timing]")
{
    ResetMocks reset;
    CoreUtils::init();
    time_us_Value = 0;
    CoreUtils::setPPS(0);
    etl::message_bus<4> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    ownship.init(CoreUtils::sharedSpinLock());
    RadioTunerTx transmitter(bus, config, ownship);
    const auto slots = CountryRegulations::getProtocolTxTimings(
        CountryRegulations::Zone::ZONE1, GATAS::ConspicuityProtocol::ADSL_O_BAND_HDR);
    REQUIRE(slots.size() == 2);

    const auto index = GENERATE(0, 1);
    const auto insideWindow = GENERATE(false, true);
    const uint32_t milliseconds = insideWindow ? (index == 0 ? 500 : 250) : (index == 0 ? 250 : 500);
    time_us_Value = milliseconds * 1000;
    const uint32_t now = CoreUtils::timeUs32();
    transmitter.protocolTxEvents.push_back({&slots[index], now});
    transmitter.protocolTxEvents.push_back({&slots[1 - index], now + 20'000});
    notifications[0] = 0;
    notificationCount = 1;
    notificationIndex = 0;
    mockTaskNotifyWaitHook = deliverNotifications;

    REQUIRE_THROWS_AS(transmitter.radioTuneTask(), StopWorker);
    CHECK(resumedDelay == TASK_DELAY_MS(20));
    CHECK(transmitter.protocolTxEvents[1].atTime == now + 20'000);
    if (insideWindow)
    {
        CHECK(transmitter.protocolTxEvents[0].atTime != now + 50'000);
    }
    else
    {
        CHECK(transmitter.protocolTxEvents[0].atTime == now + 50'000);
    }
}
