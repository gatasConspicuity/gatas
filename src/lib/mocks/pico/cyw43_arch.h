#pragma once

#define CYW43_WL_GPIO_LED_PIN 0

inline void *cyw43_arch_async_context()
{
    return nullptr;
}

inline void cyw43_arch_gpio_put(int, bool) {}

inline void cyw43_arch_lwip_begin() {}
inline void cyw43_arch_lwip_end() {}
inline void cyw43_arch_lwip_check() {}
