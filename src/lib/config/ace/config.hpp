#pragma once

#include <stdio.h>

#include "configstore.hpp"

#include "ace/coreutils.hpp"
#include "ace/spinlockguard.hpp"
#include "ace/constants.hpp"
#include "ace/basemodule.hpp"
#include "ace/messages.hpp"
#include "ace/semaphoreguard.hpp"

#include "etl/string.h"
#include "etl/to_arithmetic.h"
#include "etl/optional.h"

#include "inidocument.hpp"
#include "inmemorystore.hpp"

typedef std::function<void(const char *NAME, const GATAS::PinTypeMap &map)> LoadModuleCallback;

class Config : public Configuration, public etl::message_router<Config, GATAS::SelectAircraftRequestMsg, GATAS::DeviceActionRequestMsg, GATAS::IdleMsg>
{
private:
    enum LoadLocation : uint8_t
    {
        // Message to indicate next period needs to be decided, send from a timer
        NA = 0,
        VOLATILE = 1,
        PERSISTENT = 2,
        DEFAULT = 3
    };

    struct
    {
        LoadLocation location = NA;
        uint16_t persistentStoreSize = 0;
    } statistics;

    etl::string_view loadLocationToString(LoadLocation location) const;

    GATAS::IniDocument document() const;
    GATAS::IniView valueView(etl::string_view path) const;
    bool serializeToPersistent();
    bool persistentMatchesVolatile() const;

    friend class message_router;
    InMemoryStore &volatileStore;
    bool dirty = false;
    ConfigStore &permanentStore;
    ConfigStore &binaryStore;
    const uint8_t *defaultConfig;
    SemaphoreHandle_t configMutex = nullptr;
    SynchronizedValue<etl::optional<GATAS::DeviceAction>> pendingDeviceAction;
    // Private mutation helpers: the caller must hold configMutex.
    bool saveToFlash();
    bool setValueBypath(etl::string_view pathToValue, etl::string_view value);
    bool setValueBypath(etl::string_view pathToValue, uint64_t value);

public:
    Config(etl::imessage_bus &bus, InMemoryStore &volatileStore_, ConfigStore &permanentStore_, ConfigStore &binaryStore_, const uint8_t *defaultConfig_) : Configuration(bus), volatileStore(volatileStore_), permanentStore(permanentStore_), binaryStore(binaryStore_), defaultConfig(defaultConfig_)
    {
    }

    virtual ~Config() = default;

    virtual GATAS::PostConstruct postConstruct() override;

    virtual void start() override;

    /**
     * Get data from the modules itself, or from teh configuration
     */
    virtual void getData(etl::string_stream &stream, const etl::string_view fullPath) const override;

    /**
     * Applies a complete INI document or section from the Web API.
     */
    virtual bool setData(const etl::string_view data, const etl::string_view fullPath) override;

    virtual bool deleteData(const etl::string_view fullPath) override;

    void on_receive_unknown(const etl::imessage &msg);
    void on_receive(const GATAS::SelectAircraftRequestMsg &msg);
    void on_receive(const GATAS::DeviceActionRequestMsg &msg);
    void on_receive(const GATAS::IdleMsg &msg);

    /**
     * Returns the hardware configuration for this station or Aircraft
     *
     */
    virtual const GATAS::Config::GaTasConfiguration gaTasConfig() const override;

    virtual const GATAS::Config::WifiServiceData wifiService() const override;

    /**
     * Retreives the pin mapping for a given module, usually used for hardware configurations
     */
    virtual const GATAS::PinTypeMap pinMap(const etl::string_view moduleName, const etl::string_view fallback = etl::string_view()) const override;

    virtual int valueByPath(int defaultValue, const etl::string_view pathToValue, const etl::string_view key) const override;

    virtual float floatValueByPath(float defaultValue, const etl::string_view pathToValue, const etl::string_view key) const override;

    virtual const GATAS::ConfigString strValueByPath(const etl::string_view defaultValue, const etl::string_view pathToValue, const etl::string_view key) const override;

    virtual const GATAS::Config::IpPort ipPortBypath(const etl::string_view pathToValue, const etl::string_view key) const override;

    virtual bool isModuleEnabled(const etl::string_view moduleName) const override;

    virtual bool isDirty() const override;

    virtual const GATAS::BinaryStore *internalStore() const override;
    virtual void internalStore(const GATAS::BinaryStore &store) override;

    /**
     * Based on the HEX code, find the CallSign from any of the configured aircraft
     */
    virtual GATAS::CallSign getCallSignFromHex(uint32_t) const override;

};
