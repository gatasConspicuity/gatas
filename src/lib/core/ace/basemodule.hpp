#pragma once

#include <cstdint>

#include "constants.hpp"
#include "models.hpp"
#include "semaphoreguard.hpp"
#include "poolallocator.hpp"
#include "constants.hpp"
#include "debug.hpp"

#include "pico.h"

/* FreeRTOS. */
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

/* Vendor. */
#include "etl/unordered_map.h"
#include "etl/array.h"
#include "etl/string.h"
#include "etl/message_bus.h"
#include "etl/span.h"
#include "etl/delegate.h"

using pinIntrCallback_t = etl::delegate<void(const uint32_t)>;

// function to transform a reason into text
const char *postConstructToString(GATAS::PostConstruct reason);

class Configuration;
class BaseModule
{
public:
    static constexpr uint8_t MAX_MODULES = 40;
private:
    // Mutex to be used during load/unloading and changes in interrupts
    inline static SemaphoreHandle_t baseMutex = nullptr;
    inline static GATAS::GlobalPoolConfiguration globalPool;

public:
    static void initBase()
    {
        baseMutex = xSemaphoreCreateMutex();
        if (baseMutex == nullptr)
        {
            panic("Failed to create BaseModule_mutex");
        }
        GATAS_REGISTER_MUTEX(baseMutex, "BaseModule_mutex");
    }
    using ModuleLoadFunction = etl::delegate<BaseModule *(etl::imessage_bus &, const Configuration &)>;
    struct ModuleStatus
    {
        GATAS::PostConstruct result;
        BaseModule *module;
    };

    struct ModuleDefinition
    {
        etl::string_view name;
        bool hwCheck;
    };

private:
    struct pinInterruptHandler
    {
        uint32_t event;
        TaskHandle_t handler;
        pinIntrCallback_t callback;
        uint32_t notificationValue;
        bool enabled;
        pinInterruptHandler(uint32_t _event, TaskHandle_t _handler, uint32_t _notificationValue) : event(_event), handler(_handler), callback{}, notificationValue(_notificationValue), enabled(true) {}
        pinInterruptHandler(uint32_t _event, pinIntrCallback_t _callback) : event(_event), handler(nullptr), callback(_callback), notificationValue(0x00), enabled(true) {}
        pinInterruptHandler() : event(0x00), handler(nullptr), callback{}, notificationValue(0x00), enabled(true) {}
    };
    inline static etl::unordered_map<uint8_t, BaseModule::pinInterruptHandler, 8> pinInterruptHandlers;

    inline static etl::span<const ModuleDefinition> definitions;
    inline static etl::array<ModuleStatus, MAX_MODULES> statuses{};

    etl::imessage_bus &bus;
    const etl::string_view moduleName;

public:
    BaseModule(etl::imessage_bus &bus_, const etl::string_view name_);

    virtual ~BaseModule()
    {
        for (auto &status : statuses)
        {
            if (status.module == this)
            {
                status = {};
            }
        }
    }

    /**
     * Temporary opt-in for safe deletion after postConstruct() fails, before start().
     * Some modules are not yet safe to destroy after partial initialisation.
     * Remove this function and delete failed modules unconditionally once all modules
     * support deletion. This does not indicate support for unloading a running module.
     */
    virtual bool canDelete() const
    {
        return false;
    }

    static BaseModule *moduleByName(const BaseModule &that, const etl::string_view requesting);

    // The table must have static storage. Only the matching statuses change at runtime.
    template <size_t N>
    static void registerModules(const etl::array<ModuleDefinition, N> &table)
    {
        static_assert(N <= MAX_MODULES, "Module table exceeds the registry capacity");
        definitions = {table.data(), N};
        statuses.fill({});
    }

    static etl::span<const ModuleDefinition> registeredModules()
    {
        return definitions;
    }

    static const ModuleStatus &moduleStatus(size_t index)
    {
        return statuses[index];
    }

    static size_t moduleIndex(etl::string_view name)
    {
        for (size_t i = 0; i < definitions.size(); ++i)
        {
            if (definitions[i].name == name)
            {
                return i;
            }
        }
        return definitions.size();
    }

    static SemaphoreGuard<> lockSharedMutex(uint32_t waitMs = portMAX_DELAY)
    {
        return SemaphoreGuard<>(waitMs, baseMutex);
    }

    static GATAS::GlobalPoolConfiguration &getGlobalPool()
    {
        return globalPool;
    }

    static void setModuleStatus(etl::string_view name, BaseModule *base)
    {
        const auto i = moduleIndex(name);
        if (i < definitions.size())
        {
            statuses[i] = {GATAS::PostConstruct::OK, base};
        }
    }

    static void setModuleStatus(etl::string_view name, GATAS::PostConstruct result)
    {
        GATAS_ASSERT(result != GATAS::PostConstruct::OK, "Successful modules require an instance");
        const auto i = moduleIndex(name);
        if (i < definitions.size())
        {
            statuses[i] = {result, nullptr};
        }
    }

