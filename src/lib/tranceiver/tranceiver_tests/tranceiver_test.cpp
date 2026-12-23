#include <catch2/generators/catch_generators.hpp>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <map>
#include <string>
#include "ace/lr2021.hpp"
#include "ace/sx1262.hpp"
#include "ace/poolallocator.hpp"
#include "../../radiotuner/ace/countryregulations_v2.hpp"
#include "../lr2021driver/inc/lr20xx_hal.h"
#include "mockconfig.h"
#include "etl/message_bus.h"

namespace
{
constexpr etl::array<BaseModule::ModuleDefinition, 3> radioModules{{
    {Sx1262::NAMES[0], true}, {Lr2021::NAMES[0], true}, {Lr2021::NAMES[1], true}}};

RadioPins pins()
{
    return {1, 2, 3, UINT8_MAX, 0};
}
class Config : public MockConfig
{
public:
    using MockConfig::MockConfig;
    GATAS::ConfigString hardware = "PICO_2RADIO";
    etl::optional<GATAS::ConfigString> customCapabilities;
    GATAS::ConfigString capabilities = "[Gfsk868,Lora868,Gfsk915]";
    std::map<std::string, int> values;
    mutable std::vector<std::string> valueReads;
    int32_t valueByPath(int32_t fallback, etl::string_view name, etl::string_view key) const override
    {
        const auto path = std::string(name.data(), name.size()) + "/" + std::string(key.data(), key.size());
        valueReads.push_back(path);
        if (const auto found = values.find(path); found != values.end())
        {
            return found->second;
        }
        if (name.starts_with("PICO_2RADIO/"))
        {
            if (key == "cs") { return 1; }
            if (key == "busy") { return 2; }
            if (key == "dio1") { return 3; }
        }
        return name == "Lr2021_1" && key == "txEnabled" ? 1 : fallback;
    }
    const GATAS::ConfigString strValueByPath(etl::string_view fallback, etl::string_view name,
                                            etl::string_view key) const override
    {
        if (key == "spiDevice" && name.starts_with("PICO_2RADIO/"))
        {
            return GATAS::ConfigString("AceSpi_0");
        }
        if (name == "hardware" && key == "type")
        {
            return hardware;
        }
        if (name == "PICO_2RADIO/Lr2021_0" && key == "capabilities" && customCapabilities)
        {
            return *customCapabilities;
        }
        GATAS::ConfigString radioPath(hardware);
        radioPath.append("/Lr2021_1");
        if (name == radioPath && key == "capabilities")
        {
            return capabilities;
        }
        if (name == "Lr2021_0" || name == "Lr2021_1")
        {
            return GATAS::ConfigString("[Ook1090]"); // Stale top-level settings must be ignored.
        }
        return GATAS::ConfigString(fallback);
    }
};
class Spi : public SpiModule
{
    SemaphoreHandle_t mutex = reinterpret_cast<void *>(1);
public:
    explicit Spi(etl::imessage_bus &bus) : SpiModule(bus, SpiModule::NAMES[0]) {}
    GATAS::PostConstruct postConstruct() override { return GATAS::PostConstruct::OK; }
    void start() override {}
    void read_registers(uint8_t, uint8_t, uint8_t *, uint16_t, uint8_t) const override {}
    void read_registers_select(uint8_t, uint8_t) const override {}
    void read_registers_read(uint8_t, uint8_t *, uint16_t) const override {}
    void cs_select(uint8_t) const override { RadioTest::transfers.push_back('S'); }
    void cs_deselect(uint8_t) const override { RadioTest::transfers.push_back('D'); }
    void write_array(uint8_t, uint8_t *, uint8_t, uint8_t) const override {}
    void write_byte(uint8_t, uint8_t, uint8_t) const override {}
    SpiGuard getLock(bool &locked) override { return SpiGuard(mutex, locked); }
    uint8_t spiNum() const override { return 0; }
};
class TestLr2021 : public Lr2021
{
public:
    using Lr2021::Lr2021;
    using Lr2021::initializeRadio;
    using Lr2021::listen;
    using Lr2021::taskHandle;
    using Lr2021::TaskState;
    using Lr2021::receiveOOKPacket;
    using Lr2021::receiveGFSKPacket;
    using Lr2021::receiveLORAPacket;
    bool serviceIrq() { return readIrq().has_value(); }
    uint32_t received() const { return statistics.receivedPackets; }
    uint32_t offset() const { return offsetHz; }
    static int32_t hardwareValue(const Configuration &config, etl::string_view name, etl::string_view key, int32_t fallback)
    {
        return readHardwareValue(config, name, key, fallback);
    }
    void attach(SpiModule &spi, RxDataFrameQueue &queue) { spiHall = &spi; rxDataFrameQueue = &queue; }
    void configure(const GATAS::RadioParameters &parameters, bool tx, uint8_t length)
    {
        clearHalError();
        configureRadio(parameters, tx ? RadioDirection::TX : RadioDirection::RX, length);
    }
};
const GATAS::LinkLayerConfig ognLinkConfig{1, GATAS::ConspicuityProtocol::OGN, true, 26, 16, 32, 8, {0x11, 0x22, 0x33, 0x44, 0, 0, 0, 0}, GATAS::CombinedRadioRx::None, false, 1, 0};
GATAS::RadioParameters parameters{&ognLinkConfig, &GATAS::RadioParameters::DEFAULT, 868200000, 0};
struct Fixture
{
    etl::message_bus<8> bus;
    Config config{bus};
    Spi spi{bus};
    RxDataFrameQueue queue{bus, config};
    TestLr2021 radio{bus, config, 0, 0};
    Fixture() { RadioTest::reset(); radio.attach(spi, queue); xSemaphoreTakeValue = pdTRUE; }
};
const std::vector<uint8_t> &command(uint16_t opcode)
{
    for (const auto &bytes : RadioTest::writes)
    {
        if (bytes.size() >= 2 && bytes[0] == (opcode >> 8) && bytes[1] == (opcode & 255)) { return bytes; }
    }
    throw std::runtime_error("missing opcode");
}

void lrReply(std::initializer_list<uint8_t> data)
{
    RadioTest::response.insert(RadioTest::response.end(), {0, 0});
    RadioTest::response.insert(RadioTest::response.end(), data);
}

void lrPacketCount(uint16_t count, bool lora = false)
{
    std::vector<uint8_t> bytes(lora ? 12 : 16, 0);
    bytes[2] = static_cast<uint8_t>(count >> 8);
    bytes[3] = static_cast<uint8_t>(count);
    RadioTest::response.insert(RadioTest::response.end(), bytes.begin(), bytes.end());
}

size_t commandCount(uint16_t opcode)
{
    return std::count_if(RadioTest::writes.begin(), RadioTest::writes.end(), [opcode](const auto &bytes)
    {
        return bytes.size() >= 2 && bytes[0] == (opcode >> 8) && bytes[1] == (opcode & 255);
    });
}
}

TEST_CASE("LR2021 reads use separate command and response CS transactions")
{
    Fixture f;
    SECTION("GetErrors reads the error flags after both status bytes")
    {
        RadioTest::response = {0x04, 0x21, 0x00, 0x40};
        lr20xx_system_errors_t errors = 0;
        REQUIRE(LR20XX_STATUS_OK == lr20xx_system_get_errors(&f.radio, &errors));
        REQUIRE(0x0040 == errors);
        REQUIRE(command(0x0110) == std::vector<uint8_t>{0x01, 0x10});
    }
    SECTION("GetVersion reads both firmware version bytes")
    {
        RadioTest::response = {0x04, 0x21, 0x01, 0x0d};
        lr20xx_system_version_t version{};
        REQUIRE(LR20XX_STATUS_OK == lr20xx_system_get_version(&f.radio, &version));
        REQUIRE(0x01 == version.major);
        REQUIRE(0x0d == version.minor);
        REQUIRE(command(0x0101) == std::vector<uint8_t>{0x01, 0x01});
    }
    REQUIRE(RadioTest::transfers == std::vector<char>{'S','W','D','S','R','R','D'});
    REQUIRE(RadioTest::reads == std::vector<size_t>{2, 2});
}

TEST_CASE("LR2021 requests RX reconfiguration only when gain or offset changes")
{
    Fixture f;
    f.bus.subscribe(f.radio);
    f.radio.taskHandle = reinterpret_cast<TaskHandle_t>(0x1234);
    for (const auto key : {"Lr2021_0/ookGain", "Lr2021_0/offset"})
    {
        f.config.values[key] = 7;
        xTaskNotifyCalled = false;
        f.bus.receive(GATAS::ConfigUpdatedMsg{f.config, etl::string_view("Lr2021_0")});
        REQUIRE(xTaskNotifyCalled);
        REQUIRE(xTaskNotifyulValue == TestLr2021::TaskState::RX_CONFIG_PENDING);
        xTaskNotifyCalled = false;
        f.bus.receive(GATAS::ConfigUpdatedMsg{f.config, etl::string_view("Lr2021_0")});
        REQUIRE_FALSE(xTaskNotifyCalled);
    }
    f.radio.taskHandle = nullptr;
}

