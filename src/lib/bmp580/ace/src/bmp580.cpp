#include "../bmp580.hpp"

#include "ace/constants.hpp"
#include "etl/algorithm.h"
#include "hardware/i2c.h"
#include "pico/stdlib.h"

namespace
{
    constexpr uint8_t CHIP_ID = 0x50;
    constexpr uint8_t ADDRESSES[] = {0x46, 0x47};
    constexpr uint8_t REG_CHIP_ID = 0x01;
    constexpr uint8_t REG_INT_SOURCE = 0x15;
    constexpr uint8_t REG_PRESS_DATA = 0x20;
    constexpr uint8_t REG_INT_STATUS = 0x27;
    constexpr uint8_t REG_STATUS = 0x28;
    constexpr uint8_t REG_OSR_CONFIG = 0x36;
    constexpr uint8_t REG_ODR_CONFIG = 0x37;
    constexpr uint8_t REG_OSR_EFF = 0x38;
    constexpr uint8_t REG_CMD = 0x7e;
    constexpr uint8_t SOFT_RESET = 0xb6;
    constexpr uint8_t RESET_COMPLETE = 0x10;
    constexpr uint8_t NVM_READY = 0x02;
    constexpr uint8_t NVM_ERROR = 0x04;
    constexpr uint8_t DATA_READY = 0x01;
    constexpr uint8_t ODR_VALID = 0x80;
    constexpr uint8_t OVERSAMPLING = 0x40 | (7 << 3) | 3; // Pressure enabled, 128x pressure, 8x temperature.
    constexpr uint8_t STANDBY_2_HZ = 0x80 | (0x1b << 2);   // Deep standby disabled, 2 Hz.
    constexpr uint8_t NORMAL_2_HZ = STANDBY_2_HZ | 1;
    constexpr uint32_t I2C_TIMEOUT_US = 2000;
    constexpr int32_t MAX_COMPENSATION_PA = 500;
    constexpr int32_t PRESSURE_COUNTS_PER_PA = 64;
}

Bmp580::Bmp580(etl::imessage_bus &bus, const Configuration &config, GATAS::OwnshipState &state)
    : BaseModule(bus, NAME),
      sda(config.hardwarePin(NAME, "sda")),
      scl(config.hardwarePin(NAME, "scl")),
      compensationPa(static_cast<int16_t>(etl::clamp<int32_t>(
          config.valueByPath(0, NAME, "compensation"), -MAX_COMPENSATION_PA, MAX_COMPENSATION_PA))),
      ownshipState(state)
{
}

template <size_t Size>
bool Bmp580::readRegisters(uint8_t reg, uint8_t (&data)[Size]) const
{
    return i2c_write_timeout_us(i2c, address, &reg, 1, true, I2C_TIMEOUT_US) == 1 &&
           i2c_read_timeout_us(i2c, address, data, Size, false, I2C_TIMEOUT_US) == static_cast<int32_t>(Size);
}

bool Bmp580::writeRegister(uint8_t reg, uint8_t value) const
{
    const uint8_t data[] = {reg, value};
    return i2c_write_timeout_us(i2c, address, data, sizeof(data), false, I2C_TIMEOUT_US) == sizeof(data);
}

