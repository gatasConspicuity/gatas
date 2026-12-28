#pragma once

#include "abstracttransceiver.hpp"
#include "../lr2021driver/inc/lr20xx_system.h"

class Lr2021 : public AbstractTransceiver
{
    static constexpr uint8_t MAX_VARIABLE_GFSK_RX_BYTES = 202;
    static constexpr uint8_t NO_DIO = UINT8_MAX;
    static constexpr uint8_t CRYSTAL_TCXO = UINT8_MAX;
    static constexpr uint8_t INVALID_BOARD_VALUE = UINT8_MAX - 1;

    static uint8_t boardByte(etl::optional<int32_t> value)
    {
        return value ? static_cast<uint8_t>(*value) : INVALID_BOARD_VALUE;
    }

    const uint8_t irqDio;
    const uint8_t tcxoVoltage; // UINT8_MAX selects crystal; otherwise Semtech voltage enum 0..7
    const int32_t tcxoStartupUs;
    const uint8_t antDio;
    const uint8_t ant868Level;
    const uint8_t ookBoost;
    uint8_t ookGain;
    uint8_t appliedOokGain = 0;
    bool modeS;
    bool appliedDf17Detector = false;
    static uint8_t readOokGain(const Configuration &config, etl::string_view name);
    bool selectAntenna(bool use1090Antenna);
    bool discardPacket = false;
    uint16_t consumedRxPackets = 0;
    uint32_t calibratedFrequency = 0;
    etl::optional<uint8_t> previousOokTiming;

protected:
    bool check(lr20xx_status_t status);

    bool initializeRadio() override;

    void configureRadio(const GATAS::RadioParameters &, RadioDirection, uint8_t) override;

    void listen() override;

    RadioStatus standBy(Standby) override;

    etl::optional<Irq> readIrq() override;

    RadioStatus acknowledgeIrq(uint32_t) override;

    void receiveGFSKPacket() override;

    void receiveLORAPacket() override;

    void receiveOOKPacket() override;

    etl::optional<uint16_t> receivedPacketCount();

    void receivePacket(uint16_t length, int16_t rssi, etl::optional<uint16_t> packetCount = etl::nullopt);

    bool discardRxBytes(uint16_t length);

    void sendPacket(const GATAS::RadioParameters &, const uint8_t *, uint8_t, uint32_t) override;

    void configureIrq(uint32_t mask);

public:
    using AbstractTransceiver::on_receive;
    void on_receive(const GATAS::ConfigUpdatedMsg &msg) override;

    // Register and schedule the LR2021 without running its hardware driver.
    static constexpr bool SCHEDULER_ONLY = false;

    static constexpr etl::array<etl::string_view, 4>
        NAMES{
            "Lr2021_0", "Lr2021_1", "Lr2021_2", "Lr2021_3"};

    Lr2021(etl::imessage_bus &bus, const Configuration &config, uint8_t number, uint8_t runtimeRadio)
        : AbstractTransceiver(bus, readPins(config, NAMES[number]), runtimeRadio,
                              config.valueByPath(true, NAMES[number], "txEnabled"),
                              config.gaTasConfig().conspicuity.groundStation,
                              config.valueByPath(0, NAMES[number], "offset"), NAMES[number],
                              readCapabilities(config, NAMES[number],
                                               GATAS::LEGACY_RADIO_CAPABILITIES | static_cast<uint8_t>(GATAS::RadioCapability::Ook1090)),
                              SCHEDULER_ONLY),
          irqDio(boardByte(config.hardwareValueMinMax(7, 5, 11, NAMES[number], "irqDio"))),
          tcxoVoltage(boardByte(config.hardwareValueMinMax(-1, -1, 7, NAMES[number], "tcxoVoltage"))),
          tcxoStartupUs(readHardwareValue(config, NAMES[number], "tcxoStartupUs", 5000)),
          antDio(boardByte(config.hardwareValueMinMax(-1, -1, 11, NAMES[number], "antDio"))),
          ant868Level(boardByte(config.hardwareValueMinMax(-1, -1, 1, NAMES[number], "ant868Level"))),
          ookBoost(boardByte(config.hardwareValueMinMax(0, 0, 7, NAMES[number], "ookBoost"))),
          ookGain(readOokGain(config, NAMES[number])),
          modeS(config.valueByPath(true, NAMES[number], "modeS") != 0)
    {
    }

    // index is the configuration slot, not the runtime radio number.
    static void enterDisabledState(uint8_t index, const Configuration &config);
};
