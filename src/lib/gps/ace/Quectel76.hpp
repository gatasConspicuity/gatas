#pragma once

#include <cstdint>
#include "AbstractGnss.hpp"

class Quectel76 : public AbstractGnss, public etl::message_router<Quectel76>
{
private:
    static constexpr uint32_t REQUIRED_GPS_BAUDRATE = 115200; // If you change this, you need to change the baudrate in the ublox config as well
    static constexpr uint32_t softPPSlagUs = 250'000;         // PMTK255,1 // When SoftPPS is used, use this as a lag compensation in microseconds

    friend class message_router;

    void on_receive_unknown(const etl::imessage &msg)
    {
        (void)msg;
    }

    virtual bool configureGnss() override;

    /** 
     * Pop messages And wait for a specific sentence
     */
    void popGPSMessages(etl::string_view waitFor="");

public:
    static constexpr const etl::string_view NAME = "Quectel76";
    Quectel76(etl::imessage_bus &bus, const Configuration &config)
        : AbstractGnss(bus, NAME, config.hardwarePin(NAME, "rx"), config.hardwarePin(NAME, "tx"),
                       config.hardwarePin(NAME, "pps"), config.valueByPath(1, NAME, "softPPS"), softPPSlagUs)
    {
    }

    virtual ~Quectel76() = default;
};
