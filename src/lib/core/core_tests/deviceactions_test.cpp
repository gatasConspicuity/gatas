#include <catch2/catch_test_macros.hpp>
#include "ace/binarymessages.hpp"

TEST_CASE("Device action requests use the current compact wire contract", "[device-actions]")
{
    for (const uint8_t action : {1, 2, 3})
    {
        const uint8_t raw[] = {12, action, 0xab};
        const auto request = BinaryMessages::deserializeDeviceActionRequestV1(raw);
        REQUIRE(request.has_value());
        REQUIRE(static_cast<uint8_t>(request->action) == action);
        REQUIRE(request->bootId == 0xab);
    }
    const uint8_t invalid[][3] = {{12, 0, 0xab}, {12, 4, 0xab}, {13, 1, 0xab}};
    for (const auto &raw : invalid)
    {
        REQUIRE_FALSE(BinaryMessages::deserializeDeviceActionRequestV1(raw));
    }
    const uint8_t raw[] = {12, 1, 0xab, 0};
    REQUIRE_FALSE(BinaryMessages::deserializeDeviceActionRequestV1(etl::span<const uint8_t>(raw, 2)));
    REQUIRE_FALSE(BinaryMessages::deserializeDeviceActionRequestV1(raw));
    const uint8_t legacy[16] = {12, 1};
    REQUIRE_FALSE(BinaryMessages::deserializeDeviceActionRequestV1(legacy));
}