TEST_CASE("LR2021 configures the 1090 MHz OOK detector for receive only")
{
    Fixture f;
    const auto &slot = CountryRegulations::ADSB_RX_TIMESLOT;
    const GATAS::RadioParameters profile{&slot.radioConfig, &slot.rfConfig, slot.rfConfig.baseFrequency, 0};
    f.radio.configure(profile, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    CHECK(0 == commandCount(0x0201));
    REQUIRE(std::vector<uint8_t>{2, 0, 0x40, 0xf8, 0x14, 0x80} == command(0x0200));
    REQUIRE(command(0x0281) == std::vector<uint8_t>{2, 0x81, 0, 0x1e, 0x84, 0x80, 0, 0, 0});
    REQUIRE(command(0x0282) == std::vector<uint8_t>{2, 0x82, 0, 16, 0, 0, 28, 0});
    REQUIRE(command(0x0284) == std::vector<uint8_t>{2, 0x84, 0, 0, 0, 0, 0x80});
    REQUIRE(command(0x0288) == std::vector<uint8_t>{2, 0x88, 0xa9, 0x02, 15, 0, 0x20});
    REQUIRE(std::vector<uint8_t>{2, 0x1a, 13} == command(0x021a));
    for (const auto &write : RadioTest::writes)
    {
        if (write.size() >= 5 && write[0] == 1 && write[1] == 5)
        {
            REQUIRE_FALSE((write[2] == 0xf3 && write[3] == 0x0e && write[4] == 0x14));
        }
    }
    RadioTest::writes.clear();
    f.radio.configure(profile, false, 0);
    REQUIRE(RadioTest::writes.empty());
    f.bus.subscribe(f.radio);
    for (const int gain : {1, 7, 0, 14})
    {
        f.config.values["Lr2021_0/ookGain"] = gain;
        const auto update = gain == 7 ? Configuration::NAME : etl::string_view("Lr2021_0");
        f.bus.receive(GATAS::ConfigUpdatedMsg{f.config, update});
        REQUIRE(RadioTest::writes.empty());
        f.radio.configure(profile, false, 0);
        const uint8_t expected = gain == 14 ? 13 : gain;
        REQUIRE(std::vector<uint8_t>{2, 0x1a, expected} == command(0x021a));
        RadioTest::writes.clear();
    }
    f.radio.configure(profile, true, 14);
    REQUIRE(f.radio.hasHalError());
    REQUIRE(RadioTest::writes.empty());
    f.radio.configure(parameters, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(command(0x0105) == std::vector<uint8_t>{1, 5, 0xf3, 1, 0x50, 0, 0, 0, 0xff, 0, 0, 0, 0});
    REQUIRE(std::vector<uint8_t>{2, 0x1a, 0} == command(0x021a));
}

TEST_CASE("LR2021 applies board RX boost only for ADS-B")
{
    Fixture f;
    f.config.values["PICO_2RADIO/Lr2021_0/ookBoost"] = 7;
    TestLr2021 radio(f.bus, f.config, 0, 0);
    radio.attach(f.spi, f.queue);
    const auto &slot = CountryRegulations::ADSB_RX_TIMESLOT;
    const GATAS::RadioParameters adsb{&slot.radioConfig, &slot.rfConfig, slot.rfConfig.baseFrequency, 0};

    radio.configure(adsb, false, 0);
    REQUIRE_FALSE(radio.hasHalError());
    CHECK(std::vector<uint8_t>{0x02, 0x01, 0, 7} == command(0x0201));

    RadioTest::writes.clear();
    radio.configure(adsb, false, 0);
    CHECK(RadioTest::writes.empty());

    radio.configure(parameters, false, 0);
    REQUIRE_FALSE(radio.hasHalError());
    CHECK(std::vector<uint8_t>{0x02, 0x01, 0, 0} == command(0x0201));
}

TEST_CASE("LR2021 drives the configured antenna level for each band")
{
    Fixture f;
    const int level = GENERATE(0, 1);
    f.config.hardware = "GATAS_DUAL_LR2021";
    f.config.values = {{"GATAS_DUAL_LR2021/Lr2021_0/antDio", 9},
                       {"GATAS_DUAL_LR2021/Lr2021_0/ant868Level", level}};
    TestLr2021 radio(f.bus, f.config, 0, 0);
    radio.attach(f.spi, f.queue);
    const uint8_t level868 = level == 0 ? 0x50 : 0x60;
    const uint8_t level1090 = level == 0 ? 0x60 : 0x50;
    const auto &slot = CountryRegulations::ADSB_RX_TIMESLOT;
    const GATAS::RadioParameters adsb{&slot.radioConfig, &slot.rfConfig, slot.rfConfig.baseFrequency, 0};

    radio.configure(parameters, false, 0);
    REQUIRE_FALSE(radio.hasHalError());
    CHECK(std::vector<uint8_t>{0x01, 0x12, 9, level868} == command(0x0112));
    RadioTest::writes.clear();
    radio.configure(adsb, false, 0);
    REQUIRE_FALSE(radio.hasHalError());
    CHECK(std::vector<uint8_t>{0x01, 0x12, 9, level1090} == command(0x0112));
    RadioTest::writes.clear();
    radio.configure(adsb, false, 0);
    CHECK(RadioTest::writes.empty());
    radio.configure(parameters, true, 26);
    REQUIRE_FALSE(radio.hasHalError());
    CHECK(std::vector<uint8_t>{0x01, 0x12, 9, level868} == command(0x0112));

    RadioTest::writes.clear();
    TestLr2021 otherRadio(f.bus, f.config, 1, 1);
    otherRadio.attach(f.spi, f.queue);
    otherRadio.configure(adsb, false, 0);
    REQUIRE_FALSE(otherRadio.hasHalError());
    CHECK(0 == commandCount(0x0112));
}

TEST_CASE("LR2021 rejects invalid antenna switch settings before accessing the radio")
{
    Fixture f;
    const auto [dio, level] = GENERATE(table<int, int>({{9, -1}, {9, 2}, {7, 1}, {12, 1}}));
    f.config.hardware = "GATAS_DUAL_LR2021";
    f.config.values = {{"GATAS_DUAL_LR2021/Lr2021_0/antDio", dio},
                       {"GATAS_DUAL_LR2021/Lr2021_0/ant868Level", level}};
    TestLr2021 radio(f.bus, f.config, 0, 0);
    radio.attach(f.spi, f.queue);
    REQUIRE_FALSE(radio.initializeRadio());
    CHECK(RadioTest::writes.empty());
}

TEST_CASE("LR2021 drains complete OOK captures and leaves partial captures for the next completion")
{
    Fixture f;
    const auto &rf = CountryRegulations::Adsb1090;
    const auto &adsb = CountryRegulations::PROTOCOL_ADSB;
    f.radio.configure({&adsb, &rf, rf.baseFrequency, 0}, false, 0);
    f.radio.listen();
    REQUIRE(0 == commandCount(0x020a));
    REQUIRE(std::vector<uint8_t>{2, 0x0c, 0xff, 0xff, 0xff} == command(0x020c));
    RadioTest::reset();
    const std::vector<uint8_t> capture{0x95, 0xa6, 0x65, 0x55, 0x69, 0x59, 0x56, 0xa6,
        0x66, 0x95, 0xa5, 0x5a, 0x95, 0x59, 0xa6, 0x69, 0x96, 0x55, 0xa5, 0x95,
        0x99, 0xa5, 0x59, 0x95, 0x69, 0x5a, 0x99, 0x6a};
    auto first = capture;
    SECTION("two valid captures")
    {
    }
    SECTION("a noisy capture is still passed to the shared decoder")
    {
        first[1] = 0;
    }
    lrReply({0, 28, 80, 80, 0, 0});
    lrReply({0, 60}); // Two full captures and four bytes of the next one.
    RadioTest::response.insert(RadioTest::response.end(), first.begin(), first.end());
    RadioTest::response.insert(RadioTest::response.end(), capture.begin(), capture.end());
    f.radio.receiveOOKPacket();
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(2 == f.radio.received());
    REQUIRE(2 == commandCount(0x0001));
    REQUIRE(0 == commandCount(0x011e)); // No FIFO clear between captures.
    REQUIRE(0 == commandCount(0x020c)); // No RX restart.
    REQUIRE(RadioTest::response.size() == RadioTest::responseOffset);
}

TEST_CASE("LR2021 queues a full ADS-B FIFO burst with room for Manchester decoding")
{
    Fixture f;
    const auto &rf = CountryRegulations::Adsb1090;
    f.radio.configure({&CountryRegulations::PROTOCOL_ADSB, &rf, rf.baseFrequency, 0}, false, 0);
    f.radio.listen();
    RadioTest::reset();
    lrReply({0, 28, 80, 80, 0, 0});
    lrReply({1, 0}); // 256 bytes contain nine captures and four trailing bytes.
    // Before the queue restores the consumed DF17 bits, the first decoded bytes are 0 through 8.
    for (uint8_t low : {0x55, 0x56, 0x59, 0x5a, 0x65, 0x66, 0x69, 0x6a, 0x95})
    {
        RadioTest::response.insert(RadioTest::response.end(), {0x55, low});
        RadioTest::response.insert(RadioTest::response.end(), 26, 0x55);
    }
    f.radio.receiveOOKPacket();
    REQUIRE_FALSE(f.radio.hasHalError());
    CHECK(9 == f.radio.received());
    CHECK(9 == commandCount(0x0001));

    struct Receiver : etl::message_router<Receiver, GATAS::RadioRxManchesterMsg>
    {
        unsigned frames = 0;
        void on_receive(const GATAS::RadioRxManchesterMsg &msg)
        {
            REQUIRE(GATAS::ConspicuityProtocol::ADSB == msg.protocol);
            REQUIRE(14 == msg.lengthBytes);
            REQUIRE(0x80 == msg.frame.get()[0]);
            REQUIRE(frames * 0x10 == msg.frame.get()[1]);
            ++frames;
        }
        void on_receive_unknown(const etl::imessage &) {}
    } receiver;
    f.bus.subscribe(receiver);
    REQUIRE(GATAS::PostConstruct::OK == f.queue.postConstruct());
    REQUIRE(nullptr != RadioTest::createdTask);
    bool taskDrained = false;
    try
    {
        RadioTest::createdTask(&f.queue);
    }
    catch (const RadioTest::EndTask &)
    {
        taskDrained = true;
    }
    REQUIRE(taskDrained);
    f.bus.unsubscribe(receiver);
    REQUIRE(9 == receiver.frames);
}

TEST_CASE("RX frame queue counts a frame rejected when the queue is full")
{
    Fixture f;
    auto &pool = BaseModule::getGlobalPool();
    for (size_t i = 0; i <= GATAS::RX_FRAME_QUEUE_SIZE; ++i)
    {
        auto data = static_cast<uint8_t *>(pool.alloc(28));
        REQUIRE(data != nullptr);
        GATAS::DataFrame frame{.epochSeconds = 0,
                               .frequency = 1'090'000'000,
                               .config = &CountryRegulations::PROTOCOL_ADSB,
                               .frame = {pool, data},
                               .length = 28,
                               .rssidBm = -50};
        REQUIRE((i < GATAS::RX_FRAME_QUEUE_SIZE) == f.queue.push(etl::move(frame)));
    }

    etl::string<256> status;
    etl::string_stream stream(status);
    f.queue.getData(stream, etl::string_view{});
    REQUIRE(status.find("\"queueFull:err\":\"1\"") != status.npos);
    REQUIRE(status.find("\"queueDepth:k\":\"9\"") != status.npos);
}

TEST_CASE("LR2021 drains fixed GFSK captures without consuming a partial packet")
{
    Fixture f;
    f.radio.configure(parameters, false, 0);
    f.radio.listen();
    RadioTest::reset();
    lrReply({0, 52, 80, 80, 0, 0});
    lrReply({0, 110}); // Two 52-byte Manchester captures, six partial bytes.
    RadioTest::response.resize(RadioTest::response.size() + 104, 0x55);
    f.radio.receiveGFSKPacket();
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(2 == f.radio.received());
    REQUIRE(2 == commandCount(0x0001));
    REQUIRE(0 == commandCount(0x011e));
    REQUIRE(RadioTest::response.size() == RadioTest::responseOffset);
}

TEST_CASE("LR2021 preserves variable packet boundaries or recovers when metadata is lost")
{
    Fixture f;
    auto config = ognLinkConfig;
    config.packetLength = 0;
    config.manchester = false;
    auto profile = parameters;
    profile.config = &config;
    f.radio.configure(profile, false, 0);
    f.radio.listen();
    RadioTest::reset();
    SECTION("different packet lengths are consumed separately")
    {
        lrPacketCount(1);
        lrReply({0, 6, 80, 80, 0, 0});
        lrPacketCount(1);
        lrReply({0, 6});
        RadioTest::response.insert(RadioTest::response.end(), {1, 2, 3, 4, 5, 6});
        f.radio.receiveGFSKPacket();
        REQUIRE_FALSE(f.radio.hasHalError());
        lrPacketCount(2);
        lrReply({0, 10, 80, 80, 0, 0});
        lrPacketCount(2);
        lrReply({0, 10});
        RadioTest::response.resize(RadioTest::response.size() + 10, 0x55);
        f.radio.receiveGFSKPacket();
        REQUIRE_FALSE(f.radio.hasHalError());
        REQUIRE(2 == f.radio.received());
        REQUIRE(2 == commandCount(0x0001));
        REQUIRE(0 == commandCount(0x020c));
        REQUIRE(RadioTest::response.size() == RadioTest::responseOffset);
    }
    SECTION("coalesced completions cannot apply the latest length to an older packet")
    {
        lrPacketCount(2);
        lrReply({0, 10, 80, 80, 0, 0});
        lrPacketCount(2);
        f.radio.receiveGFSKPacket();
        REQUIRE(f.radio.hasHalError());
        REQUIRE(0 == f.radio.received());
        REQUIRE(0 == commandCount(0x0001));
    }
    SECTION("a completion during the metadata read requires recovery")
    {
        lrPacketCount(1);
        lrReply({0, 6, 80, 80, 0, 0});
        lrPacketCount(2);
        f.radio.receiveGFSKPacket();
        REQUIRE(f.radio.hasHalError());
        REQUIRE(0 == commandCount(0x0001));
    }
}

TEST_CASE("LR2021 FIFO overflow requests recovery before reading corrupted boundaries")
{
    Fixture f;
    RadioTest::response = {0, 0, 0, 0, 0, 1}; // FIFO RX IRQ.
    lrReply({0x10, 0}); // Overflow.
    REQUIRE_FALSE(f.radio.serviceIrq());
    REQUIRE(f.radio.hasHalError());
    REQUIRE(0 == commandCount(0x0001));
    f.radio.configure(parameters, false, 0);
    f.radio.listen();
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(1 == commandCount(0x011e));
    REQUIRE(std::vector<uint8_t>{2, 0x0c, 0xff, 0xff, 0xff} == command(0x020c));
}

TEST_CASE("LR2021 explicit LoRa drains a rejected packet before accepting the next one")
{
    Fixture f;
    auto config = ognLinkConfig;
    config.packetLength = 0;
    config.manchester = false;
    auto rf = *parameters.frequency;
    rf.mode = GATAS::Modulation::LORA;
    rf.channelBandwidth = 250'000;
    auto profile = parameters;
    profile.config = &config;
    profile.frequency = &rf;
    f.radio.configure(profile, false, 0);
    f.radio.listen();
    RadioTest::reset();
    RadioTest::response = {0, 0, 0, 0x44, 0, 0}; // CRC_ERROR + RX_DONE.
    REQUIRE(f.radio.serviceIrq());
    lrPacketCount(1, true);
    lrReply({0, 4, 0, 80, 80, 0, 0, 0, 0});
    lrPacketCount(1, true);
    lrReply({0, 4});
    RadioTest::response.insert(RadioTest::response.end(), {1, 2, 3, 4});
    f.radio.receiveLORAPacket();
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(0 == f.radio.received());
    REQUIRE(1 == commandCount(0x0001)); // Bad CRC bytes were still consumed.

    RadioTest::response.insert(RadioTest::response.end(), {0, 0, 0, 4, 0, 0}); // RX_DONE only.
    REQUIRE(f.radio.serviceIrq());
    lrPacketCount(2, true);
    lrReply({0, 6, 0, 80, 80, 0, 0, 0, 0});
    lrPacketCount(2, true);
    lrReply({0, 6});
    RadioTest::response.insert(RadioTest::response.end(), {1, 2, 3, 4, 5, 6});
    f.radio.receiveLORAPacket();
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(1 == f.radio.received());
    REQUIRE(2 == commandCount(0x0001));
    REQUIRE(0 == commandCount(0x020c));
    REQUIRE(RadioTest::response.size() == RadioTest::responseOffset);
}
TEST_CASE("LR2021 direct FIFO read uses one transaction without dummy byte")
{
    Fixture f;
    uint8_t cmd[]{0x01, 0x02}, data[2]{};
    RadioTest::response = {0x12, 0x34};
    REQUIRE(lr20xx_hal_direct_read_fifo(&f.radio, cmd, 2, data, 2) == LR20XX_HAL_STATUS_OK);
    REQUIRE(RadioTest::transfers == std::vector<char>{'S','W','R','D'});
    REQUIRE(data[0] == 0x12);
}
TEST_CASE("HAL failures release CS and stop the operation")
{
    Fixture f;
    uint8_t command[]{1,2}, data[]{3,4};
    SECTION("short write")
    {
        RadioTest::shortTransfer = true;
        REQUIRE(lr20xx_hal_write(&f.radio, command, 2, data, 2) == LR20XX_HAL_STATUS_ERROR);
        REQUIRE(RadioTest::transfers == std::vector<char>{'S','W','D'});
    }
    SECTION("busy timeout")
    {
        RadioTest::busy = true;
        REQUIRE(lr20xx_hal_write(&f.radio, command, 2, data, 2) == LR20XX_HAL_STATUS_ERROR);
        REQUIRE(RadioTest::transfers.empty());
    }
    SECTION("missing dedicated reset")
    {
        REQUIRE(lr20xx_hal_reset(&f.radio) == LR20XX_HAL_STATUS_ERROR);
        REQUIRE(RadioTest::transfers.empty());
    }
    REQUIRE(f.radio.hasHalError());
}
TEST_CASE("LR2021 programs the scheduled receive profiles")
{
    Fixture f;
    using R = CountryRegulations;
    const auto receive = [&](const GATAS::LinkLayerConfig &link, const GATAS::RfConfig &rf)
    {
        f.radio.configure({&link, &rf, rf.baseFrequency, 0}, false, 0);
        f.radio.listen();
        REQUIRE_FALSE(f.radio.hasHalError());
        REQUIRE(std::vector<uint8_t>{2, 0x0c, 0xff, 0xff, 0xff} == command(0x020c));
    };
    SECTION("FANET")
    {
        receive(R::PROTOCOL_FANET, R::Europe_lora);
        REQUIRE(std::vector<uint8_t>{2, 0x20, 0x75, 0x10} == command(0x0220));
        REQUIRE(std::vector<uint8_t>{2, 0x21, 0, 12, 200, 2} == command(0x0221));
        REQUIRE(std::vector<uint8_t>{2, 0x23, 0xf1} == command(0x0223));
        REQUIRE(1 == commandCount(0x020a));
        return;
    }
    SECTION("ADS-L O-band HDR")
    {
        receive(R::PROTOCOL_ADSLO_HDR, R::Europe_hdr);
        REQUIRE(std::vector<uint8_t>{2, 0x40, 0, 3, 0x0d, 0x40, 5, 0x52, 0, 0xc3, 0x50} == command(0x0240));
        REQUIRE(std::vector<uint8_t>{2, 0x41, 0, 16, 8, 1, 0, 202, 0} == command(0x0241));
        REQUIRE(std::vector<uint8_t>{2, 0x44, 0, 0, 0, 0, 0, 0, 0x2d, 0xd4, 0x90} == command(0x0244));
        REQUIRE(1 == commandCount(0x020a));
        return;
    }
    uint8_t length = 52;
    SECTION("FLARM")
    {
        receive(R::PROTOCOL_FLARM, R::Europe_m);
        REQUIRE(std::vector<uint8_t>{2, 0x44, 0, 0x99, 0xa5, 0xa9, 0x55, 0x66, 0x65, 0x96, 0xb8} == command(0x0244));
    }
    SECTION("OGN")
    {
        receive(R::PROTOCOL_OGN, R::Europe_m);
        REQUIRE(std::vector<uint8_t>{2, 0x44, 0, 0x66, 0x55, 0xa5, 0x96, 0x99, 0x96, 0x5a, 0xb8} == command(0x0244));
    }
    SECTION("ADS-L M-band")
    {
        receive(R::PROTOCOL_ADSL, R::Europe_m);
        length = 50;
        REQUIRE(std::vector<uint8_t>{2, 0x44, 0, 0, 0, 0x99, 0x95, 0xa6, 0x9a, 0x65, 0xa8} == command(0x0244));
    }
    REQUIRE(std::vector<uint8_t>{2, 0x40, 0, 1, 0x86, 0xa0, 5, 0x52, 0, 0xc3, 0x50} == command(0x0240));
    REQUIRE(std::vector<uint8_t>{2, 0x41, 0, 16, 8, 0, 0, length, 0} == command(0x0241));
    REQUIRE(0 == commandCount(0x020a));
}

TEST_CASE("FSK translation keeps the SX1262 wire format")
{
    Fixture f;
    f.radio.configure(parameters, true, 26);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(std::vector<uint8_t>{2, 0x44, 0, 0, 0, 0, 0x11, 0x22, 0x33, 0x44, 0xa0} == command(0x0244));
    REQUIRE(command(0x0241) == std::vector<uint8_t>{0x02,0x41,0,16,8,0,0,52,0});
    REQUIRE(command(0x0240) == std::vector<uint8_t>{0x02,0x40,0,1,0x86,0xa0,5,0x52,0,0xc3,0x50});
    RadioTest::writes.clear();
    f.radio.configure(parameters, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(command(0x0241)[7] == 52);
    REQUIRE(std::vector<uint8_t>{2, 0x44, 0, 0, 0, 0, 0, 0x22, 0x33, 0x44, 0x98} == command(0x0244));
}

TEST_CASE("variable FSK length and LoRa coding rate are restored for RX")
{
    Fixture f;
    auto config = ognLinkConfig;
    config.packetLength = 0;
    config.manchester = false;
    auto values = parameters;
    values.config = &config;
    f.radio.configure(values, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(command(0x0241)[5] == 1); // SX126x-compatible eight-bit length header
    REQUIRE(202 == command(0x0241)[7]);
    RadioTest::writes.clear();
    auto rf = GATAS::RadioParameters::DEFAULT;
    rf.mode = GATAS::Modulation::LORA;
    rf.channelBandwidth = 250000;
    values.frequency = &rf;
    values.codingRate = 7;
    f.radio.configure(values, true, 42);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(command(0x0220) == std::vector<uint8_t>{2,0x20,0x75,0x30});
    REQUIRE(command(0x0221)[4] == 42);
    RadioTest::writes.clear();
    f.radio.configure(values, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(command(0x0220)[3] == 0x10);
}

TEST_CASE("unsupported RF settings fail instead of using stale settings")
{
    Fixture f;
    auto rf = GATAS::RadioParameters::DEFAULT;
    rf.gaussBt = 3;
    auto values = parameters;
    values.frequency = &rf;
    f.radio.configure(values, true, 26);
    REQUIRE(f.radio.hasHalError());
}

namespace
{
class FakeRadio : public AbstractTransceiver
{
public:
    bool failAck = false;
    int irqReads = 0;
    int acknowledgements = 0;
    int listens = 0;
    int sends = 0;
    int standbys = 0;
    int configurations = 0;
    std::vector<uint8_t> irqEvents;
    size_t irqIndex = 0;
    std::vector<uint32_t> receivedFrequencies;
    std::vector<uint8_t> transmitted;
    explicit FakeRadio(etl::imessage_bus &bus, Spi &spi,
                       uint8_t capabilities = GATAS::LEGACY_RADIO_CAPABILITIES,
                       bool schedulerOnly = false)
        : AbstractTransceiver(bus, pins(), 0, true, false, 0, "FakeRadio", capabilities, schedulerOnly)
    {
        if (!schedulerOnly)
        {
            spiHall = &spi;
        }
    }
    bool initializeRadio() override { return true; }
    void configureRadio(const GATAS::RadioParameters &value, RadioDirection, uint8_t) override { ++configurations; lastRadioParameters = value; }
    void listen() override { ++listens; }
    RadioStatus standBy(Standby) override { ++standbys; return RadioStatus::OK; }
    etl::optional<Irq> readIrq() override
    {
        ++irqReads;
        return Irq{1, irqIndex < irqEvents.size() ? irqEvents[irqIndex++] : static_cast<uint8_t>(IRQ_TX_DONE)};
    }
    RadioStatus acknowledgeIrq(uint32_t) override
    {
        ++acknowledgements;
        if (failAck) { failAck = false; return RadioStatus::ERROR; }
        return RadioStatus::OK;
    }
    void receiveGFSKPacket() override { receivedFrequencies.push_back(lastRadioParameters.hopFrequency); }
    void receiveLORAPacket() override { receivedFrequencies.push_back(lastRadioParameters.hopFrequency); }
    void receiveOOKPacket() override { receivedFrequencies.push_back(lastRadioParameters.hopFrequency); }
    void sendPacket(const GATAS::RadioParameters &, const uint8_t *data, uint8_t length, uint32_t) override
    {
        ++sends;
        transmitted.assign(data, data + length);
    }
    void fix(bool value) { hasGpsFix = value; }
    size_t queued() const { return txQueue.size(); }
    uint32_t completed() const { return statistics.transmittedPackets; }
    void run() { radioTask(nullptr); }
};
void enqueue(FakeRadio &radio, uint8_t slot = 0)
{
    auto &pool = BaseModule::getGlobalPool();
    auto data = static_cast<uint8_t *>(pool.alloc(4));
    REQUIRE(data != nullptr);
    data[0] = 0; data[1] = 0xff; data[2] = 0x55; data[3] = 0xaa;
    radio.on_receive(GATAS::RadioTxFrameMsg{pool, parameters, data, 4, slot});
}
}
TEST_CASE("shared transceiver gates TX on GPS and logical slot")
{
    Fixture f;
    FakeRadio radio(f.bus, f.spi);
    enqueue(radio);
    REQUIRE(radio.queued() == 0);
    radio.fix(true);
    enqueue(radio, 1);
    REQUIRE(radio.queued() == 0);
    enqueue(radio);
    REQUIRE(radio.queued() == 1);
}

TEST_CASE("TX disable blocks new frames and lets accepted frames drain")
{
    Fixture f;
    FakeRadio radio(f.bus, f.spi);
    f.bus.subscribe(radio);
    radio.fix(true);
    enqueue(radio);
    REQUIRE(radio.queued() == 1);
    f.config.values["FakeRadio/txEnabled"] = 0;
    f.bus.receive(GATAS::ConfigUpdatedMsg{f.config, Configuration::NAME});
    REQUIRE_FALSE(radio.supportsTx(GATAS::RadioCapability::Gfsk868));
    enqueue(radio);
    REQUIRE(radio.queued() == 1);
    radio.fix(false);
    RadioTest::notifications = {4};
    REQUIRE_THROWS_AS(radio.run(), RadioTest::EndTask);
    REQUIRE(radio.sends == 1);
    REQUIRE(radio.queued() == 0);
}

TEST_CASE("RX packet completion keeps the scheduled slot listening for every modem")
{
    Fixture f;
    FakeRadio radio(f.bus, f.spi, 0xff);
    auto rf = *parameters.frequency;
    SECTION("GFSK") { rf.mode = GATAS::Modulation::GFSK; }
    SECTION("LoRa") { rf.mode = GATAS::Modulation::LORA; }
    SECTION("OOK") { rf.mode = GATAS::Modulation::OOK; }
    auto profile = parameters;
    profile.frequency = &rf;
    radio.on_receive(GATAS::RadioControlMsg{profile, 0});
    RadioTest::notifications = {8, 1, 1};
    radio.irqEvents = {1, 1};
    REQUIRE_THROWS_AS(radio.run(), RadioTest::EndTask);
    REQUIRE(2 == radio.receivedFrequencies.size());
    REQUIRE(1 == radio.listens);
    REQUIRE(1 == radio.configurations);
    REQUIRE(0 == radio.standbys);
}

TEST_CASE("continuous RX drains the old slot before a frequency hop and resumes after TX")
{
    Fixture f;
    FakeRadio radio(f.bus, f.spi);
    radio.fix(true);
    auto next = parameters;
    next.hopFrequency += 200'000;
    radio.on_receive(GATAS::RadioControlMsg{parameters, 0});
    RadioTest::notifications = {8, 1, 8, 1, 4, 1, 1};
    radio.irqEvents = {1, 1, 1, 1, 2, 1};
    RadioTest::onWake = [&](size_t index)
    {
        if (index == 2)
        {
            radio.on_receive(GATAS::RadioControlMsg{next, 0});
        }
        if (index == 4)
        {
            enqueue(radio);
        }
    };
    REQUIRE_THROWS_AS(radio.run(), RadioTest::EndTask);
    REQUIRE(std::vector<uint32_t>{parameters.hopFrequency, parameters.hopFrequency,
                                 next.hopFrequency, next.hopFrequency, next.hopFrequency} == radio.receivedFrequencies);
    REQUIRE(2 == radio.standbys);
    REQUIRE(3 == radio.listens);
    REQUIRE(1 == radio.sends);
    REQUIRE(1 == radio.completed());
}

TEST_CASE("continuous RX preserves a packet across an IRQ acknowledgement failure")
{
    Fixture f;
    FakeRadio radio(f.bus, f.spi);
    radio.on_receive(GATAS::RadioControlMsg{parameters, 0});
    radio.failAck = true;
    radio.irqEvents = {1};
    RadioTest::notifications = {8, 1};
    REQUIRE_THROWS_AS(radio.run(), RadioTest::EndTask);
    REQUIRE(1 == radio.receivedFrequencies.size());
    REQUIRE(1 == radio.irqReads);
    REQUIRE(2 == radio.acknowledgements);
    REQUIRE(2 == radio.listens);
}

TEST_CASE("RX retries recovery after SPI contention without a fresh interrupt")
{
    Fixture f;
    FakeRadio radio(f.bus, f.spi);
    radio.on_receive(GATAS::RadioControlMsg{parameters, 0});
    RadioTest::notifications = {8, 1, 0, 0};
    radio.irqEvents = {1};
    RadioTest::onWake = [&](size_t index)
    {
        // The first two wakes are notifications. The last two are recovery timeouts.
        if (index >= 2)
        {
            REQUIRE(pdMS_TO_TICKS(100) == RadioTest::lastWaitTicks);
        }
        xSemaphoreTakeValue = index == 1 ? pdFALSE : pdTRUE;
        radio.failAck = index == 2;
    };
    REQUIRE_THROWS_AS(radio.run(), RadioTest::EndTask);
    REQUIRE(portMAX_DELAY == RadioTest::lastWaitTicks);
    REQUIRE(2 == radio.listens);
    REQUIRE(1 == radio.receivedFrequencies.size());
    etl::string<1024> status;
    etl::string_stream stream(status);
    radio.getData(stream, "");
    REQUIRE(status.find("\"spiLockTimeouts:err\":1") != status.npos);
}

TEST_CASE("TX watchdog preserves its remaining budget across backward PPS steps and millisecond wrap")
{
    const bool wrap = GENERATE(false, true);
    Fixture f;
    FakeRadio radio(f.bus, f.spi);
    radio.fix(true);
    enqueue(radio);
    const auto savedTime = time_us_Value;
    time_us_Value = wrap ? (uint64_t{UINT32_MAX} - 39) * 1000 : 1'000'000;
    CoreUtils::setPPS(wrap ? time_us_32() % 1'000'000 : 800'000);
    RadioTest::notifications = {4, 0, 0, 0, 0};
    radio.irqEvents = {0, 0};
    RadioTest::onWake = [&](size_t index)
    {
        if (index == 1)
        {
            time_us_Value += 40'000;
        }
        else if (index == 2 && !wrap)
        {
            CoreUtils::setPPS(0); // 1,840 ms back to 1,000 ms.
        }
        else if (index == 3)
        {
            REQUIRE(RadioTest::lastWaitTicks == pdMS_TO_TICKS(60));
            time_us_Value += 59'000;
        }
        else if (index == 4)
        {
            REQUIRE(radio.irqReads == 0);
            time_us_Value += 1'000;
        }
    };
    REQUIRE_THROWS_AS(radio.run(), RadioTest::EndTask);
    time_us_Value = savedTime;
    CoreUtils::setPPS(time_us_32() % 1'000'000);
    REQUIRE(radio.standbys == 1);
    REQUIRE(radio.completed() == 0);
}

TEST_CASE("a receive slot change during TX is applied after transmission completes")
{
    Fixture f;
    FakeRadio radio(f.bus, f.spi);
    radio.fix(true);
    enqueue(radio);
    auto next = parameters;
    next.hopFrequency += 200'000;
    RadioTest::notifications = {4, 8, 1, 1};
    radio.irqEvents = {2, 1};
    RadioTest::onWake = [&](size_t index)
    {
        if (index == 1)
        {
            radio.on_receive(GATAS::RadioControlMsg{next, 0});
        }
    };
    REQUIRE_THROWS_AS(radio.run(), RadioTest::EndTask);
    REQUIRE(1 == radio.sends);
    REQUIRE(1 == radio.completed());
    REQUIRE(1 == radio.listens);
    REQUIRE(2 == radio.configurations);
    REQUIRE(std::vector<uint32_t>{next.hopFrequency} == radio.receivedFrequencies);
}

TEST_CASE("scheduler-only radio advertises capabilities and discards radio requests")
{
    Fixture f;
    FakeRadio radio(f.bus, f.spi, 1, true);
    REQUIRE(radio.postConstruct() == GATAS::PostConstruct::OK);
    REQUIRE(radio.supportsRx(GATAS::RadioCapability::Gfsk868));
    REQUIRE(radio.supportsTx(GATAS::RadioCapability::Gfsk868));
    radio.start();
    radio.fix(true);
    xTaskNotifyCalled = false;
    f.bus.receive(GATAS::RadioControlMsg{parameters, 0});
    enqueue(radio);
    REQUIRE_FALSE(xTaskNotifyCalled);
    REQUIRE(radio.queued() == 0);
    REQUIRE(RadioTest::transfers.empty());
    etl::string<1024> status;
    etl::string_stream stream(status);
    radio.getData(stream, "");
    REQUIRE(status.find("\"schedulerOnly:b\":1") != status.npos);
}
TEST_CASE("shared task preserves Manchester encoding and retries IRQ acknowledgement once")
{
    Fixture f;
    FakeRadio radio(f.bus, f.spi);
    radio.fix(true);
    enqueue(radio);
    radio.failAck = true;
    RadioTest::notifications = {4, 1};
    REQUIRE_THROWS_AS(radio.run(), RadioTest::EndTask);
    REQUIRE(radio.sends == 1);
    REQUIRE(radio.transmitted.size() == 8);
    REQUIRE(radio.transmitted == std::vector<uint8_t>{0xaa,0xaa,0x55,0x55,0x99,0x99,0x66,0x66});
    REQUIRE(radio.completed() == 1);
    REQUIRE(radio.irqReads == 1);
    REQUIRE(radio.acknowledgements == 2);
    REQUIRE(radio.listens == 1);
}

TEST_CASE("transceiver capabilities use the hardware profile and physical name for RX and TX")
{
    using GATAS::RadioCapability;
    Fixture f;
    f.config.capabilities = "[, Gfsk868 , ,\tLora868\t,,]";
    TestLr2021 radio(f.bus, f.config, 1, 0);
    REQUIRE(radio.supportsRx(RadioCapability::Gfsk868));
    REQUIRE(radio.supportsRx(RadioCapability::Lora868));
    REQUIRE_FALSE(radio.supportsRx(RadioCapability::Gfsk915));
    REQUIRE_FALSE(radio.supportsTx(RadioCapability::Gfsk915));
    REQUIRE(radio.supportsTx(RadioCapability::Gfsk868));
    REQUIRE(radio.supportsTx(RadioCapability::Lora868));

    f.config.capabilities = "[]";
    REQUIRE(AbstractTransceiver::readCapabilities(f.config, "Lr2021_1", 0xff, 0xff) == 0);
    f.config.capabilities = "Gfsk868,Lora868";
    REQUIRE(AbstractTransceiver::readCapabilities(f.config, "Lr2021_1", 0xff, 0xff) == 0);

    f.config.capabilities = "[Gfsk868,Unknown]";
    TestLr2021 invalid(f.bus, f.config, 1, 0);
    REQUIRE_FALSE(invalid.supportsRx(RadioCapability::Gfsk868));
    REQUIRE_FALSE(invalid.supportsTx(RadioCapability::Gfsk868));
}

TEST_CASE("1090 MHz OOK is opt-in and receive only on LR2021")
{
    using GATAS::RadioCapability;
    Fixture f;
    REQUIRE_FALSE(f.radio.supportsRx(RadioCapability::Gfsk868));
    REQUIRE_FALSE(f.radio.supportsRx(RadioCapability::Ook1090));
    f.config.capabilities = "[Ook1090,Gfsk868]";
    TestLr2021 radio(f.bus, f.config, 1, 0);
    REQUIRE(radio.supportsRx(RadioCapability::Ook1090));
    REQUIRE(radio.supportsRx(RadioCapability::Gfsk868));
    REQUIRE_FALSE(radio.supportsTx(RadioCapability::Ook1090));
}

TEST_CASE("LR2021 capabilities can differ by board profile")
{
    using GATAS::RadioCapability;
    Fixture f;
    f.config.customCapabilities = GATAS::ConfigString("[Gfsk868,Lora868,Gfsk915,Ook1090]");
    f.config.capabilities = "[Gfsk868,Ook1090]";

    SECTION("Custom board enables 1090 MHz reception on radio zero")
    {
        f.config.hardware = "PICO_2RADIO";
        TestLr2021 customRadio(f.bus, f.config, 0, 0);
        REQUIRE(customRadio.supportsRx(RadioCapability::Ook1090));
        REQUIRE(customRadio.supportsRx(RadioCapability::Gfsk868));
        REQUIRE_FALSE(customRadio.supportsTx(RadioCapability::Ook1090));
    }

    SECTION("Dual board uses its own radio capability lists")
    {
        f.config.hardware = "GATAS_DUAL_LR2021";
        TestLr2021 otherRadio(f.bus, f.config, 0, 0);
        TestLr2021 adsbRadio(f.bus, f.config, 1, 1);
        REQUIRE_FALSE(otherRadio.supportsRx(RadioCapability::Ook1090));
        REQUIRE(adsbRadio.supportsRx(RadioCapability::Ook1090));
    }
}

TEST_CASE("LR2021 board settings use the selected profile while calibration and TX stay per device")
{
    Fixture f;
    f.config.customCapabilities = GATAS::ConfigString("[Gfsk868,Ook1090]");
    f.config.values = {
        {"Lr2021_0/offset", 250},
        {"Lr2021_0/txEnabled", 1},
        {"Lr2021_0/irqDio", 5},
        {"Lr2021_0/tcxoVoltage", 6},
        {"Lr2021_0/tcxoStartupUs", 10},
        {"Lr2021_0/antDio", 5},
        {"Lr2021_0/ant868Level", 0},
        {"PICO_2RADIO/Lr2021_0/offset", 999},
        {"PICO_2RADIO/Lr2021_0/txEnabled", 0},
        {"PICO_2RADIO/Lr2021_0/irqDio", 7},
        {"PICO_2RADIO/Lr2021_0/tcxoVoltage", -1},
        {"PICO_2RADIO/Lr2021_0/tcxoStartupUs", 5000},
        {"PICO_2RADIO/Lr2021_0/antDio", 9},
        {"PICO_2RADIO/Lr2021_0/ant868Level", 1},
        {"GATAS_DUAL_LR2021/Lr2021_0/tcxoVoltage", 6}};
    f.config.valueReads.clear();
    TestLr2021 radio(f.bus, f.config, 0, 0);
    REQUIRE(250 == radio.offset());
    REQUIRE(radio.supportsTx(GATAS::RadioCapability::Gfsk868));
    for (const auto key : {"irqDio", "tcxoVoltage", "tcxoStartupUs", "antDio", "ant868Level"})
    {
        const auto boardPath = std::string("PICO_2RADIO/Lr2021_0/") + key;
        const auto oldPath = std::string("Lr2021_0/") + key;
        REQUIRE(f.config.valueReads.end() != std::find(f.config.valueReads.begin(), f.config.valueReads.end(), boardPath));
        REQUIRE(f.config.valueReads.end() == std::find(f.config.valueReads.begin(), f.config.valueReads.end(), oldPath));
    }
    REQUIRE(-1 == TestLr2021::hardwareValue(f.config, "Lr2021_0", "tcxoVoltage", 99));
    REQUIRE(9 == TestLr2021::hardwareValue(f.config, "Lr2021_0", "antDio", -1));
    f.config.hardware = "GATAS_DUAL_LR2021";
    REQUIRE(6 == TestLr2021::hardwareValue(f.config, "Lr2021_0", "tcxoVoltage", 99));
    REQUIRE(-1 == TestLr2021::hardwareValue(f.config, "Lr2021_0", "antDio", -1));

    f.config.values["Lr2021_0/offset"] = 500;
    f.config.values["Lr2021_0/txEnabled"] = 0;
    radio.on_receive(GATAS::ConfigUpdatedMsg{f.config, etl::string_view("Lr2021_0")});
    REQUIRE(500 == radio.offset());
    REQUIRE_FALSE(radio.supportsTx(GATAS::RadioCapability::Gfsk868));
}

TEST_CASE("hardware settings never fall back to stale top-level radio settings")
{
    Fixture f;
    f.config.values["Lr2021_0/tcxoVoltage"] = 6;
    f.config.customCapabilities.reset();
    REQUIRE(-1 == TestLr2021::hardwareValue(f.config, "Lr2021_0", "tcxoVoltage", -1));
    REQUIRE(0 == AbstractTransceiver::readCapabilities(f.config, "Lr2021_0", 0xff));
    f.config.hardware.clear();
    REQUIRE(-1 == TestLr2021::hardwareValue(f.config, "Lr2021_0", "tcxoVoltage", -1));
    REQUIRE(0 == AbstractTransceiver::readCapabilities(f.config, "Lr2021_0", 0xff));
}

TEST_CASE("transceiver rejects unsupported RX and TX requests")
{
    Fixture f;
    FakeRadio radio(f.bus, f.spi, static_cast<uint8_t>(GATAS::RadioCapability::Lora868));
    radio.fix(true);
    xTaskNotifyCalled = false;
    radio.on_receive(GATAS::RadioControlMsg{parameters, 0});
    REQUIRE_FALSE(xTaskNotifyCalled);
    enqueue(radio);
    REQUIRE(radio.queued() == 0);
}

namespace
{
class TestSx1262 : public Sx1262
{
public:
    explicit TestSx1262(etl::imessage_bus &bus, Spi &spi, bool groundStation = false) : Sx1262(bus, pins(), 0, true, groundStation, 0) { spiHall = &spi; }
    uint32_t offset() const { return offsetHz; }
    using Sx1262::listen;
    using Sx1262::receiveGFSKPacket;
    using Sx1262::receiveLORAPacket;
    void attachQueue(RxDataFrameQueue &queue) { rxDataFrameQueue = &queue; }
    uint32_t received() const { return statistics.receivedPackets; }
    uint32_t rxFrameAllocFailures() const { return statistics.rxFrameAllocFailures; }
    bool pendingReceive() { const auto irq = readIrq(); return irq && (irq->events & IRQ_RX_DONE); }
    void configure(const GATAS::RadioParameters &parameters, bool tx, uint8_t length)
    {
        configureRadio(parameters, tx ? RadioDirection::TX : RadioDirection::RX, length);
    }
};
const std::vector<uint8_t> &sxCommand(uint8_t opcode)
{
    for (const auto &bytes : RadioTest::writes)
    {
        if (!bytes.empty() && bytes[0] == opcode) { return bytes; }
    }
    throw std::runtime_error("missing SX1262 opcode");
}
}
TEST_CASE("Radio section edits and Config broadcasts use physical settings and startup defaults")
{
    Fixture f;
    f.config.customCapabilities = GATAS::ConfigString("[Gfsk868]");
    TestLr2021 lr(f.bus, f.config, 0, 1);
    TestSx1262 sx(f.bus, f.spi);
    f.bus.subscribe(lr);
    f.bus.subscribe(sx);
    const auto capability = GATAS::RadioCapability::Gfsk868;
    f.config.values = {{"Lr2021_0/txEnabled", 1}, {"Lr2021_0/offset", 250},
                       {"Sx1262_0/txEnabled", 0}, {"Sx1262_0/offset", 500}};
    f.bus.receive(GATAS::ConfigUpdatedMsg{f.config, etl::string_view("Lr2021_0")});
    REQUIRE(lr.supportsTx(capability));
    REQUIRE(lr.offset() == 250);
    REQUIRE(sx.supportsTx(capability));
    REQUIRE(sx.offset() == 0);

    f.config.values["Lr2021_0/txEnabled"] = 0;
    f.config.values["Lr2021_0/offset"] = 750;
    f.bus.receive(GATAS::ConfigUpdatedMsg{f.config, Configuration::NAME});
    REQUIRE_FALSE(lr.supportsTx(capability));
    REQUIRE_FALSE(sx.supportsTx(capability));
    REQUIRE(lr.offset() == 750);
    REQUIRE(sx.offset() == 500);

    f.config.values["Lr2021_0/txEnabled"] = 1;
    f.bus.receive(GATAS::ConfigUpdatedMsg{f.config, Configuration::NAME});
    REQUIRE(lr.supportsTx(capability));
    f.config.values.clear();
    f.bus.receive(GATAS::ConfigUpdatedMsg{f.config, Configuration::NAME});
    REQUIRE_FALSE(lr.supportsTx(GATAS::RadioCapability::Ook1090));
    REQUIRE(sx.supportsTx(capability));
    REQUIRE(lr.offset() == 0);
    REQUIRE(sx.offset() == 0);
}

TEST_CASE("SX1262 ground station mode changes the RX offset and keeps the variable GFSK limit")
{
    Fixture f;
    const bool groundStation = GENERATE(false, true);
    TestSx1262 sx(f.bus, f.spi, groundStation);
    const auto &link = CountryRegulations::PROTOCOL_ADSLO_HDR;
    const auto &rf = CountryRegulations::Europe_hdr;
    sx.configure({&link, &rf, rf.baseFrequency, 0}, false, 0);
    REQUIRE_FALSE(sx.hasHalError());
    const uint8_t rxBase = groundStation ? 202 : 54;
    REQUIRE(std::vector<uint8_t>{0x8f, 0, rxBase} == sxCommand(0x8f));
    REQUIRE(202 == sxCommand(0x8c).at(7));
}

TEST_CASE("Both GFSK drivers follow the configured HDR bandwidth")
{
    Fixture f;
    TestSx1262 sx(f.bus, f.spi);
    auto rf = CountryRegulations::Europe_hdr;
    uint8_t sxBandwidth = 0x0a;
    uint8_t lrBandwidth = 0x52;
    SECTION("Established 234.3 kHz profile")
    {
        REQUIRE(234300 == rf.channelBandwidth);
    }
    SECTION("Wider 312 kHz profile")
    {
        rf.channelBandwidth = 312000;
        sxBandwidth = 0x19;
        lrBandwidth = 0x99;
    }
    const GATAS::RadioParameters profile{&CountryRegulations::PROTOCOL_ADSLO_HDR, &rf, rf.baseFrequency, 0};
    sx.configure(profile, false, 0);
    REQUIRE_FALSE(sx.hasHalError());
    REQUIRE(sxBandwidth == sxCommand(0x8b).at(5));
    REQUIRE(202 == sxCommand(0x8c).at(7));
    f.radio.configure(profile, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(lrBandwidth == command(0x0240).at(7));
}

TEST_CASE("RX length checks follow the link profile independently of protocol")
{
    auto link = CountryRegulations::PROTOCOL_ADSLO_HDR;
    REQUIRE_FALSE(link.validRxLength(6));
    REQUIRE(link.validRxLength(8));
    link.configuredProtocol = GATAS::ConspicuityProtocol::FANET;
    REQUIRE_FALSE(link.validRxLength(6));
    link.rxLengthMultiple = 1;
    REQUIRE(link.validRxLength(6));
    REQUIRE(link.validRxLength(5));
    REQUIRE_FALSE(link.validRxLength(3));
    link.manchester = true;
    REQUIRE_FALSE(link.validRxLength(5));
}

TEST_CASE("LR2021 programs OOK from the link settings independently of protocol")
{
    Fixture f;
    const auto &rf = CountryRegulations::Adsb1090;
    auto link = CountryRegulations::PROTOCOL_ADSB;
    link.configuredProtocol = GATAS::ConspicuityProtocol::OGN;
    link.packetLength = 7;
    link.ookPreamble = 0x1234;
    link.ookDf17Detector = false;
    f.radio.configure({&link, &rf, rf.baseFrequency, 0}, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(14 == command(0x0282).at(6));
    REQUIRE(std::vector<uint8_t>{2, 0x88, 0x12, 0x34, 15, 0, 0x20} == command(0x0288));
}

TEST_CASE("SX1262 still configures Manchester packet length and RX sync after extraction")
{
    Fixture f;
    TestSx1262 sx(f.bus, f.spi);
    sx.configure(parameters, true, 26);
    REQUIRE_FALSE(sx.hasHalError());
    REQUIRE(sxCommand(0x8c) == std::vector<uint8_t>{0x8c,0,16,4,32,0,0,52,1,0});
    RadioTest::writes.clear();
    sx.configure(parameters, false, 0);
    REQUIRE_FALSE(sx.hasHalError());
    REQUIRE(sxCommand(0x8c)[4] == 24);
    REQUIRE(sxCommand(0x8c)[7] == 52);
}
TEST_CASE("unconfigured hardware fails cleanly before accessing GPIO")
{
    etl::message_bus<8> bus;
    Sx1262 sx(bus, RadioPins{}, 0, false, false, 0);
    REQUIRE(sx.postConstruct() == GATAS::PostConstruct::HARDWARE_NOT_CONFIGURED);
}

namespace
{
void sxCounts(uint16_t received, uint16_t crcErrors = 0)
{
    RadioTest::response.insert(RadioTest::response.end(), {
        static_cast<uint8_t>(received >> 8), static_cast<uint8_t>(received),
        static_cast<uint8_t>(crcErrors >> 8), static_cast<uint8_t>(crcErrors), 0, 0});
}

void sxCapture(uint16_t before, uint16_t after, uint8_t pointer, bool lora = false,
               bool badCrc = false, uint16_t historicalCrcErrors = 0)
{
    const uint16_t crcErrors = historicalCrcErrors + (badCrc ? 1 : 0);
    sxCounts(before, crcErrors);
    if (lora)
    {
        RadioTest::response.insert(RadioTest::response.end(), {0, static_cast<uint8_t>(badCrc ? 0x40 : 0)});
        RadioTest::response.insert(RadioTest::response.end(), {160, 0, 160});
    }
    else
    {
        RadioTest::response.insert(RadioTest::response.end(), {2, 160, 160});
    }
    RadioTest::response.insert(RadioTest::response.end(), {8, pointer});
    if (!lora || !badCrc)
    {
        RadioTest::response.resize(RadioTest::response.size() + 8, 0x55);
    }
    sxCounts(after, crcErrors);
}
}

TEST_CASE("SX1262 continuous RX follows the circular buffer and ignores stale completion notifications")
{
    Fixture f;
    TestSx1262 sx(f.bus, f.spi);
    sx.attachQueue(f.queue);
    auto profile = parameters;
    auto rf = *profile.frequency;
    bool lora = false;
    SECTION("GFSK") {}
    SECTION("LoRa")
    {
        lora = true;
        rf.mode = GATAS::Modulation::LORA;
        rf.channelBandwidth = 250'000;
    }
    profile.frequency = &rf;
    sx.configure(profile, false, 0);
    sx.listen();
    REQUIRE(std::vector<uint8_t>{0x82, 0xff, 0xff, 0xff} == sxCommand(0x82));
    RadioTest::reset();
    sxCapture(1, 1, 250, lora);
    sxCapture(2, 2, 2, lora); // Next packet wraps around the 256-byte buffer.
    sxCounts(2); // A queued notification for a packet already read.
    for (uint8_t i = 0; i < 3; ++i)
    {
        if (lora)
        {
            sx.receiveLORAPacket();
        }
        else
        {
            sx.receiveGFSKPacket();
        }
    }
    REQUIRE_FALSE(sx.hasHalError());
    REQUIRE(2 == sx.received());
    std::vector<uint8_t> pointers;
    for (const auto &write : RadioTest::writes)
    {
        REQUIRE(0x82 != write[0]); // No RX restart during packet reads.
        if (write[0] == 0x1e)
        {
            pointers.push_back(write[1]);
        }
    }
    REQUIRE(std::vector<uint8_t>{250, 2} == pointers);
    REQUIRE(RadioTest::response.size() == RadioTest::responseOffset);
}

TEST_CASE("SX1262 retries a packet read if a new completion changes its metadata")
{
    Fixture f;
    TestSx1262 sx(f.bus, f.spi);
    sx.attachQueue(f.queue);
    sx.configure(parameters, false, 0);
    sx.listen();
    RadioTest::reset();
    sxCapture(1, 2, 54);
    sxCapture(2, 2, 62);
    sx.receiveGFSKPacket();
    REQUIRE_FALSE(sx.hasHalError());
    REQUIRE(1 == sx.received());
    REQUIRE(RadioTest::response.size() == RadioTest::responseOffset);
}

TEST_CASE("SX1262 bounds retries and retains work when IRQ completions coalesce")
{
    Fixture f;
    TestSx1262 sx(f.bus, f.spi);
    sx.attachQueue(f.queue);
    sx.configure(parameters, false, 0);
    sx.listen();
    RadioTest::reset();
    sxCapture(1, 2, 54);
    sxCapture(2, 3, 62);
    sx.receiveGFSKPacket();
    REQUIRE(0 == sx.received());
    REQUIRE(sx.pendingReceive()); // No hardware IRQ is required for the retry.
    sxCapture(3, 3, 70);
    sx.receiveGFSKPacket();
    REQUIRE_FALSE(sx.hasHalError());
    REQUIRE(1 == sx.received());
}

TEST_CASE("SX1262 rejects LoRa IRQ CRC errors but accepts historical CRC counts")
{
    Fixture f;
    TestSx1262 sx(f.bus, f.spi);
    sx.attachQueue(f.queue);
    auto profile = parameters;
    auto rf = *profile.frequency;
    rf.mode = GATAS::Modulation::LORA;
    rf.channelBandwidth = 250'000;
    profile.frequency = &rf;
    sx.configure(profile, false, 0);
    sx.listen();
    RadioTest::reset();
    SECTION("CRC error is still latched in hardware")
    {
        sxCapture(1, 1, 54, true, true);
        sx.receiveLORAPacket();
        REQUIRE(0 == sx.received());
    }
    SECTION("CRC error was already acknowledged by the radio task")
    {
        RadioTest::response = {0, 0x42}; // RX_DONE | CRC_ERROR.
        REQUIRE(sx.pendingReceive());
        sxCapture(1, 1, 54, true, true);
        // The hardware IRQ was cleared, so only the saved IRQ marks it bad.
        RadioTest::response[8] = 0;
        RadioTest::response[9] = 0;
        sx.receiveLORAPacket();
        REQUIRE(0 == sx.received());
    }
    SECTION("a past CRC error does not reject the latest good packet")
    {
        sxCapture(2, 2, 54, true, false, 1);
        sx.receiveLORAPacket();
        REQUIRE(1 == sx.received());
    }
    REQUIRE_FALSE(sx.hasHalError());
    REQUIRE(RadioTest::response.size() == RadioTest::responseOffset);
}

TEST_CASE("SX1262 GFSK ignores the unused hardware CRC counter")
{
    Fixture f;
    TestSx1262 sx(f.bus, f.spi);
    sx.attachQueue(f.queue);
    sx.configure(parameters, false, 0);
    sx.listen();
    RadioTest::reset();
    sxCapture(1, 1, 54, false, false, 1);
    sx.receiveGFSKPacket();
    REQUIRE_FALSE(sx.hasHalError());
    REQUIRE(1 == sx.received());
    REQUIRE(RadioTest::response.size() == RadioTest::responseOffset);
}

TEST_CASE("SX1262 counts a valid RX frame dropped when the shared pool is exhausted")
{
    Fixture f;
    TestSx1262 sx(f.bus, f.spi);
    sx.attachQueue(f.queue);
    sx.configure(parameters, false, 0);
    sx.listen();
    RadioTest::reset();

    auto &pool = BaseModule::getGlobalPool();
    std::vector<PoolOwnedPtr<GATAS::GlobalPoolConfiguration, uint8_t>> reserved;
    for (const size_t blockSize : {32, 64, 160, 300})
    {
        while (auto data = static_cast<uint8_t *>(pool.alloc(blockSize)))
        {
            reserved.emplace_back(pool, data);
        }
    }
    REQUIRE(20 == reserved.size());

    sxCapture(1, 1, 54);
    sx.receiveGFSKPacket();

    REQUIRE_FALSE(sx.hasHalError());
    REQUIRE(0 == sx.received());
    REQUIRE(1 == sx.rxFrameAllocFailures());
    REQUIRE(RadioTest::response.size() == RadioTest::responseOffset);
}

TEST_CASE("failed transceivers can be deleted through BaseModule while preserving failure status")
{
    BaseModule::registerModules(radioModules);
    xSemaphoreTakeValue = pdTRUE;
    etl::message_bus<8> bus;
    Config config(bus);
    REQUIRE_FALSE(static_cast<const BaseModule &>(config).canDelete());

    BaseModule *module = nullptr;
    auto name = Sx1262::NAMES[0];
    SECTION("SX1262")
    {
        module = new Sx1262(bus, RadioPins{}, 0, false, false, 0);
    }
    if constexpr (!Lr2021::SCHEDULER_ONLY)
    {
        SECTION("LR2021")
        {
            name = Lr2021::NAMES[0];
            module = new Lr2021(bus, config, 0, 0);
        }
    }

    const auto result = module->postConstruct();
    REQUIRE(result != GATAS::PostConstruct::OK);
    BaseModule::setModuleStatus(name, result);
    REQUIRE(module->canDelete());
    delete module;
    REQUIRE(BaseModule::moduleStatus(BaseModule::moduleIndex(name)).module == nullptr);
    REQUIRE(BaseModule::moduleStatus(BaseModule::moduleIndex(name)).result == result);
}

TEST_CASE("LR2021 scheduler-only switch bypasses hardware discovery")
{
    if constexpr (Lr2021::SCHEDULER_ONLY)
    {
        Fixture f;
        RadioTest::busy = true;
        REQUIRE(f.radio.postConstruct() == GATAS::PostConstruct::OK);
        REQUIRE(RadioTest::transfers.empty());
    }
}

TEST_CASE("mixed transceivers with matching configuration indices have distinct runtime identities")
{
    etl::message_bus<8> bus;
    Config config(bus);
    BaseModule::registerModules(radioModules);
    xSemaphoreTakeValue = pdTRUE;
    Sx1262 sx(bus, config, 0, 0);
    Lr2021 lr(bus, config, 0, 1);
    REQUIRE(GATAS::PostConstruct::OK == sx.startAndRegister(Sx1262::NAMES[0]));
    REQUIRE(GATAS::PostConstruct::OK == lr.startAndRegister(Lr2021::NAMES[0]));
    REQUIRE(sx.radio() == 0);
    REQUIRE(lr.radio() == 1);
    REQUIRE(BaseModule::moduleByName(config, Radio::NAMES[0]) == &sx);
    REQUIRE(BaseModule::moduleByName(config, Radio::NAMES[1]) == &lr);
}

TEST_CASE("failed radio identity can be reused by a different transceiver configuration")
{
    BaseModule::registerModules(radioModules);
    xSemaphoreTakeValue = pdTRUE;
    etl::message_bus<8> bus;
    Config config(bus);
    auto *failed = new Sx1262(bus, RadioPins{}, 0, false, false, 0);
    REQUIRE(failed->postConstruct() == GATAS::PostConstruct::HARDWARE_NOT_CONFIGURED);
    delete failed;
    REQUIRE(BaseModule::moduleByName(config, Radio::NAMES[0]) == nullptr);
    Lr2021 replacement(bus, config, 1, 0);
    REQUIRE(GATAS::PostConstruct::OK == replacement.startAndRegister(Lr2021::NAMES[1]));
    REQUIRE(replacement.radio() == 0);
    REQUIRE(BaseModule::moduleByName(config, Radio::NAMES[0]) == &replacement);
}

TEST_CASE("LR2021 verifies the masked OOK write and restores the original byte after retry")
{
    Fixture f;
    const auto &slot = CountryRegulations::ADSB_RX_TIMESLOT;
    const GATAS::RadioParameters profile{&slot.radioConfig, &slot.rfConfig, slot.rfConfig.baseFrequency, 0};
    RadioTest::ookTiming = 0x65;
    RadioTest::ignoreTimingWrites = true;
    f.radio.configure(profile, false, 0);
    REQUIRE(f.radio.hasHalError());
    REQUIRE(commandCount(0x020c) == 0);
    REQUIRE(command(0x0105) == std::vector<uint8_t>{1, 5, 0xf3, 1, 0x50, 0, 0, 0, 0xff, 0, 0, 0, 0x18});

    RadioTest::ignoreTimingWrites = false;
    f.radio.configure(profile, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(RadioTest::ookTiming == 0x18);
    f.radio.configure(parameters, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(RadioTest::ookTiming == 0x65);
}

TEST_CASE("LR2021 delivers a padded DF11 capture then DF17 without a prefix or FIFO restart")
{
    Fixture f;
    const auto &slot = CountryRegulations::ADSB_RX_TIMESLOT;
    auto profile = slot.radioConfig;
    profile.ookDf17Detector = false;
    f.radio.configure({&profile, &slot.rfConfig, slot.rfConfig.baseFrequency, 0}, false, 0);
    f.radio.listen();
    RadioTest::reset();
    lrReply({0, 28, 80, 80, 0, 0});
    lrReply({0, 56});

    // Two replies captured on the bench on 2026-12-15. Reconstruct the
    // ideal raw chips independently of the production Manchester tables.
    constexpr uint8_t shortReply[]{0x5d, 0x89, 0x61, 0x8e, 0xa6, 0x06, 0xec};
    constexpr uint8_t longReply[]{0x8d, 0x89, 0x61, 0x8e, 0x58, 0xaf, 0x86,
                                  0x92, 0xd6, 0xf0, 0x36, 0xe9, 0xb9, 0xb1};
    const auto append = [](const auto &reply)
    {
        for (auto byte : reply)
        {
            uint16_t chips = 0;
            for (int bit = 7; bit >= 0; --bit)
            {
                chips = (chips << 2) | ((byte >> bit) & 1 ? 2 : 1);
            }
            RadioTest::response.push_back(chips >> 8);
            RadioTest::response.push_back(chips & 255);
        }
    };
    append(shortReply);
    RadioTest::response.insert(RadioTest::response.end(), 14, 0); // invalid pairs past bit 56
    append(longReply);
    f.radio.receiveOOKPacket();
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(commandCount(0x020c) == 0);

    struct Receiver : etl::message_router<Receiver, GATAS::RadioRxManchesterMsg>
    {
        uint8_t frames[2][14]{};
        unsigned count = 0;
        void on_receive(const GATAS::RadioRxManchesterMsg &msg)
        {
            REQUIRE(count < 2);
            REQUIRE(msg.lengthBytes == 14);
            REQUIRE(msg.errorSpan()[0] == 0);
            REQUIRE(msg.errorSpan()[13] == (count ? 0 : 255));
            etl::copy_n(msg.frame.get(), 14, frames[count++]);
        }
        void on_receive_unknown(const etl::imessage &) {}
    } receiver;
    f.bus.subscribe(receiver);
    REQUIRE(f.queue.postConstruct() == GATAS::PostConstruct::OK);
    bool taskDrained = false;
    try
    {
        RadioTest::createdTask(&f.queue);
    }
    catch (const RadioTest::EndTask &)
    {
        taskDrained = true;
    }
    REQUIRE(taskDrained);
    f.bus.unsubscribe(receiver);
    REQUIRE(receiver.count == 2);
    REQUIRE(std::equal(shortReply, shortReply + 7, receiver.frames[0]));
    REQUIRE(std::equal(longReply, longReply + 14, receiver.frames[1]));
}
