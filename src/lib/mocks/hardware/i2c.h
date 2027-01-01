#pragma once

#include <cstddef>
#include <cstdint>

struct i2c_inst;
extern i2c_inst *i2c0;
extern i2c_inst *i2c1;

void i2c_init(i2c_inst *, unsigned);
int i2c_write_timeout_us(i2c_inst *, uint8_t, const uint8_t *, size_t, bool, unsigned);
int i2c_read_timeout_us(i2c_inst *, uint8_t, uint8_t *, size_t, bool, unsigned);
