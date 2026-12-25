#include <catch2/catch_test_macros.hpp>
#include <array>
#include <cstddef>
#include <cstdint>

#include "mockconfig.h"
#include "ace/coreutils.hpp"
#include "bmp580.hpp"
#include "hardware/i2c.h"
#include "pico/stdlib.h"

struct i2c_inst {};
namespace
{
i2c_inst mockI2c;
}
i2c_inst *i2c0 = &mockI2c;
i2c_inst *i2c1 = &mockI2c;

namespace SensorMock
{
std::array<uint8_t, 256> registers{};
uint8_t selected;
unsigned reads;
unsigned writes;
unsigned sleeps;
bool failRead;
int resetResult = 2;
}

void i2c_init(i2c_inst *, unsigned) {}
void gpio_pull_up(unsigned) {}
void sleep_ms(uint32_t) { ++SensorMock::sleeps; }
int i2c_write_timeout_us(i2c_inst *, uint8_t, const uint8_t *data, size_t count, bool, unsigned)
{
    SensorMock::selected = data[0];
    if (count == 2 && data[0] == 0x7e)
    {
        ++SensorMock::writes;
        return SensorMock::resetResult;
    }
    if (count > 1)
    {
        ++SensorMock::writes;
    }
    return static_cast<int>(count);
}

int i2c_read_timeout_us(i2c_inst *, uint8_t, uint8_t *data, size_t count, bool, unsigned)
{
    ++SensorMock::reads;
    if (SensorMock::failRead)
    {
        return -1;
    }
    for (size_t i = 0; i < count; ++i)
    {
        data[i] = SensorMock::registers[SensorMock::selected + i];
    }
    if (SensorMock::selected == 0x27)
    {
        SensorMock::registers[0x27] = 0;
    }
    return static_cast<int>(count);
}

TEST_CASE("BMP580 reset accepts a data NACK only when reset status confirms success")
{
    struct SensorConfig : MockConfig
    {
        using MockConfig::MockConfig;
        const GATAS::ConfigString strValueByPath(const etl::string_view, const etl::string_view, const etl::string_view) const override { return "test"; }
        int32_t valueByPath(int32_t, const etl::string_view, const etl::string_view key) const override { return key == "scl" ? 1 : 0; }
    };
    etl::message_bus<4> bus;
    SensorConfig config(bus);
    GATAS::OwnshipState state;
    CoreUtils::init();
    state.init(CoreUtils::sharedSpinLock());
    SensorMock::registers.fill(0);
    SensorMock::failRead = false;
    SensorMock::registers[0x01] = 0x50;
    SensorMock::registers[0x27] = 0x10;
    SensorMock::registers[0x28] = 0x02;
    SensorMock::registers[0x38] = 0x80;
    SensorMock::resetResult = 1;
    Bmp580 sensor(bus, config, state);
    REQUIRE(GATAS::PostConstruct::OK == sensor.postConstruct());
    SensorMock::registers[0x27] = 0;
    REQUIRE(GATAS::PostConstruct::HARDWARE_ERROR == sensor.postConstruct());
    SensorMock::registers[0x27] = 0x10;
    SensorMock::resetResult = -1;
    REQUIRE(GATAS::PostConstruct::HARDWARE_ERROR == sensor.postConstruct());
    SensorMock::resetResult = 2;
}

TEST_CASE("BMP580 polls autonomous sampling without waiting or triggering conversions")
{
    etl::message_bus<4> bus;
    MockConfig config(bus);
    GATAS::OwnshipState state;
    CoreUtils::init();
    state.init(CoreUtils::sharedSpinLock());
    Bmp580 sensor(bus, config, state);
    struct Observer : etl::message_router<Observer, GATAS::BarometricPressureMsg>
    {
        unsigned notifications = 0;
        void on_receive(const GATAS::BarometricPressureMsg &) { ++notifications; }
        void on_receive_unknown(const etl::imessage &) {}
    } observer;
    bus.subscribe(observer);
    sensor.start();
    SensorMock::registers.fill(0);
    SensorMock::reads = SensorMock::writes = SensorMock::sleeps = 0;
    SensorMock::failRead = false;
    bus.receive(GATAS::Every1SecMsg{});
    REQUIRE(1 == SensorMock::reads);
    REQUIRE(0 == observer.notifications);

    SensorMock::registers[0x27] = 1;
    SensorMock::registers[0x36] = 0x7b;
    SensorMock::registers[0x37] = 0xed;
    SensorMock::registers[0x38] = 0x80;
    constexpr uint32_t pressure = 100000 * 64;
    for (unsigned i = 0; i < 3; ++i)
    {
        SensorMock::registers[0x20 + i] = (pressure >> (i * 8)) & 0xff;
    }
    bus.receive(GATAS::Every1SecMsg{});
    REQUIRE(1 == observer.notifications);
    etl::string<256> result;
    etl::string_stream stream(result);
    sensor.getData(stream, "");
    REQUIRE(result.find("1000.0") != result.npos);
    bus.receive(GATAS::Every1SecMsg{});
    REQUIRE(1 == observer.notifications);
    SensorMock::registers[0x27] = 1;
    SensorMock::failRead = true;
    bus.receive(GATAS::Every1SecMsg{});
    REQUIRE(1 == observer.notifications);
    REQUIRE(0 == SensorMock::writes);
    REQUIRE(0 == SensorMock::sleeps);
    bus.unsubscribe(sensor);
    bus.unsubscribe(observer);
}
