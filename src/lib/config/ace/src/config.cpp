
#include "../config.hpp"

#include <cmath>
#include <cstring>

#include "etl/string_utilities.h"

/* GATAS. */
#include "ace/coreutils.hpp"
#include "ace/binarymessages.hpp"
#include "ace/moreutils.hpp"

#include "etl/string.h"
#include "etl/algorithm.h"

#include "pico/rand.h"

etl::string_view Config::loadLocationToString(LoadLocation location) const
{
    switch (location)
    {
    case LoadLocation::VOLATILE:
        return "Ram";
    case LoadLocation::PERSISTENT:
        return "Flash";
    case LoadLocation::DEFAULT:
        return "Default";
    default:
        return "-";
    }
}

namespace
{
using etl::string_view;

string_view storeText(const ConfigStore &store)
{
    const auto *start = reinterpret_cast<const char *>(store.data());
    const auto *end = static_cast<const char *>(std::memchr(start, 0, store.capacity()));
    return end ? string_view(start, static_cast<size_t>(end - start)) : string_view{};
}

bool validConfig(string_view text)
{
    const GATAS::IniDocument ini(text);
    return ini.section("General").get<uint32_t>("signature") == GATAS_FLASH_SIGNATURE &&
           !ini.invalidLine();
}

constexpr string_view configurationPath = "/api/Config.ini";
constexpr string_view sectionPrefix = "/api/Config/";

string_view requestSection(string_view path)
{
    if (!path.starts_with(sectionPrefix) || !path.ends_with(".ini"))
    {
        return {};
    }
    return path.substr(sectionPrefix.size(), path.size() - sectionPrefix.size() - 4);
}
}

GATAS::PostConstruct Config::postConstruct()
{
    pendingDeviceAction.init(CoreUtils::sharedSpinLock());
    if (internalStore()->magic != GATAS::BinaryStore::MAGIC)
    {
        GATAS::BinaryStore defaultStore;
        defaultStore.magic = GATAS::BinaryStore::MAGIC;
        defaultStore.gatasId = get_rand_64();
        internalStore(defaultStore);
    }

    const auto retained = storeText(volatileStore);
    const auto stored = storeText(permanentStore);
    const auto defaults = string_view(reinterpret_cast<const char *>(defaultConfig));
    const bool flashValid = validConfig(stored);
    statistics.persistentStoreSize = flashValid ? stored.size() + 1 : 0;
    if (validConfig(retained))
    {
        statistics.location = VOLATILE;
        dirty = retained != (flashValid ? stored : defaults);
        volatileStore.setWrittenSize(retained.size() + 1);
    }
    else
    {
        const auto source = flashValid ? stored : defaults;
        if (!flashValid && !validConfig(source))
        {
            return GATAS::PostConstruct::CONFIG_ERROR;
        }
        volatileStore.rewind();
        if (volatileStore.write(reinterpret_cast<const uint8_t *>(source.data()), source.size() + 1) != source.size() + 1)
        {
            return GATAS::PostConstruct::CONFIG_ERROR;
        }
        statistics.location = flashValid ? PERSISTENT : DEFAULT;
        dirty = false;
    }

    configMutex = xSemaphoreCreateMutex();
    return configMutex ? GATAS::PostConstruct::OK : GATAS::PostConstruct::MUTEX_ERROR;
}

GATAS::IniDocument Config::document() const
{
    const auto size = volatileStore.writtenSize();
    return GATAS::IniDocument(string_view(reinterpret_cast<const char *>(volatileStore.data()), size ? size - 1 : 0));
}

void Config::start()
{
    getBus().subscribe(*this);
}

void Config::getData(etl::string_stream &stream, const etl::string_view fullPath) const
{
    auto guard = SemaphoreGuard(5000, configMutex);
    if (!guard)
    {
        return;
    }
    if (fullPath == configurationPath)
    {
        stream << storeText(volatileStore);
    }
    else if (fullPath == "/api/Config/status.ini")
    {
        stream << "[status]\nconfiguration=" << loadLocationToString(statistics.location)
               << "\npStoreSize=" << statistics.persistentStoreSize
               << "\ngatasId=" << static_cast<uint32_t>(internalStore()->gatasId)
               << "\ndirty=" << (dirty ? "true" : "false")
#if GATAS_DEBUG == 1
               << "\ndebug=true\n";
#else
               << "\ndebug=false\n";
#endif
    }
    else
    {
        const auto name = requestSection(fullPath);
        if (!name.empty())
        {
            stream << document().sectionText(name);
        }
    }
}

