
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cstring>
#include "ace/messagerouter.hpp"
#include "ace/messages.hpp"
#include <iostream>
#include <fstream>
#include <filesystem>
#include <vector>
#include "pico/rand.h"

#define private public

const uint8_t DEFAULT_GATAS_CONFIG[] = R"=(
[General]
signature=250801
[config]
)=";

#include "inmemorystore.hpp"
#include "config.hpp"
#include "idle/ace/idle.hpp"
#include "gatasconnect/ace/gatasconnect.hpp"

extern uint8_t bootId;

// Ordinary API tests require an available mutex; individual tests can force
// contention explicitly. Restore the shared stub after every test/section.
struct SemaphoreMockScope
{
    uint32_t previous = xSemaphoreTakeValue;
    SemaphoreMockScope() { xSemaphoreTakeValue = pdTRUE; }
    ~SemaphoreMockScope() { xSemaphoreTakeValue = previous; }
};

class TestIdle : public Idle
{
public:
    using Idle::Idle;
protected:
    void performSystemAction(GATAS::DeviceAction) override {}
};

class FaultStore : public InMemoryStore
{
public:
    enum class Failure { None, Zero, Short, Corrupt };
    Failure failure = Failure::None;
    size_t writes = 0;
    uint8_t *backing;
    FaultStore(size_t capacity, uint8_t *data) : InMemoryStore(capacity, data), backing(data) {}
    size_t write(const uint8_t *data, size_t size) override
    {
        ++writes;
        if (failure == Failure::Zero) { return 0; }
        if (failure == Failure::Short) { return InMemoryStore::write(data, size - 1); }
        const auto written = InMemoryStore::write(data, size);
        if (failure == Failure::Corrupt && written > 0) { backing[0] ^= 1; }
        return written;
    }
};

class SystemActionReceiver : public etl::message_router<SystemActionReceiver, GATAS::SystemActionMsg>
{
public:
    int resets = 0;
    GATAS::DeviceAction lastReset = GATAS::DeviceAction::Status;
    etl::imessage_bus *queueDuringDispatch = nullptr;
    void on_receive(const GATAS::SystemActionMsg &msg)
    {
        ++resets;
        lastReset = msg.action;
        if (queueDuringDispatch != nullptr)
        {
            auto *target = queueDuringDispatch;
            queueDuringDispatch = nullptr;
            target->receive(GATAS::DeviceActionRequestMsg{GATAS::DeviceAction::UsbBoot});
        }
    }
    void on_receive_unknown(const etl::imessage &) {}
};

