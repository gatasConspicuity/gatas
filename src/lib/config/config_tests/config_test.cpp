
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
#include "../../idle/ace/idle.hpp"
#include "../../gatasconnect/ace/gatasconnect.hpp"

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

GATAS::ThreadSafeBus<50> bus;

// Match firmware startup: the configuration object exists before the shared
// spinlock is claimed, and is initialized only afterwards.
struct StartupConfigFixture
{
    uint8_t ram[4096] = {}, flash[4096] = {}, binary[4096] = {};
    InMemoryStore ramStore{4096, ram}, flashStore{4096, flash}, binaryStore{4096, binary};
    GATAS::ThreadSafeBus<8> localBus;
    Config config{localBus, ramStore, flashStore, binaryStore, DEFAULT_GATAS_CONFIG};

    StartupConfigFixture() { CoreUtils::init(); }
};

static StartupConfigFixture startupConfig;

TEST_CASE_METHOD(SemaphoreMockScope, "Configuration initializes after the shared spinlock", "[device-actions]")
{
    REQUIRE(startupConfig.config.postConstruct() == GATAS::PostConstruct::OK);
    startupConfig.config.start();
    startupConfig.localBus.receive(GATAS::DeviceActionRequestMsg{GATAS::DeviceAction::Restart});
    REQUIRE(startupConfig.config.pendingDeviceAction.load() == GATAS::DeviceAction::Restart);
}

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

TEST_CASE_METHOD(SemaphoreMockScope, "Section edits, full INI and Flash notify live config subscribers")
{
    struct Receiver : etl::message_router<Receiver, GATAS::ConfigUpdatedMsg>
    {
        int updates = 0;
        bool txEnabled = false;
        bool hasRecipient = false;
        void on_receive(const GATAS::ConfigUpdatedMsg &msg)
        {
            ++updates;
            if (msg.appliesTo("Lr2021_1"))
            {
                txEnabled = msg.config.valueByPath(false, "Lr2021_1", "txEnabled");
            }
            if (msg.appliesTo("GDLoverUDP"))
            {
                hasRecipient = msg.config.ipPortBypath("GDLoverUDP", "ips/0").ip != UINT32_MAX;
            }
        }
        void on_receive_unknown(const etl::imessage &) {}
    } receiver;

    uint8_t ram[4096] = {}, flash[4096] = {}, binary[4096] = {};
    InMemoryStore ramStore(4096, ram), flashStore(4096, flash), binaryStore(4096, binary);
    GATAS::ThreadSafeBus<8> bus;
    Config config(bus, ramStore, flashStore, binaryStore, DEFAULT_GATAS_CONFIG);
    config.postConstruct();
    bus.subscribe(receiver);
    REQUIRE(config.setData("[Lr2021_1]\ntxEnabled=true\n", "/api/Config/Lr2021_1.ini"));
    REQUIRE(receiver.txEnabled);
    REQUIRE(config.setData("[GDLoverUDP]\nips.0.ip=192.0.2.1\nips.0.port=4000\n", "/api/Config/GDLoverUDP.ini"));
    REQUIRE(receiver.hasRecipient);
    REQUIRE(config.setData("[General]\nsignature=250801\n[Lr2021_1]\ntxEnabled=false\n", "/api/Config.ini"));
    REQUIRE_FALSE(receiver.txEnabled);
    REQUIRE_FALSE(receiver.hasRecipient);
    receiver.txEnabled = true;
    receiver.hasRecipient = true;
    REQUIRE(config.setData("{}", "/api/Config/SaveBr.json"));
    REQUIRE_FALSE(receiver.txEnabled);
    REQUIRE_FALSE(receiver.hasRecipient);
    REQUIRE(receiver.updates == 4);
}