bool Config::setData(const etl::string_view data, const etl::string_view fullPath)
{
    auto guard = SemaphoreGuard(5000, configMutex);
    if (!guard)
    {
        return false;
    }

    if (fullPath == "/api/Config/SaveBr.json")
    {
        return saveToFlash();
    }
#if GATAS_DEBUG == 1
    if (fullPath == "/api/Config/EraseBr.json")
    {
        if (permanentStore.erase() == 0)
        {
            return false;
        }
        statistics.persistentStoreSize = 0;
        return volatileStore.erase() > 0;
    }
    if (fullPath == "/api/Config/CompareBr.json")
    {
        return persistentMatchesVolatile();
    }
#endif
    if (fullPath == "/api/Config/Restart.json" || fullPath == "/api/Config/UsbBoot.json")
    {
        const auto action = fullPath == "/api/Config/Restart.json" ? GATAS::DeviceAction::Restart : GATAS::DeviceAction::UsbBoot;
        getBus().receive(GATAS::SystemActionMsg{action});
        return true;
    }

    auto update = Configuration::NAME;
    const auto capacity = volatileStore.capacity();
    if (fullPath == configurationPath)
    {
        if (data.size() >= capacity || !validConfig(data))
        {
            return false;
        }
        volatileStore.rewind();
        volatileStore.write(reinterpret_cast<const uint8_t *>(data.data()), data.size());
        volatileStore.write(0);
    }
    else
    {
        const auto name = requestSection(fullPath);
        if (name.empty() || name == "status" || (name == "General" && !validConfig(data)))
        {
            return false;
        }
        GATAS::IniEditor editor(reinterpret_cast<char *>(volatileStore.mutableData()),
                                storeText(volatileStore).size(), capacity);
        if (!editor.replaceSection(name, data))
        {
            return false;
        }
        volatileStore.setWrittenSize(editor.size() + 1);
        if (!name.starts_with("aircraft.") && name != "config")
        {
            update = name;
        }
    }
    dirty = true;
    getBus().receive(GATAS::ConfigUpdatedMsg{*this, update});
    return true;
}

bool Config::saveToFlash()
{
    const bool saved = serializeToPersistent();
    dirty = !saved;
    getBus().receive(GATAS::ConfigUpdatedMsg{*this, Configuration::NAME});
    return saved;
}

bool Config::serializeToPersistent()
{
    const auto size = volatileStore.writtenSize();
    if (size == 0 || size > permanentStore.capacity())
    {
        return false;
    }
    if (!persistentMatchesVolatile())
    {
        permanentStore.rewind();
        if (permanentStore.write(volatileStore.data(), size) != size || !persistentMatchesVolatile())
        {
            return false;
        }
    }
    statistics.persistentStoreSize = size;
    return true;
}

bool Config::persistentMatchesVolatile() const
{
    const auto size = volatileStore.writtenSize();
    return size > 0 && size <= permanentStore.capacity() &&
           std::memcmp(volatileStore.data(), permanentStore.data(), size) == 0;
}

bool Config::deleteData(const etl::string_view fullPath)
{
    auto guard = SemaphoreGuard(5000, configMutex);
    const auto name = requestSection(fullPath);
    if (!guard || !name.starts_with("aircraft.") ||
        name.substr(9) == document().section("config").get("aircraftId").value().value_or(""))
    {
        return false;
    }
    GATAS::IniEditor editor(reinterpret_cast<char *>(volatileStore.mutableData()),
                            storeText(volatileStore).size(), volatileStore.capacity());
    if (!editor.removeSection(name))
    {
        return false;
    }
    volatileStore.setWrittenSize(editor.size() + 1);
    dirty = true;
    getBus().receive(GATAS::ConfigUpdatedMsg{*this, Configuration::NAME});
    return true;
}