TEST_CASE_METHOD(SemaphoreMockScope, "Configuration forwards web reset requests to Idle", "[device-actions]")
{
    uint8_t ram[4096] = {}, flash[4096] = {}, binary[4096] = {};
    InMemoryStore ramStore(4096, ram), binaryStore(4096, binary);
    FaultStore flashStore(4096, flash);
    GATAS::ThreadSafeBus<8> localBus;
    SystemActionReceiver systemActions;
    localBus.subscribe(systemActions);
    Config config(localBus, ramStore, flashStore, binaryStore, DEFAULT_GATAS_CONFIG);
    config.postConstruct();
    REQUIRE_FALSE(config.isDirty());
    config.start();
    TestIdle idle(localBus, -1);
    idle.postConstruct();
    localBus.subscribe(idle);
    REQUIRE(config.setData(R"ini([config]
aircraftId=TEST
)ini", "/api/Config/config.ini"));
    REQUIRE(config.isDirty());

    SECTION("Web restart requests Idle without writing flash")
    {
        REQUIRE(config.setData("{}", "/api/Config/Restart.json"));
        REQUIRE(systemActions.resets == 1);
        REQUIRE(systemActions.lastReset == GATAS::DeviceAction::Restart);
        REQUIRE(flashStore.writes == 0);
        REQUIRE(config.strValueByPath("", "config", "aircraftId") == "TEST");
    }
    SECTION("Web USB boot requests Idle without writing flash")
    {
        REQUIRE(config.setData("{}", "/api/Config/UsbBoot.json"));
        REQUIRE(systemActions.resets == 1);
        REQUIRE(systemActions.lastReset == GATAS::DeviceAction::UsbBoot);
        REQUIRE(flashStore.writes == 0);
    }
}

class ConfigurationReceiver : public etl::message_router<ConfigurationReceiver, GATAS::GatasConnectTx>
{
public:
    size_t configurationCount = 0;
    uint8_t bootId = 0;
    bool dirty = false;

    void on_receive(const GATAS::GatasConnectTx &msg)
    {
        REQUIRE(msg.output.usesBluetooth());
        REQUIRE(msg.length > 0);
        REQUIRE(msg.cobsMessage.get()[msg.length - 1] == 0);
        for (size_t index = 0; index + 1 < msg.length; ++index)
        {
            REQUIRE(msg.cobsMessage.get()[index] != 0);
        }
        uint8_t raw[256] = {};
        const auto size = decodeCOBS(msg.cobsMessage.get(), msg.length, raw, sizeof(raw));
        REQUIRE(size >= BinaryMessages::serializeAircraftConfigurationSizeV2().items(0));
        REQUIRE(raw[0] == BinaryMessages::DataType::AIRCRAFT_CONFIGURATIONS_V2);
        REQUIRE(raw[13] == GATAS::VERSION_MAJOR);
        REQUIRE(raw[14] == GATAS::VERSION_MINOR);
        REQUIRE(raw[15] == GATAS::VERSION_BUGFIX);
        dirty = (raw[1] & BinaryMessages::AIRCRAFT_CONFIGURATION_DIRTY_FLAG) != 0;
        bootId = raw[16];
        ++configurationCount;
    }
    void on_receive_unknown(const etl::imessage &) {}
};

TEST_CASE_METHOD(SemaphoreMockScope, "Configuration broadcasts include current device state", "[device-state]")
{
    struct BootIdScope
    {
        uint8_t previous = bootId;
        ~BootIdScope() { bootId = previous; }
    } bootIdScope;

    uint8_t ram[4096] = {}, flash[4096] = {}, binary[4096] = {};
    InMemoryStore ramStore(sizeof(ram), ram), binaryStore(sizeof(binary), binary);
    FaultStore flashStore(sizeof(flash), flash);
    GATAS::ThreadSafeBus<8> localBus;
    Config config(localBus, ramStore, flashStore, binaryStore, DEFAULT_GATAS_CONFIG);
    config.postConstruct();
    config.start();
    GATAS::OwnshipState ownshipState;
    GatasConnect connect(localBus, config, ownshipState);
    localBus.subscribe(connect);
    ConfigurationReceiver receiver;
    localBus.subscribe(receiver);
    bootId = 7;
    // The timer stub returns null, but boot ID initialization still runs.
    connect.postConstruct();

    connect.sendAircraftConfiguration();
    REQUIRE(receiver.configurationCount == 1);
    REQUIRE(receiver.bootId == 0x08);
    REQUIRE_FALSE(receiver.dirty);

    REQUIRE(config.setData(R"ini([Other]
value=1
)ini", "/api/Config/Other.ini"));
    connect.sendAircraftConfiguration();
    REQUIRE(receiver.dirty);
    REQUIRE(receiver.bootId == 0x08);

    REQUIRE(config.setData("{}", "/api/Config/SaveBr.json"));
    connect.sendAircraftConfiguration();
    REQUIRE(receiver.configurationCount == 3);
    REQUIRE_FALSE(receiver.dirty);
    REQUIRE(receiver.bootId == 0x08);

    SECTION("The retained boot ID advances on restart")
    {
        connect.postConstruct();
        connect.sendAircraftConfiguration();
        REQUIRE(receiver.bootId == 9);
    }
    SECTION("The eight-bit boot ID wraps through zero")
    {
        bootId = 255;
        connect.postConstruct();
        connect.sendAircraftConfiguration();
        REQUIRE(receiver.bootId == 0);
    }
    SECTION("A failed save is broadcast as unsaved")
    {
        REQUIRE(config.setData(R"ini([Other]
value=2
)ini", "/api/Config/Other.ini"));
        flashStore.failure = FaultStore::Failure::Corrupt;
        REQUIRE_FALSE(config.setData("{}", "/api/Config/SaveBr.json"));
        connect.sendAircraftConfiguration();
        REQUIRE(receiver.dirty);
        REQUIRE(receiver.bootId == 8);
    }
}

