#include <catch2/catch_test_macros.hpp>
#include <vector>

#include "../ace/dump1090client.hpp"
#include "mockconfig.h"

TEST_CASE("Dump1090 Monitor counts frames dropped when the pool is full")
{
    etl::message_bus<4> bus;
    MockConfig config{bus};
    Dump1090Client client{bus, config};
    auto &pool = BaseModule::getGlobalPool();
    std::vector<void *> blocks;
    while (auto *block = pool.alloc(GATAS::MAX_MODE_S_MESSAGE_LENGTH))
    {
        blocks.push_back(block);
    }
    uint8_t valid[] = "*8D407A055817867D1CE5ECBE8FDD;";
    uint8_t malformed[] = "*8D407A055817867D1CE5ECBE8FDG;";
    client.processNewSentence(valid);
    client.processNewSentence(malformed);
    for (auto *block : blocks)
    {
        pool.release(block);
    }
    client.processNewSentence(valid);

    etl::string<128> output;
    etl::string_stream stream(output);
    client.getData(stream, "");
    CHECK(output.find("\"poolDrops:err\":1") != output.npos);
    CHECK(output.find("\"totalReceived:k\":1") != output.npos);
}