void Config::on_receive_unknown(const etl::imessage &msg)
{
    (void)msg;
}

namespace
{
etl::string_view pathComponent(etl::string_view &path)
{
    while (path.starts_with("/"))
    {
        path.remove_prefix(1);
    }
    const auto slash = path.find('/');
    const auto result = path.substr(0, slash);
    path.remove_prefix(slash == string_view::npos ? path.size() : slash + 1);
    return result;
}

GATAS::IniView descend(GATAS::IniView view, etl::string_view path)
{
    while (!path.empty())
    {
        const auto part = pathComponent(path);
        if (!part.empty())
        {
            view = view.get(part);
        }
    }
    return view;
}
}

GATAS::IniView Config::valueView(etl::string_view path) const
{
    auto section = pathComponent(path);
    if (section == "signature")
    {
        return document().section("General").get("signature");
    }
    if (section == "modules")
    {
        return document().section("Modules").get("modules");
    }
    if (section == "aircraft")
    {
        etl::string<127> name("aircraft.");
        const auto id = pathComponent(path);
        if (id.empty() || id.size() > name.capacity() - name.size())
        {
            return GATAS::IniView({});
        }
        name.append(id.begin(), id.end());
        return descend(document().section(name), path);
    }
    return descend(document().section(section), path);
}

const GATAS::PinTypeMap Config::pinMap(const etl::string_view moduleName, const etl::string_view fallback) const
{
    GATAS::PinTypeMap map;
    const auto hardware = document().section("hardware").get("type").value();
    if (!hardware)
    {
        return map;
    }
    const auto board = document().section(*hardware);
    auto load = [&](etl::string_view name)
    {
        const auto module = board.get(name);
        auto remaining = module.body();
        while (const auto key = GATAS::IniDocument::nextKey(remaining))
        {
            const auto pin = GATAS::stringToPinType(GATAS::ConfigString(*key).c_str());
            const auto number = module.get<uint8_t>(*key);
            if (pin != GATAS::PinType::UNKNOWN && number)
            {
                map[pin] = *number;
            }
        }
        return module.body().data() != nullptr;
    };
    if (!load(moduleName) && !fallback.empty())
    {
        load(fallback);
    }
    return map;
}

const GATAS::Config::WifiServiceData Config::wifiService() const
{
    const auto wifi = document().section("WifiService");
    const auto ap = wifi.get("ap");
    GATAS::Config::WifiServiceData settings{};
    const auto ssid = ap.get("ssid").value().value_or("");
    const auto password = ap.get("password").value().value_or("");
    if (ssid.size() < 3 || password.size() < 8)
    {
        settings.ap.ssid = "GATAS";
        settings.ap.password = "12345678";
    }
    else
    {
        settings.ap.ssid.assign(ssid.begin(), ssid.end());
        settings.ap.password.assign(password.begin(), password.end());
    }

    for (size_t i = 0; i < settings.clients.capacity(); ++i)
    {
        etl::string<16> index;
        etl::string_stream stream(index);
        stream << i;
        const auto client = wifi.get("clients").get(index);
        const auto clientSsid = client.get("ssid").value();
        if (!clientSsid)
        {
            break;
        }
        const auto clientPassword = client.get("password").value().value_or("");
        settings.clients.emplace_back(GATAS::SsidOrPasswdStr(*clientSsid), GATAS::SsidOrPasswdStr(clientPassword));
    }
    return settings;
}