    // Called after construction but before running
    virtual GATAS::PostConstruct postConstruct() = 0;

    // Called after this module has been constructed successfully.
    virtual void start() = 0;

    // Run start and publish success only if it did not report a failure.
    GATAS::PostConstruct startAndRegister(const etl::string_view registeredName);

    /**
     * Called after start() has been called on every successfully initialised module.
     * The order in which module postStart() methods are called is unspecified.
     */
    virtual void postStart()
    {
    }

    const etl::string_view name() const
    {
        return moduleName;
    }

    inline etl::imessage_bus &getBus() const
    {
        return bus;
    }

    /**
     * get any data out of a module. THis will usually show some internal informatoion about an module, not used for any usage outside teh UI
     *
     * @param stream the string stream to store data. Usually JSON is used for this unless there is a good reason to use some other format
     * @param path the path to the data
     *
     * @return void
     *
     * @throws None
     */
    virtual void getData(etl::string_stream &stream, const etl::string_view path) const
    {
        (void)path;
        stream << "{}";
    }

    /**
     * Set any data on a module. THis should be used to modify a modules function in runtime that is not persisted.
     * Any data that needs to be persisted needs to use the configuration and use the Config during initalisation of the module
     *
     * @param data the data to set, usually this would be in JSON form bout could contain any other data type
     * @param path the path to set the data
     *
     * @return true if the data was accepted and processed
     *
     * @throws None
     */
    virtual bool setData(const etl::string_view data, const etl::string_view path)
    {
        (void)data;
        (void)path;
        return true;
    }

    /**
     * Interrupt handler for GPIO pins that can call back over a task notification or a callback function
     */
    static void gpioInterrupt(uint pin, uint32_t event);

    /**
     * Register a pin interrupt handler with task notification
     */
    void registerPinInterrupt(uint8_t pin, uint32_t events, TaskHandle_t handler, uint32_t notificationValue);

    /**
     * Register a pin interrupt handler with callback function
     */
    void registerPinInterrupt(uint8_t pin, uint32_t events, pinIntrCallback_t callback);

    /**
     * Register a pin interrupt handler with callback function
     */
    void disablePinInterrupt(uint8_t pin);
    void enablePinInterrupt(uint8_t pin, uint32_t notificationValue);

    /**
     * Unregister a pin interrupt handler
     */
    void unregisterPinInterrupt(uint8_t pin);
};

class RtcModule : public BaseModule
{
public:
    static constexpr const etl::string_view NAME = "_RtcModule";
    // constructor
    RtcModule(etl::imessage_bus &bus) : BaseModule(bus, NAME)
    {
    }
    virtual void ppsEvent(int32_t offsetUs) = 0;
};

class SpiModule : public BaseModule
{
public:
    static constexpr uint32_t SPI_BUS_READY = 1 << 30;
    static constexpr uint8_t MAX_SPI_MODULES = 2;
    static constexpr etl::array<etl::string_view, MAX_SPI_MODULES> NAMES{"_SPI_0", "_SPI_1"};

    SpiModule(etl::imessage_bus &bus, const etl::string_view name) : BaseModule(bus, name)
    {
    }
    virtual ~SpiModule() = default;

    virtual void read_registers(uint8_t cs, uint8_t reg, uint8_t *buf, uint16_t len, uint8_t delayMs) const = 0;
    virtual void read_registers_select(uint8_t cs, uint8_t reg) const = 0;
    virtual void read_registers_read(uint8_t cs, uint8_t *buf, uint16_t len) const = 0;

    virtual void cs_select(uint8_t cs) const = 0;
    virtual void cs_deselect(uint8_t cs) const = 0;

    virtual void write_array(uint8_t cs, uint8_t *data, uint8_t length, uint8_t delayMs) const = 0;
    virtual void write_byte(uint8_t cs, uint8_t data, uint8_t delayMs) const = 0;

    virtual SpiGuard getLock(bool &locked) = 0;
    virtual uint8_t spiNum() const = 0;
};

/**
 * A Radio baseclase that 'real' Radio's like the SX1262 should extend so they can be controlled in a generic way
 */
class Radio : public BaseModule
{
public:
    static constexpr etl::array<etl::string_view, 4> NAMES{"_Radio_0", "_Radio_1", "_Radio_2", "_Radio_3"};
    Radio(etl::imessage_bus &bus, const etl::string_view name) : BaseModule(bus, name)
    {
    }

    struct RxMode
    {
        const GATAS::RadioParameters radioParameters;
    };

    virtual ~Radio() = default;
    virtual uint8_t radio() const = 0;
    virtual bool supportsRx(GATAS::RadioCapability capability) const = 0;
    virtual bool supportsTx(GATAS::RadioCapability capability) const = 0;
};

class Configuration : public BaseModule
{

public:
    static constexpr const etl::string_view NAME = "Config";
    Configuration(etl::imessage_bus &bus) : BaseModule(bus, NAME)
    {
    }
    virtual ~Configuration() = default;

    virtual const GATAS::Config::GaTasConfiguration gaTasConfig() const = 0;
    virtual bool hasSection(etl::string_view path) const = 0;