TEST_CASE_METHOD(SemaphoreMockScope, "Configuration saves and web system actions", "[device-actions]")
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

    SECTION("SaveBr verifies readback and avoids unchanged flash writes")
    {
        REQUIRE(config.setData("{}", "/api/Config/SaveBr.json"));
        REQUIRE_FALSE(config.isDirty());
        REQUIRE(config.persistentMatchesVolatile());
        REQUIRE(flashStore.writes == 1);
        REQUIRE(config.setData("{}", "/api/Config/SaveBr.json"));
        REQUIRE(flashStore.writes == 1);
    }
    SECTION("Zero short and corrupt writes cannot claim success")
    {
        // Each fault starts with empty flash. A short write may leave bytes
        // matching the next attempt, which would correctly skip that write.
        SECTION("Zero write") { flashStore.failure = FaultStore::Failure::Zero; }
        SECTION("Short write") { flashStore.failure = FaultStore::Failure::Short; }
        SECTION("Corrupt write") { flashStore.failure = FaultStore::Failure::Corrupt; }
        REQUIRE_FALSE(config.setData("{}", "/api/Config/SaveBr.json"));
        REQUIRE(config.isDirty());
        REQUIRE(config.strValueByPath("", "config", "aircraftId") == "TEST");
        REQUIRE(config.statistics.persistentStoreSize == 0);

        // A subsequent successful retry must save the complete document.
        flashStore.failure = FaultStore::Failure::None;
        REQUIRE(config.setData("{}", "/api/Config/SaveBr.json"));
        REQUIRE_FALSE(config.isDirty());
        REQUIRE(config.persistentMatchesVolatile());
    }
    SECTION("A busy mutex rejects mutations and saves")
    {
        xSemaphoreTakeValue = pdFALSE;
        REQUIRE_FALSE(config.setData(R"ini([config]
aircraftId=LOST
)ini", "/api/Config/config.ini"));
        REQUIRE_FALSE(config.setData("{}", "/api/Config/SaveBr.json"));
        REQUIRE(config.strValueByPath("", "config", "aircraftId") == "TEST");
        REQUIRE(config.isDirty());
        REQUIRE(flashStore.writes == 0);
    }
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

TEST_CASE("InMemoryStore capacity", "[single-file]")
{
    uint8_t data[4] = {};
    InMemoryStore store{sizeof(data), data};
    const uint8_t exactFit[] = {1, 2, 3, 4};

    REQUIRE(store.capacity() == sizeof(data));
    REQUIRE(store.writtenSize() == 0);
    REQUIRE(store.write(exactFit, sizeof(exactFit)) == sizeof(exactFit));
    REQUIRE(store.writtenSize() == sizeof(data));
    REQUIRE(store.write(5) == 0);

    store.rewind();
    REQUIRE(store.writtenSize() == 0);
    REQUIRE(store.write(exactFit, sizeof(exactFit) + 1) == 0);
    REQUIRE(store.writtenSize() == 0);
}

TEST_CASE_METHOD(SemaphoreMockScope, "Too-small flash cannot damage the complete RAM configuration", "[device-actions]")
{
    uint8_t ram[4096] = {}, flash[16] = {}, binary[4096] = {};
    InMemoryStore ramStore(sizeof(ram), ram), binaryStore(sizeof(binary), binary);
    FaultStore flashStore(sizeof(flash), flash);
    GATAS::ThreadSafeBus<8> localBus;
    Config config(localBus, ramStore, flashStore, binaryStore, DEFAULT_GATAS_CONFIG);
    config.postConstruct();
    REQUIRE(config.setData(R"ini([config]
aircraftId=KEEP-THIS
)ini", "/api/Config/config.ini"));
    const auto before = std::vector<uint8_t>(ram, ram + ramStore.writtenSize());
    REQUIRE_FALSE(config.setData("{}", "/api/Config/SaveBr.json"));
    REQUIRE(flashStore.writes == 0);
    REQUIRE(std::memcmp(before.data(), ram, before.size()) == 0);
    REQUIRE(config.strValueByPath("", "config", "aircraftId") == "KEEP-THIS");
}

TEST_CASE_METHOD(SemaphoreMockScope, "Fully Configured", "[single-file]")
{
    uint8_t vstore[4096] = {};
    uint8_t pstore[4096] = {};
    uint8_t btore[4096] = {};

    InMemoryStore volatileStore{4096, vstore};
    InMemoryStore binaryStore{4096, btore};
    InMemoryStore permanentStore{4096, pstore};
    // std::filesystem::path currentDir = std::filesystem::current_path();
    // std::cout << "Current execution directory: " << currentDir << std::endl;

    std::ifstream inputFile("./test.ini"); // Open the file
    REQUIRE(inputFile.is_open());

    inputFile.seekg(0, std::ios::end);
    std::streampos fileSize = inputFile.tellg();
    std::vector<char> buffer(fileSize);

    // Determine the size of the file
    inputFile.seekg(0, std::ios::beg);
    inputFile.read(buffer.data(), fileSize);
    inputFile.close();
    REQUIRE(inputFile.gcount() == fileSize);

    permanentStore.write((uint8_t *)buffer.data(), fileSize);
    permanentStore.write(0);
    Config config(bus, volatileStore, permanentStore, binaryStore, DEFAULT_GATAS_CONFIG);
    config.postConstruct();



    SECTION("AircraftHwConfig")
    {
        auto hwConfig = config.gaTasConfig();
        REQUIRE(static_cast<uint32_t>(12345678) == static_cast<uint32_t>(hwConfig.conspicuity.icaoAddress));
        REQUIRE(GATAS::AddressType::OGN == hwConfig.conspicuity.addressType);
        REQUIRE(GATAS::AircraftCategory::SMALL == hwConfig.conspicuity.category);
        REQUIRE_FALSE(hwConfig.privacy);
        REQUIRE(4 == hwConfig.protocols.size());
        REQUIRE(GATAS::ConspicuityProtocol::OGN == hwConfig.protocols[0].protocol);
        REQUIRE(GATAS::ProtocolMode::RX_TX == hwConfig.protocols[0].mode);
        REQUIRE(GATAS::ConspicuityProtocol::ADSL_M_BAND == hwConfig.protocols[1].protocol);
        REQUIRE(GATAS::ProtocolMode::RX_TX == hwConfig.protocols[1].mode);
        REQUIRE(GATAS::ConspicuityProtocol::ADSL_O_BAND_HDR == hwConfig.protocols[2].protocol);
        REQUIRE(GATAS::ProtocolMode::RX_TX == hwConfig.protocols[2].mode);
        REQUIRE(GATAS::ConspicuityProtocol::FLARM == hwConfig.protocols[3].protocol);
        REQUIRE(GATAS::ProtocolMode::RX_TX == hwConfig.protocols[3].mode);
    }

    SECTION("Aircraft privacy follows the saved setting")
    {
        REQUIRE(config.setData(
            R"ini([aircraft.XX-XXX]
callSign=XX-XXX
address=12345678
addressType=OGN
category=Small
privacy=true
)ini", "/api/Config/aircraft.XX-XXX.ini"));
        REQUIRE(config.gaTasConfig().privacy);

        REQUIRE(config.setData(
            R"ini([aircraft.XX-XXX]
callSign=XX-XXX
address=12345678
addressType=OGN
category=Small
privacy=false
)ini", "/api/Config/aircraft.XX-XXX.ini"));
        REQUIRE_FALSE(config.gaTasConfig().privacy);
    }

    SECTION("Disabled and unrecognized protocol modes never enter the active list")
    {
        REQUIRE(config.setData(
            R"ini([aircraft.XX-XXX]
address=12345678
protocols.0.OGN.mode=OFF
protocols.1.FLARM.mode=
protocols.2.ADSL.mode=RX_T
protocols.3.ADSB.mode=OFF
protocols.4.ADSB.mode=invalid
protocols.5.FANET.mode=TX
)ini", "/api/Config/aircraft.XX-XXX.ini"));
        const auto protocols = config.gaTasConfig().protocols;
        REQUIRE(protocols.size() == 1);
        REQUIRE(protocols.front().protocol == GATAS::ConspicuityProtocol::FANET);
        REQUIRE(protocols.front().isTx());
        REQUIRE_FALSE(protocols.front().isRx());
    }

    SECTION("ADSB occupies an RX-only protocol slot")
    {
        REQUIRE(config.setData(
            R"ini([aircraft.XX-XXX]
callSign=XX-XXX
address=12345678
addressType=OGN
category=Small
protocols.0.OGN.mode=RX_TX
protocols.1.ADSL.mode=RX_TX
protocols.2.FLARM.mode=RX_TX
protocols.3.FANET.mode=RX_TX
protocols.4.ADSB.mode=RX_TX
)ini", "/api/Config/aircraft.XX-XXX.ini"));
        const auto configured = config.gaTasConfig();
        REQUIRE(configured.protocols.size() == 6);
        REQUIRE(configured.protocols.back().protocol == GATAS::ConspicuityProtocol::ADSB);
        REQUIRE(configured.protocols.back().mode == GATAS::ProtocolMode::RX);
    }

    SECTION("Aircraft protocol settings include RX-only ADS-B and skip MLAT")
    {
        REQUIRE(config.setData(
            R"ini([aircraft.XX-XXX]
callSign=XX-XXX
address=12345678
addressType=OGN
category=Small
protocols.0.ADSB.mode=TX
protocols.1.ADSB.mode=RX
protocols.2.MLAT.mode=RX_TX
protocols.3.ADSL.mode=RX_TX
protocols.4.OGN.mode=RX
)ini", "/api/Config/aircraft.XX-XXX.ini"));

        const auto protocols = config.gaTasConfig().protocols;
        REQUIRE(protocols.size() == 4);
        REQUIRE(protocols[0].protocol == GATAS::ConspicuityProtocol::ADSB);
        REQUIRE(protocols[0].mode == GATAS::ProtocolMode::RX);
        REQUIRE(protocols[1].protocol == GATAS::ConspicuityProtocol::ADSL_M_BAND);
        REQUIRE(protocols[2].protocol == GATAS::ConspicuityProtocol::ADSL_O_BAND_HDR);
        REQUIRE(protocols[3].protocol == GATAS::ConspicuityProtocol::OGN);
        REQUIRE(protocols[3].mode == GATAS::ProtocolMode::RX);
    }

    SECTION("Module and port lists trim spaces and tabs and skip empty fields")
    {
        REQUIRE(config.setData("[Modules]\nmodules=[, Ogn1 , ,\tFlarm\t,,]\n", "/api/Config/Modules.ini"));
        REQUIRE(config.isModuleEnabled("Ogn1"));
        REQUIRE(config.isModuleEnabled("Flarm"));
        REQUIRE_FALSE(config.isModuleEnabled("Flarm2"));
        REQUIRE_FALSE(config.isModuleEnabled(""));

        REQUIRE(config.setData("[GDLoverUDP]\ndefaultPorts=[, 4000 , ,\t4001\t,,]\n", "/api/Config/GDLoverUDP.ini"));
        REQUIRE(config.valueByPath(-1, "GDLoverUDP", "defaultPorts/0") == 4000);
        REQUIRE(config.valueByPath(-1, "GDLoverUDP/defaultPorts/1", "") == 4001);
        REQUIRE(config.valueByPath(-1, "GDLoverUDP", "defaultPorts/2") == -1);
    }

    SECTION("INI lists require brackets and preserve existing settings on rejection")
    {
        REQUIRE(config.setData("[Modules]\nmodules=[Ogn1]\n", "/api/Config/Modules.ini"));
        REQUIRE_FALSE(config.setData("[Modules]\nmodules=Ogn1,Flarm\n", "/api/Config/Modules.ini"));
        REQUIRE_FALSE(config.setData("[Modules]\nmodules=\"[Flarm]\"\n", "/api/Config/Modules.ini"));
        REQUIRE_FALSE(config.setData("[General]\nsignature=250801\n[Modules]\nmodules=[Flarm\n", "/api/Config.ini"));
        REQUIRE(config.isModuleEnabled("Ogn1"));
        REQUIRE(config.setData("[Modules]\nmodules=[]\n", "/api/Config/Modules.ini"));
        REQUIRE_FALSE(config.isModuleEnabled("Ogn1"));
        REQUIRE_FALSE(config.setData("[GDLoverUDP]\ndefaultPorts=4000\n", "/api/Config/GDLoverUDP.ini"));
        REQUIRE(config.setData("[GDLoverUDP]\ndefaultPorts=[]\nips=[]\n", "/api/Config/GDLoverUDP.ini"));
        REQUIRE(config.valueByPath(-1, "GDLoverUDP", "defaultPorts/0") == -1);
        REQUIRE_FALSE(config.setData("[Radio]\ncapabilities=[[Gfsk868]]\n", "/api/Config/Radio.ini"));
    }

    SECTION("Arrays")
    {
        REQUIRE(4000 == config.valueByPath(1, "GDLoverUDP/defaultPorts/0", ""));
        REQUIRE(4001 == config.valueByPath(1, "GDLoverUDP/defaultPorts/1", ""));

        REQUIRE(4000 == config.valueByPath(1, "GDLoverUDP", "defaultPorts/0"));
        REQUIRE(4001 == config.valueByPath(1, "GDLoverUDP", "defaultPorts/1"));

        auto value = config.strValueByPath("-", "GDLoverUDP/ips/0", "ip");
        etl::string<24> expect = "192.168.178.192";
        REQUIRE(expect == value);
    }

    SECTION("hardware configuration getters")
    {
        REQUIRE(config.hasSection("PICO_2RADIO/Lr2021_0"));
        REQUIRE_FALSE(config.hasSection("PICO_2RADIO/NoPort"));
        REQUIRE(20 == config.hardwarePin("Lr2021_0", "cs"));
        REQUIRE(21 == config.hardwarePin("Lr2021_0", "busy"));
        REQUIRE(1 == config.hardwareSpiDevice("Lr2021_0"));
        REQUIRE(18 == config.hardwarePin("UbloxM8N", "pps"));
        REQUIRE(26 == config.hardwarePin("Bmp580", "sda"));
        REQUIRE(UINT8_MAX == config.hardwareSpiDevice("Bmp280"));
        REQUIRE(1 == config.hardwareValue(-1, "AceSpi_0", "spiNum"));
        REQUIRE(26 == config.hardwareValue(-1, "port5", "ledPin"));
        REQUIRE(UINT8_MAX == config.hardwarePin("NoPort", "sda"));
        REQUIRE(0 == config.hardwareSpiDevice("Lr2021_2"));
        REQUIRE(UINT8_MAX == config.hardwareSpiDevice("Lr2021_3"));
        REQUIRE(19 == config.hardwarePin("L76B", "pps"));
        REQUIRE(UINT8_MAX == config.hardwarePin("GpsDisabled", "pps"));
    }

    SECTION("value by path")
    {
        config.setValueBypath("/Bluetooth/localName", "bas");
        REQUIRE("bas" == config.strValueByPath("default", "Bluetooth", "localName"));
        config.setValueBypath("/Bluetooth/localName", "bar");
        REQUIRE("bar" == config.strValueByPath("default", "Bluetooth", "localName"));

        config.setValueBypath("/ADSBDecoder/filterAbove", 12);
        REQUIRE(12 == config.valueByPath(0, "ADSBDecoder", "filterAbove"));
        config.setValueBypath("/ADSBDecoder/filterAbove", 15);
        REQUIRE(15 == config.valueByPath(0, "ADSBDecoder", "filterAbove"));
        REQUIRE(config.floatValueByPath(0.0f, "ADSBDecoder", "filterAbove") == 15.0f);

        config.setValueBypath("/test/position", "53.123456");
        REQUIRE(config.floatValueByPath(0.0f, "test", "position") == 53.123456f);
        config.setValueBypath("/test/position", "position");
        REQUIRE(config.floatValueByPath(12.5f, "test", "position") == 12.5f);
        REQUIRE(config.floatValueByPath(7.5f, "test", "missing") == 7.5f);
    }

    SECTION("Config status includes gatasId and debug mode")
    {
        etl::string<256> output;
        etl::string_stream stream(output);

        config.getData(stream, "/api/Config/status.ini");

        const GATAS::IniDocument status(output);
        REQUIRE(status.invalidLine() == 0);
        const auto fields = status.section("status");
        REQUIRE(fields.get<uint32_t>("gatasId").has_value());
        REQUIRE(fields.get<bool>("debug").has_value());
#if GATAS_DEBUG == 1
        REQUIRE(fields.get<bool>("debug").value());
#else
        REQUIRE_FALSE(fields.get<bool>("debug").value());
#endif
    }

    SECTION("Persistent comparison survives store rewind")
    {
        REQUIRE(config.setData("{}", "/api/Config/SaveBr.json") == true);
        REQUIRE(config.persistentMatchesVolatile());

        // A restart resets both stores' runtime write positions, but their
        // backing bytes remain present.
        volatileStore.rewind();
        permanentStore.rewind();
        Config restartedConfig(bus, volatileStore, permanentStore, binaryStore, DEFAULT_GATAS_CONFIG);
        REQUIRE(restartedConfig.postConstruct() == GATAS::PostConstruct::OK);

        REQUIRE(volatileStore.writtenSize() > 0);
        REQUIRE(permanentStore.writtenSize() == 0);
        REQUIRE(restartedConfig.persistentMatchesVolatile());

        pstore[0] ^= 0x01;
        REQUIRE_FALSE(restartedConfig.persistentMatchesVolatile());
    }

    SECTION("BLE aircraft selection survives a warm restart without saving flash")
    {
        REQUIRE(config.setData(R"ini([aircraft.YY-YYY]
callSign=YY-YYY
address=10994642
addressType=FLARM
category=Small
)ini", "/api/Config/aircraft.YY-YYY.ini"));
        config.on_receive(GATAS::SelectAircraftRequestMsg{10994642});
        REQUIRE(config.gaTasConfig().conspicuity.icaoAddress == 10994642);
        REQUIRE_FALSE(config.persistentMatchesVolatile());
        Config restarted(bus, volatileStore, permanentStore, binaryStore, DEFAULT_GATAS_CONFIG);
        REQUIRE(restarted.postConstruct() == GATAS::PostConstruct::OK);
        REQUIRE(restarted.gaTasConfig().conspicuity.icaoAddress == 10994642);
    }

    SECTION("Verified save survives loss of the retained RAM image")
    {
        config.setValueBypath("/Bluetooth/localName", "SAVED-COLD");
        REQUIRE(config.setData("{}", "/api/Config/SaveBr.json"));
        memset(vstore, 0, sizeof(vstore));
        Config coldBoot(bus, volatileStore, permanentStore, binaryStore, DEFAULT_GATAS_CONFIG);
        REQUIRE(coldBoot.postConstruct() == GATAS::PostConstruct::OK);
        REQUIRE(coldBoot.strValueByPath("", "Bluetooth", "localName") == "SAVED-COLD");
        REQUIRE(coldBoot.persistentMatchesVolatile());
    }

    SECTION("Erase stored configuration")
    {
        REQUIRE(config.setData("[testValue]\nvalue=123\n", "/api/Config/testValue.ini"));
        REQUIRE(config.setData("{}", "/api/Config/SaveBr.json"));
        REQUIRE(config.setData("[testValue]\nvalue=456\n", "/api/Config/testValue.ini"));

#if GATAS_DEBUG == 1
        REQUIRE(config.setData("{}", "/api/Config/EraseBr.json"));
        REQUIRE(std::all_of(std::begin(pstore), std::end(pstore), [](uint8_t byte) { return byte == 0xFF; }));
        REQUIRE(std::all_of(std::begin(vstore), std::end(vstore), [](uint8_t byte) { return byte == 0xFF; }));
        REQUIRE(volatileStore.writtenSize() == 0);

        Config restartedConfig(bus, volatileStore, permanentStore, binaryStore, DEFAULT_GATAS_CONFIG);
        REQUIRE(restartedConfig.postConstruct() == GATAS::PostConstruct::OK);
        REQUIRE(restartedConfig.valueByPath(0, "signature", "") == GATAS_FLASH_SIGNATURE);
        REQUIRE(restartedConfig.valueByPath(0, "testValue", "value") == 0);
#else
        REQUIRE_FALSE(config.setData("{}", "/api/Config/EraseBr.json"));
        REQUIRE(config.valueByPath(0, "testValue", "value") == 456);
        REQUIRE(pstore[0] == '[');
        REQUIRE(vstore[0] == '[');
#endif
    }

    SECTION("Invalid INI does not partially overwrite an aircraft")
    {
        REQUIRE(config.valueByPath(0, "aircraft/XX-XXX", "address") == 12345678);
        REQUIRE(config.strValueByPath("", "aircraft/XX-XXX", "category") == "Small");

        const etl::string_view partialAircraft =
            "[aircraft.XX-XXX]\ncallSign=XX-XXX\naddress=109\ncategory";
        REQUIRE(config.setData(partialAircraft, "/api/Config/aircraft.XX-XXX.ini") == false);

        REQUIRE(config.valueByPath(0, "aircraft/XX-XXX", "address") == 12345678);
        REQUIRE(config.strValueByPath("", "aircraft/XX-XXX", "addressType") == "OGN");
        REQUIRE(config.strValueByPath("", "aircraft/XX-XXX", "category") == "Small");
    }

    SECTION("A complete aircraft update is applied atomically")
    {
        const etl::string_view aircraft =
            R"ini([aircraft.XX-XXX]
callSign=XX-XXX
address=10994641
addressType=FLARM
category=Surface Vehicle
privacy=0
noTrack=0
protocols.0.OGN.mode=RX_TX
protocols.1.FLARM.mode=TX
protocols.2.ADSL.mode=RX_TX
protocols.3.FANET.mode=RX_TX
)ini";
        REQUIRE(config.setData(aircraft, "/api/Config/aircraft.XX-XXX.ini") == true);

        REQUIRE(config.valueByPath(0, "aircraft/XX-XXX", "address") == 10994641);
        REQUIRE(config.strValueByPath("", "aircraft/XX-XXX", "addressType") == "FLARM");
        REQUIRE(config.strValueByPath("", "aircraft/XX-XXX", "category") == "Surface Vehicle");
    }

    SECTION("A new aircraft can be created atomically")
    {
        REQUIRE(config.setData(
                    "[aircraft.BROKEN]\naddress",
                    "/api/Config/aircraft.BROKEN.ini") == false);
        REQUIRE(config.strValueByPath("missing", "aircraft/BROKEN", "callSign") == "missing");

        const etl::string_view aircraft =
            R"ini([aircraft.TEST-1]
callSign=TEST-1
address=1193046
addressType=OGN
category=Small
privacy=0
noTrack=0
protocols.0.OGN.mode=RX
)ini";
        REQUIRE(config.setData(aircraft, "/api/Config/aircraft.TEST-1.ini") == true);

        REQUIRE(config.valueByPath(0, "aircraft/TEST-1", "address") == 1193046);
        REQUIRE(config.strValueByPath("", "aircraft/TEST-1", "callSign") == "TEST-1");
        REQUIRE(config.strValueByPath("", "aircraft/TEST-1", "addressType") == "OGN");
        REQUIRE(config.strValueByPath("", "aircraft/TEST-1", "category") == "Small");
    }

    SECTION("Whole-file upload validates before replacing the retained image")
    {
        std::string text = "[General]\nsignature=250801\n[config]\naircraftId=XX-XXX\n#";
        text.resize(sizeof(vstore) - 1, 'x');
        REQUIRE(config.setData(text.c_str(), "/api/Config.ini"));
        REQUIRE(volatileStore.writtenSize() == sizeof(vstore));
        REQUIRE(std::memcmp(vstore, text.data(), text.size()) == 0);
        REQUIRE_FALSE(config.setData((text + "x").c_str(), "/api/Config.ini"));
        REQUIRE_FALSE(config.setData("[General]\nsignature=250802\n", "/api/Config.ini"));
        REQUIRE_FALSE(config.setData("[config]\na=x\n[a]\nx=y\n", "/api/Config/config.ini"));
        REQUIRE(std::memcmp(vstore, text.data(), text.size()) == 0);
        REQUIRE(config.setData("[config]\naircraftId=TEST\n", "/api/Config/config.ini"));
        REQUIRE(config.strValueByPath("", "config", "aircraftId") == "TEST");
    }
}

TEST_CASE("Config GATAS::PostConstruct", "[single-file]")
{
    uint8_t vstore[4096] = {};
    uint8_t pstore[4096] = {};
    uint8_t btore[4096] = {};

    InMemoryStore volatileStore{4096, vstore};
    InMemoryStore binaryStore{4096, btore};
    InMemoryStore permanentStore{4096, pstore};

    const uint8_t WRONG[] = R"({"signature":250801,"config":{"aircraftId":"LEGACY"}})";
    permanentStore.write(WRONG, sizeof(WRONG));

    SECTION("Default if stores are wrong")
    {
        get_rand_64_SET(1234);
        Config testCfg{bus, volatileStore, permanentStore, binaryStore, DEFAULT_GATAS_CONFIG};
        REQUIRE(testCfg.postConstruct() == GATAS::PostConstruct::OK);
        REQUIRE(250801 == testCfg.valueByPath(1, "signature", ""));
        REQUIRE(testCfg.strValueByPath("missing", "config", "aircraftId") == "missing");
        REQUIRE(std::memcmp(pstore, WRONG, sizeof(WRONG)) == 0);
        REQUIRE(testCfg.internalStore()->magic == GATAS::BinaryStore::MAGIC);
        REQUIRE(testCfg.internalStore()->gatasId == 1234);
    }

    SECTION("Init internalstore just once")
    {
        get_rand_64_SET(1234);
        Config testCfg{bus, volatileStore, permanentStore, binaryStore, DEFAULT_GATAS_CONFIG};
        testCfg.postConstruct();
        REQUIRE(testCfg.internalStore()->gatasId == 1234);

        get_rand_64_SET(12345);
        testCfg.postConstruct();
        REQUIRE(testCfg.internalStore()->gatasId == 1234);
    }
}

TEST_CASE("Compact device actions reuse configuration save and Idle reset routes", "[compact-device-actions]")
{
    struct SemaphoreMockScope
    {
        uint32_t previous = xSemaphoreTakeValue;
        SemaphoreMockScope() { xSemaphoreTakeValue = pdTRUE; }
        ~SemaphoreMockScope() { xSemaphoreTakeValue = previous; }
    } semaphoreMock;
    uint8_t ram[4096] = {}, flash[4096] = {}, binary[4096] = {};
    InMemoryStore ramStore(sizeof(ram), ram), binaryStore(sizeof(binary), binary);
    FaultStore flashStore(sizeof(flash), flash);
    GATAS::ThreadSafeBus<8> localBus;
    SystemActionReceiver systemActions;
    localBus.subscribe(systemActions);
    Config config(localBus, ramStore, flashStore, binaryStore, DEFAULT_GATAS_CONFIG);
    REQUIRE(config.postConstruct() == GATAS::PostConstruct::OK);
    config.start();
    REQUIRE(config.setData(R"ini([Other]
value=1
)ini", "/api/Config/Other.ini"));
    REQUIRE(config.isDirty());

    SECTION("Save clears dirty state and writes the current configuration")
    {
        localBus.receive(GATAS::DeviceActionRequestMsg{GATAS::DeviceAction::Save});
        REQUIRE(config.isDirty());
        REQUIRE(flashStore.writes == 0);
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE_FALSE(config.isDirty());
        REQUIRE(flashStore.writes == 1);
        REQUIRE(config.persistentMatchesVolatile());
        REQUIRE(systemActions.resets == 0);
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(flashStore.writes == 1);
    }
    SECTION("Save remains pending while the configuration mutex is busy")
    {
        localBus.receive(GATAS::DeviceActionRequestMsg{GATAS::DeviceAction::Save});
        xSemaphoreTakeValue = pdFALSE;
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(config.isDirty());
        REQUIRE(flashStore.writes == 0);
        xSemaphoreTakeValue = pdTRUE;
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE_FALSE(config.isDirty());
        REQUIRE(flashStore.writes == 1);
    }
    SECTION("Failed deferred saves keep the configuration dirty")
    {
        flashStore.failure = FaultStore::Failure::Zero;
        localBus.receive(GATAS::DeviceActionRequestMsg{GATAS::DeviceAction::Save});
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(config.isDirty());
        REQUIRE_FALSE(config.persistentMatchesVolatile());
        REQUIRE(flashStore.writes == 1);
    }
    SECTION("Web SaveBr shares the same save behavior")
    {
        REQUIRE(config.setData("{}", "/api/Config/SaveBr.json"));
        REQUIRE_FALSE(config.isDirty());
        REQUIRE(flashStore.writes == 1);
        REQUIRE(config.persistentMatchesVolatile());
        REQUIRE(systemActions.resets == 0);
    }
    SECTION("Restart preserves unsaved configuration without writing flash")
    {
        localBus.receive(GATAS::DeviceActionRequestMsg{GATAS::DeviceAction::Restart});
        REQUIRE(systemActions.resets == 0);
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(systemActions.resets == 1);
        REQUIRE(systemActions.lastReset == GATAS::DeviceAction::Restart);
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(systemActions.resets == 1);
        REQUIRE(config.isDirty());
        REQUIRE(flashStore.writes == 0);
    }
    SECTION("USB boot forwards the action without implicitly saving")
    {
        localBus.receive(GATAS::DeviceActionRequestMsg{GATAS::DeviceAction::UsbBoot});
        REQUIRE(systemActions.resets == 0);
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(systemActions.resets == 1);
        REQUIRE(systemActions.lastReset == GATAS::DeviceAction::UsbBoot);
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(systemActions.resets == 1);
        REQUIRE(flashStore.writes == 0);
    }
}

TEST_CASE("Pending device actions keep only the latest request", "[compact-device-actions]")
{
    struct SemaphoreMockScope
    {
        uint32_t previous = xSemaphoreTakeValue;
        SemaphoreMockScope() { xSemaphoreTakeValue = pdTRUE; }
        ~SemaphoreMockScope() { xSemaphoreTakeValue = previous; }
    } semaphoreMock;
    uint8_t ram[4096] = {}, flash[4096] = {}, binary[4096] = {};
    InMemoryStore ramStore(sizeof(ram), ram), binaryStore(sizeof(binary), binary);
    FaultStore flashStore(sizeof(flash), flash);
    GATAS::ThreadSafeBus<8> localBus;
    SystemActionReceiver receiver;
    localBus.subscribe(receiver);
    Config config(localBus, ramStore, flashStore, binaryStore, DEFAULT_GATAS_CONFIG);
    REQUIRE(config.postConstruct() == GATAS::PostConstruct::OK);
    config.start();
    localBus.receive(GATAS::IdleMsg{});
    REQUIRE(receiver.resets == 0);
    REQUIRE(flashStore.writes == 0);
    SECTION("A different action arriving during dispatch remains pending")
    {
        receiver.queueDuringDispatch = &localBus;
        localBus.receive(GATAS::DeviceActionRequestMsg{GATAS::DeviceAction::Restart});
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(receiver.resets == 1);
        REQUIRE(receiver.lastReset == GATAS::DeviceAction::Restart);
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(receiver.resets == 2);
        REQUIRE(receiver.lastReset == GATAS::DeviceAction::UsbBoot);
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(receiver.resets == 2);
    }
    SECTION("The latest action queued before dispatch replaces the previous one")
    {
        localBus.receive(GATAS::DeviceActionRequestMsg{GATAS::DeviceAction::Save});
        localBus.receive(GATAS::DeviceActionRequestMsg{GATAS::DeviceAction::Restart});
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(receiver.resets == 1);
        REQUIRE(receiver.lastReset == GATAS::DeviceAction::Restart);
        REQUIRE(flashStore.writes == 0);
        localBus.receive(GATAS::IdleMsg{});
        REQUIRE(receiver.resets == 1);
    }
}

TEST_CASE("INI lookup distinguishes prefixes, empty values and dotted sections", "[ini]")
{
    const GATAS::IniDocument ini(
        "[board.radio10]\r\ncs=9\r\n[board.radio1]\r\n# cs=0\r\n; cs=1\r\n"
        "csExtra=3\r\n cs = 7\r\nempty=\r\nclients.10.id=x\r\nclients.1.id=\" a=b \"");
    REQUIRE(0 == ini.invalidLine());
    const auto board = ini.section("board");
    REQUIRE_FALSE(board.get("radio").get("cs").value());
    const auto radio = board.get("radio1");
    REQUIRE(7 == radio.get<int>("cs"));
    REQUIRE(radio.get("empty").value().has_value());
    REQUIRE(radio.get("empty").value()->empty());
    REQUIRE(" a=b " == radio.get("clients").get("1").get("id").value().value_or(""));
    REQUIRE(5 == GATAS::IniDocument("\n[s]\r\n \t \r\n\nbroken").invalidLine());
    REQUIRE(0 == GATAS::IniDocument("[météo]\nclé=1\n").invalidLine());
    REQUIRE(4 == GATAS::IniDocument("[s]\nk=\n# k=1\n k =2").invalidLine());
    REQUIRE(3 == GATAS::IniDocument("[s]\n[t]\n[s]").invalidLine());
    REQUIRE(0 == GATAS::IniDocument("[s]\nk=1\n[t]\nk=2").invalidLine());
    const auto listDocument = [](const char *key, const char *value)
    {
        etl::string<128> text("[s]\n");
        text.append(key);
        text.append("=");
        text.append(value);
        text.append("\n");
        return GATAS::IniDocument(text);
    };
    for (const auto key : {"modules", "defaultPorts", "capabilities", "clients", "ips", "protocols"})
    {
        REQUIRE(0 == listDocument(key, "[]").invalidLine());
        REQUIRE(0 == listDocument(key, "[one, two]").invalidLine());
        REQUIRE(2 == listDocument(key, "one,two").invalidLine());
        REQUIRE(2 == listDocument(key, "[one").invalidLine());
    }
    for (const auto key : {"clients", "ips", "protocols"})
    {
        REQUIRE(2 == listDocument(key, "[one]").invalidLine());
    }
}

TEST_CASE("INI float conversion requires a complete number", "[ini]")
{
    const auto values = GATAS::IniDocument("[s]\na=1e+\nb=.\nc=1e2-3\nd=1e99999999999\ne=-.5e+2\nf=1,2").section("s");
    CHECK_FALSE(values.get<float>("a"));
    CHECK_FALSE(values.get<float>("b"));
    CHECK_FALSE(values.get<float>("c"));
    CHECK_FALSE(values.get<float>("d"));
    CHECK(-50.0f == values.get<float>("e"));
    CHECK_FALSE(values.get<float>("f"));
}

TEST_CASE("INI edits preserve literal values and account for quotes before writing", "[ini]")
{
    char buffer[64] = "[s]\nx=old\n[t]\ny=1";
    GATAS::IniEditor editor(buffer, std::strlen(buffer), sizeof(buffer));
    REQUIRE(editor.set("s", "x", " a=b\t"));
    REQUIRE(editor.set("t", "z", "\"quoted\""));
    const GATAS::IniDocument ini(buffer);
    CHECK(" a=b\t" == ini.section("s").get("x").value().value_or(""));
    CHECK("\"quoted\"" == ini.section("t").get("z").value().value_or(""));
    CHECK(1 == ini.section("t").get<int>("y"));
    char exact[13] = "[s]\nx=1\n";
    GATAS::IniEditor fit(exact, std::strlen(exact), sizeof(exact));
    REQUIRE(fit.set("s", "x", " a "));
    CHECK(etl::string_view(exact) == "[s]\nx=\" a \"\n");
    char tight[12] = "[s]\nx=1\n";
    GATAS::IniEditor bounded(tight, std::strlen(tight), sizeof(tight));
    CHECK_FALSE(bounded.set("s", "x", " a "));
    CHECK(etl::string_view(tight) == "[s]\nx=1\n");
}