const GATAS::Config::GaTasConfiguration Config::gaTasConfig() const
{
    const auto ini = document();
    const auto selected = ini.section("config").get("aircraftId").value().value_or("");
    GATAS::Config::GaTasConfiguration settings{};
    settings.conspicuity.category = GATAS::AircraftCategory::LIGHT;
    settings.conspicuity.addressType = GATAS::AddressType::ADSL;
    auto remaining = storeText(volatileStore);
    while (const auto section = GATAS::IniDocument::nextSection(remaining))
    {
        if (!section->name.starts_with("aircraft."))
        {
            continue;
        }
        const auto address = section->values.get<uint32_t>("address").value_or(0);
        if (!settings.allIcaoAddresses.full())
        {
            settings.allIcaoAddresses.push_back(address);
        }
        if (section->name.substr(9) != selected)
        {
            continue;
        }
        const auto aircraft = section->values;
        auto &conspicuity = settings.conspicuity;
        conspicuity.icaoAddress = address;
        conspicuity.category = BinaryMessages::mapAircraftCategoryToType(aircraft.get("category").value().value_or(""));
        conspicuity.addressType = GATAS::stringToAddressType(GATAS::ConfigString(aircraft.get("addressType").value().value_or("")).c_str());
        conspicuity.stealth = aircraft.get<bool>("stealth").value_or(false);
        conspicuity.noTrack = aircraft.get<bool>("noTrack").value_or(false);
        conspicuity.groundStation = aircraft.get<bool>("groundStation").value_or(false);
        conspicuity.heightAboveGps = conspicuity.groundStation ? etl::clamp(aircraft.get<int>("heightAboveGps").value_or(0), 0, 1500) : 0;
        settings.privacy = aircraft.get<bool>("privacy").value_or(false);

        for (size_t i = 0; i < GATAS::RADIO_PROTOCOLS.size() && !settings.protocols.full(); ++i)
        {
            etl::string<16> prefix;
            etl::string_stream stream(prefix);
            stream << "protocols." << i << ".";
            auto fields = aircraft.body();
            while (const auto key = GATAS::IniDocument::nextKey(fields))
            {
                if (!key->starts_with(prefix) || !key->ends_with(".mode") || key->size() <= prefix.size() + 5)
                {
                    continue;
                }
                const GATAS::ConfigString protocolName(key->substr(prefix.size(), key->size() - prefix.size() - 5));
                const auto protocol = GATAS::stringToConspicuityProtocol(protocolName.c_str());
                const GATAS::ConfigString modeName(aircraft.get(*key).value().value_or("RT"));
                auto mode = GATAS::stringToProtocolMode(modeName.c_str());
                if (GATAS::radioProtocolIndex(protocol) < GATAS::RADIO_PROTOCOLS.size() &&
                    (protocol != GATAS::ConspicuityProtocol::ADSB || mode != GATAS::ProtocolMode::TX))
                {
                    if (protocol == GATAS::ConspicuityProtocol::ADSB)
                    {
                        mode = GATAS::ProtocolMode::RX;
                    }
                    settings.protocols.push_back({protocol, mode});
                    if (protocol == GATAS::ConspicuityProtocol::ADSL_M_BAND && !settings.protocols.full())
                    {
                        settings.protocols.push_back({GATAS::ConspicuityProtocol::ADSL_O_BAND_HDR, mode});
                    }
                }
                break;
            }
        }
    }
    return settings;
}

bool Config::isModuleEnabled(const etl::string_view moduleName) const
{
    etl::optional<etl::string_view> token;
    const auto modules = document().section("Modules").get("modules").value().value_or("");
    while ((token = etl::get_token(modules, ",", token, true)))
    {
        if (*token == moduleName)
        {
            return true;
        }
    }
    return false;
}

bool Config::isDirty() const
{
    return dirty;
}

int Config::valueByPath(int defaultValue, const etl::string_view path, const etl::string_view key) const
{
    if (path == "config" && key == "_dirty")
    {
        return dirty;
    }
    constexpr etl::string_view udpPortsPath = "GDLoverUDP/defaultPorts/";
    constexpr etl::string_view udpPortsKey = "defaultPorts/";
    if ((path == "GDLoverUDP" && key.starts_with(udpPortsKey)) ||
        (key.empty() && path.starts_with(udpPortsPath)))
    {
        const auto indexText = key.empty() ? path.substr(udpPortsPath.size()) : key.substr(udpPortsKey.size());
        const auto index = etl::to_arithmetic<size_t>(indexText);
        if (index)
        {
            const auto ports = document().section("GDLoverUDP").get("defaultPorts").value().value_or("");
            etl::optional<etl::string_view> port;
            for (size_t i = 0; (port = etl::get_token(ports, ",", port, true)); ++i)
            {
                if (i == index.value())
                {
                    const auto value = etl::to_arithmetic<int>(*port);
                    return value ? value.value() : defaultValue;
                }
            }
        }
        return defaultValue;
    }
    return descend(valueView(path), key).as<int>().value_or(defaultValue);
}