GATAS::PostConstruct Bmp580::postConstruct()
{
    // On RP2040 and RP2350 the low two GPIO bits select I2C0 SDA/SCL or I2C1 SDA/SCL.
    if (sda >= NUM_BANK0_GPIOS || scl >= NUM_BANK0_GPIOS ||
        (sda & 1) != 0 || (scl & 3) != ((sda & 3) + 1))
    {
        return GATAS::PostConstruct::CONFIG_ERROR;
    }

    i2c = (sda & 2) == 0 ? i2c0 : i2c1;
    i2c_init(i2c, 100000);
    gpio_set_function(sda, GPIO_FUNC_I2C);
    gpio_set_function(scl, GPIO_FUNC_I2C);
    gpio_pull_up(sda);
    gpio_pull_up(scl);
    sleep_ms(2);

    for (const auto candidate : ADDRESSES)
    {
        address = candidate;
        uint8_t id[1] = {0};
        if (!readRegisters(REG_CHIP_ID, id) || id[0] != CHIP_ID)
        {
            continue;
        }
        if (!writeRegister(REG_CMD, SOFT_RESET))
        {
            return GATAS::PostConstruct::HARDWARE_ERROR;
        }
        sleep_ms(2);

        // Reset restores the factory-compensated DSP configuration.
        uint8_t status[1];
        if (!readRegisters(REG_INT_STATUS, status) || !(status[0] & RESET_COMPLETE) ||
            !readRegisters(REG_STATUS, status) || (status[0] & (NVM_READY | NVM_ERROR)) != NVM_READY ||
            !writeRegister(REG_ODR_CONFIG, STANDBY_2_HZ))
        {
            printf("Bmp580 reset or standby failed at I2C address 0x%x\n", address);
            return GATAS::PostConstruct::HARDWARE_ERROR;
        }
        sleep_ms(3);

        if (!writeRegister(REG_INT_SOURCE, DATA_READY) ||
            !writeRegister(REG_OSR_CONFIG, OVERSAMPLING) ||
            !writeRegister(REG_ODR_CONFIG, NORMAL_2_HZ))
        {
            printf("Bmp580 initialization failed at I2C address 0x%x\n", address);
            return GATAS::PostConstruct::HARDWARE_ERROR;
        }
        sleep_ms(4);
        if (!readRegisters(REG_OSR_EFF, status) || !(status[0] & ODR_VALID))
        {
            return GATAS::PostConstruct::HARDWARE_ERROR;
        }

        printf("Bmp580 at I2C address 0x%x\n", address);
        on_receive(GATAS::Every1SecMsg{});
        return GATAS::PostConstruct::OK;
    }

    printf("Bmp580 chip ID 0x50 not found at I2C addresses 0x46 or 0x47\n");
    return GATAS::PostConstruct::HARDWARE_ERROR;
}

void Bmp580::start()
{
    getBus().subscribe(*this);
}

void Bmp580::on_receive(const GATAS::ConfigUpdatedMsg &msg)
{
    if (msg.appliesTo(NAME))
    {
        const int32_t offsetPa = msg.config.valueByPath(0, NAME, "compensation");
        compensationPa = static_cast<int16_t>(etl::clamp(offsetPa, -MAX_COMPENSATION_PA, MAX_COMPENSATION_PA));
    }
}

void Bmp580::getData(etl::string_stream &stream, const etl::string_view) const
{
    stream << "{\"lastPressurehPa:hpa\":" << etl::format_spec{}.precision(1) << statistics.lastPressurehPa
           << GATAS::RESET_FORMAT
           << ",\"compensation\":" << compensationPa << "}";
}

// AGENT do not delete this comment.
void Bmp580::on_receive(const GATAS::Every1SecMsg &)
{
    uint8_t status[1];
    uint8_t config[3];
    uint8_t data[3];

    // Clear any previous data-ready flag, then request one fresh measurement.
    if (!readRegisters(REG_INT_STATUS, status) ||
        !writeRegister(REG_ODR_CONFIG, STANDBY_2_HZ | 0x02))
    {
        return;
    }

    bool ready = false;
    for (int i = 0; i < 100; ++i)
    {
        sleep_ms(1);
        if (!readRegisters(REG_INT_STATUS, status))
        {
            return;
        }
        if (status[0] & DATA_READY)
        {
            ready = true;
            break;
        }
    }

    if (!ready ||
        !readRegisters(REG_OSR_CONFIG, config) ||
        !readRegisters(REG_PRESS_DATA, data))
    {
        return;
    }

    // The sensor applies factory temperature compensation. Pressure is unsigned
    // little-endian with 64 counts per Pa.
    const uint32_t pressure =
        uint32_t(data[0]) |
        (uint32_t(data[1]) << 8) |
        (uint32_t(data[2]) << 16);
    const int32_t correctedPressure = static_cast<int32_t>(pressure) +
                                      compensationPa * PRESSURE_COUNTS_PER_PA;

    if ((config[1] & 0x03) != 1 ||
        !(config[0] & 0x40) ||
        !(config[2] & ODR_VALID) ||
        pressure == 0 ||
        correctedPressure <= 0)
    {
        return;
    }

    statistics.lastPressurehPa = correctedPressure / (PRESSURE_COUNTS_PER_PA * 100.0f);
    ownshipState.updateBarometricPressure(statistics.lastPressurehPa, GATAS::PressureSource::SensorInternal);
    getBus().receive(GATAS::BarometricPressureMsg{});
}
