# Shared desktop-test mocks

This directory contains reusable SDK and platform header mocks for desktop
tests, including FreeRTOS, Pico SDK, I2C, CYW43 and the lwIP interfaces under
`lwip/`. Put reusable declarations and safe default stubs here. Keep
stateful behavior and assertions in a test fixture or a target-specific mock
include directory when tests need different semantics. For example, the TCP
tests override the shared no-op CYW43 lock functions with lock-depth checks.