float Config::floatValueByPath(float defaultValue, const etl::string_view path, const etl::string_view key) const
{
    return descend(valueView(path), key).as<float>().value_or(defaultValue);
}

const GATAS::ConfigString Config::strValueByPath(const etl::string_view defaultValue, const etl::string_view path, const etl::string_view key) const
{
    return GATAS::ConfigString(descend(valueView(path), key).value().value_or(etl::string_view(defaultValue)));
}

const GATAS::Config::IpPort Config::ipPortBypath(const etl::string_view path, const etl::string_view key) const
{
    const auto entry = descend(valueView(path), key);
    const auto ip = parseIpv4String(entry.get("ip").value().value_or(""));
    const auto port = entry.get<uint16_t>("port").value_or(0);
    return {ip, port};
}

const GATAS::BinaryStore *Config::internalStore() const
{
    return reinterpret_cast<const GATAS::BinaryStore *>(binaryStore.data());
}

void Config::internalStore(const GATAS::BinaryStore &store)
{
    binaryStore.write(reinterpret_cast<const uint8_t *>(&store), sizeof(GATAS::BinaryStore));
}

GATAS::CallSign Config::getCallSignFromHex(uint32_t transponderHex) const
{
    auto remaining = storeText(volatileStore);
    while (const auto section = GATAS::IniDocument::nextSection(remaining))
    {
        if (section->name.starts_with("aircraft.") && section->values.get<uint32_t>("address") == transponderHex)
        {
            return GATAS::CallSign(section->values.get("callSign").value().value_or(""));
        }
    }
    return "";
}

bool Config::setValueBypath(etl::string_view path, etl::string_view value)
{
    const auto section = pathComponent(path);
    GATAS::IniEditor editor(reinterpret_cast<char *>(volatileStore.mutableData()),
                            storeText(volatileStore).size(),
                            volatileStore.capacity());
    if (!editor.set(section, path, value))
    {
        return false;
    }
    volatileStore.setWrittenSize(editor.size() + 1);
    dirty = true;
    return true;
}

bool Config::setValueBypath(etl::string_view path, uint64_t value)
{
    etl::string<20> text;
    etl::string_stream stream(text);
    stream << value;
    return setValueBypath(path, etl::string_view(text));
}

void Config::on_receive(const GATAS::SelectAircraftRequestMsg &msg)
{
    if (auto guard = SemaphoreGuard(5000, configMutex))
    {
        auto remaining = storeText(volatileStore);
        while (const auto section = GATAS::IniDocument::nextSection(remaining))
        {
            if (section->name.starts_with("aircraft.") && section->values.get<uint32_t>("address") == msg.icaoAddress)
            {
                const auto current = document().section("config").get("aircraftId").value();
                const GATAS::ConfigString selected(section->name.substr(9));
                if (current != etl::string_view(selected) && setValueBypath("config/aircraftId", selected))
                {
                    getBus().receive(GATAS::ConfigUpdatedMsg{*this, Configuration::NAME});
                }
                break;
            }
        }
    }
}

void Config::on_receive(const GATAS::DeviceActionRequestMsg &msg)
{
    pendingDeviceAction.store(etl::optional<GATAS::DeviceAction>{msg.action});
}

void Config::on_receive(const GATAS::IdleMsg &msg)
{
    (void)msg;
    auto action = pendingDeviceAction.load();
    if (!action)
    {
        return;
    }
    switch (action.value())
    {
    case GATAS::DeviceAction::Save:
        if (auto guard = SemaphoreGuard(0, configMutex))
        {
            // We have to saveBR from idle loop, because from a BLE task it kept crashing
            saveToFlash();
        }
        else
        {
            return;
        }
        break;
    case GATAS::DeviceAction::Restart:
    case GATAS::DeviceAction::UsbBoot:
        getBus().receive(GATAS::SystemActionMsg{action.value()});
        break;
    default:
        break;
    }

    pendingDeviceAction.update([action](auto &pending) {
        if (pending == action)
        {
            pending.reset();
        }
    });
}
