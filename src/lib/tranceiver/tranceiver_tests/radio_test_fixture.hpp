#pragma once

#include <catch2/generators/catch_generators.hpp>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <map>
#include <string>
#include "ace/lr2021.hpp"
#include "ace/sx1262.hpp"
#include "ace/poolallocator.hpp"
#include "lr20xx_hal.h"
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
    uint32_t emptyFifoCount() const { return rxEmptyFifo; }
    uint32_t discardedIrqCount() const { return rxDiscardedIrq; }
    uint32_t lastErrorIrq() const { return lastRxErrorIrq; }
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
