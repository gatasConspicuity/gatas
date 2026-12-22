#pragma once

#include <cstdint>

#include "ace/constants.hpp"
#include "ace/basemodule.hpp"
#include "ace/messages.hpp"

class Webserver : public BaseModule, public etl::message_router<Webserver>
{
    friend class message_router;
public:
    static constexpr size_t MAX_TCP_HEADER_SIZE = 60;
    static constexpr size_t MAX_CONTENT_SIZE = 2560 - MAX_TCP_HEADER_SIZE;
    mutable struct
    {
        uint16_t memAllocErr = 0;
    } statistics;

    static constexpr const etl::string_view NAME = "Webserver";
    Webserver(etl::imessage_bus& bus, const Configuration &config) : BaseModule(bus, NAME)
    {
        (void)config;
    }

    virtual ~Webserver() = default;

    virtual void getData(etl::string_stream &stream, const etl::string_view path) const override;

    virtual GATAS::PostConstruct postConstruct() override;

    virtual void start() override;

    void on_receive_unknown(const etl::imessage& msg);
};