    virtual bool deleteData(const etl::string_view fullPath) = 0;
    virtual int32_t valueByPath(int32_t defaultValue, const etl::string_view pathToValue, const etl::string_view key) const = 0;
    int32_t valueByPath(int32_t defaultValue, const etl::string_view pathToValue) const
    {
        return valueByPath(defaultValue, pathToValue, "");
    };

    etl::optional<int32_t> valueByPathMinMax(int32_t defaultValue, int32_t minimum, int32_t maximum,
                                             const etl::string_view pathToValue, const etl::string_view key) const
    {
        // Defaults must also be in range. An out-of-range stored value returns nullopt.
        if (minimum > maximum || defaultValue < minimum || defaultValue > maximum)
        {
            return etl::nullopt;
        }
        const int32_t value = valueByPath(defaultValue, pathToValue, key);
        return value < minimum || value > maximum ? etl::optional<int32_t>{} : etl::optional<int32_t>{value};
    }
    etl::optional<int32_t> valueByPathMinMax(int32_t defaultValue, int32_t minimum, int32_t maximum,
                                             const etl::string_view pathToValue) const
    {
        return valueByPathMinMax(defaultValue, minimum, maximum, pathToValue, "");
    }

    virtual float floatValueByPath(float defaultValue, const etl::string_view pathToValue, const etl::string_view key) const = 0;
    float floatValueByPath(float defaultValue, const etl::string_view pathToValue) const
    {
        return floatValueByPath(defaultValue, pathToValue, "");
    };

    /**
     * Returns a value from path
     * example: auto value = config.strValueByPath("-", "GDLoverUDP/ips/0", "ip");
     *
     */
    virtual const GATAS::ConfigString strValueByPath(const etl::string_view defaultValue, const etl::string_view pathToValue, const etl::string_view key) const = 0;
    const GATAS::ConfigString strValueByPath(const etl::string_view defaultValue, const etl::string_view pathToValue) const
    {
        return strValueByPath(defaultValue, pathToValue, "");
    }

    // Hardware settings live in the profile selected by [hardware].
    GATAS::ConfigString hardwarePath(etl::string_view module) const
    {
        auto path = strValueByPath("", "hardware", "type");
        if (path.empty() || path.is_truncated())
        {
            return {};
        }
        path.append("/");
        path.append(module);
        if (path.is_truncated())
        {
            return {};
        }
        return path;
    }

    int32_t hardwareValue(int32_t fallback, etl::string_view module, etl::string_view key) const
    {
        const auto path = hardwarePath(module);
        return path.empty() ? fallback : valueByPath(fallback, path, key);
    }

    etl::optional<int32_t> hardwareValueMinMax(int32_t fallback, int32_t minimum, int32_t maximum,
                                               etl::string_view module, etl::string_view key) const
    {
        const auto path = hardwarePath(module);
        return path.empty() ? (fallback >= minimum && fallback <= maximum ? etl::optional<int32_t>{fallback} : etl::optional<int32_t>{})
                            : valueByPathMinMax(fallback, minimum, maximum, path, key);
    }

    uint8_t hardwarePin(etl::string_view module, etl::string_view key) const
    {
        const auto value = hardwareValueMinMax(UINT8_MAX, 0, UINT8_MAX - 1, module, key);
        return value ? static_cast<uint8_t>(*value) : UINT8_MAX;
    }

    uint8_t hardwareSpiDevice(etl::string_view module) const
    {
        const auto path = hardwarePath(module);
        if (path.empty())
        {
            return UINT8_MAX;
        }
        const auto name = strValueByPath("", path, "spiDevice");
        if (name == "AceSpi_0")
        {
            return 0;
        }
        if (name == "AceSpi_1")
        {
            return 1;
        }
        return UINT8_MAX;
    }

    /**
     * Validate if a module is enabled or not
     */
    virtual bool isModuleEnabled(const etl::string_view moduleName) const = 0;

    /**
     * Returns whether the configuration has unsaved changes.
     */
    virtual bool isDirty() const = 0;

    /**
     * Returns teh WIFI Service configuration
     */
    virtual const GATAS::Config::WifiServiceData wifiService() const = 0;

    /**
     * Returns an IP and Port combination
     */
    virtual const GATAS::Config::IpPort ipPortBypath(const etl::string_view pathToValue, const etl::string_view key) const = 0;
    const GATAS::Config::IpPort ipPortBypath(const etl::string_view pathToValue) const
    {
        return ipPortBypath(pathToValue, "");
    }

    /**
     * Returns a pointer to the flash mempry to the internal storage
     * Internal Store is used for program counters, antenna measurements etc..
     */
    virtual const GATAS::BinaryStore *internalStore() const = 0;

    /**
     * Store the complete data of the binaryStore
     */
    virtual void internalStore(const GATAS::BinaryStore &store) = 0;

    /**
     * Find a aircraft from it's transponder code
     */
    virtual GATAS::CallSign getCallSignFromHex(uint32_t transponderId) const = 0;

};
