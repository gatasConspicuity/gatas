#include <catch2/catch_test_macros.hpp>
#include "GDL90.h"

TEST_CASE("GDL90 bounds include escaped CRC bytes in every build", "[gdl90]")
{
    GDL90 codec;
    const GDL90::RawBytes payload{0x70, 0, 0};
    const GDL90::RawBytes expected{0x7e, 0x70, 0, 0, 0x97, 0x7d, 0x5e, 0x7e};
    etl::vector<uint8_t, 8> exact;
    etl::vector<uint8_t, 7> shortFrame;
    etl::vector<uint8_t, 2> shortPayload;
    REQUIRE(codec.pack(exact, payload));
    REQUIRE(exact == expected);
    REQUIRE_FALSE(codec.pack(shortFrame, payload));
    REQUIRE_FALSE(codec.unpack(expected, shortPayload));
    REQUIRE_FALSE(codec.heartbeat_encode(shortPayload, 0, 0, 0, 0));
}

TEST_CASE("GDL90 position bytes respect a bounded callsign view", "[gdl90]")
{
    GDL90 codec;
    for (bool ownship : {false, true})
    {
        const auto encode = [&](etl::ivector<uint8_t> &out)
        {
            return codec.ownership_or_traffic_report_encode(
                out, ownship, GDL90::ALERT_STATUS::ACTIVE, GDL90::ADDR_TYPE::ADSB_WITH_ICAO_ADDR,
                0x123456, 0xabcdef, 0x456789, 0x123, 9, GDL90::NIC::UNKNOWN, GDL90::NACP::UNKNOWN,
                0xabc, 0xfed, 0x42, GDL90::EMITTER::LIGHT, etl::string_view("TEST!", 4),
                GDL90::EMERGENCY_PRIO::NO_EMERGENCY);
        };
        etl::vector<uint8_t, 27> small;
        REQUIRE_FALSE(encode(small));
        etl::vector<uint8_t, 28> report;
        REQUIRE(encode(report));
        const GDL90::RawBytes expected{
            uint8_t(ownship ? 10 : 20), 0x10, 0x12, 0x34, 0x56, 0xab, 0xcd, 0xef,
            0x45, 0x67, 0x89, 0x12, 0x39, 0, 0xab, 0xcf, 0xed, 0x42, 1,
            'T', 'E', 'S', 'T', ' ', ' ', ' ', ' ', 0};
        REQUIRE(report == expected);
    }
}
