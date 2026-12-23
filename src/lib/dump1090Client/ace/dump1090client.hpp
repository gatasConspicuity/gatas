#pragma once

/* System. */
#include <atomic>
#include <cstdint>

/* GATAS. */
#include "ace/constants.hpp"
#include "ace/basemodule.hpp"
#include "ace/messages.hpp"
#include "ace/tcpbufferedclient.hpp"

/**
 * Converts dump1090 TCP lines into decoded Mode S radio receive messages.
 * Note: This module is experimental
 */
class Dump1090Client : public BaseModule,
                       public etl::message_router<Dump1090Client, GATAS::WifiConnectionStateMsg, GATAS::Every5SecMsg>
{
    friend class message_router;

    struct
    {
        uint32_t totalReceived = 0;
        uint32_t poolDrops = 0;
        uint32_t reConnects = 0;
    } statistics;

    std::atomic<bool> wifiConnected{false};
    bool startedConnection = false;
    const GATAS::Config::IpPort endpoint;
    using TcpClient = TcpBufferedClient<48, 10>;
    TcpClient tcpClient;

    void connectIfReady();

public:
    void on_receive(const GATAS::WifiConnectionStateMsg &wcs);
    void on_receive(const GATAS::Every5SecMsg &);
    void on_receive_unknown(const etl::imessage &msg);

public:
    static constexpr const char *NAME = "Dump1090Client";

    Dump1090Client(etl::imessage_bus &bus, const Configuration &config)
        : BaseModule(bus, NAME), endpoint(config.ipPortBypath(NAME)),
          tcpClient(endpoint, DelimiterBitmap::CRLF(),
                    TcpClient::CallBackFunction::create<Dump1090Client, &Dump1090Client::processNewSentence>(*this))
    {
    }

    // Safe only after failed postConstruct(), before start().
    // The TCP client starts on a Wi-Fi event after the module subscribes.
    bool canDelete() const override
    {
        return true;
    }

    virtual ~Dump1090Client() = default;

    virtual GATAS::PostConstruct postConstruct() override;

    virtual void start() override;

    virtual void getData(etl::string_stream &stream, const etl::string_view path) const override;

    void processNewSentence(etl::span<uint8_t> data);
};
