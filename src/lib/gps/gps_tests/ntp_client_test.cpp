#include <array>
#include <cstring>

#include <catch2/catch_test_macros.hpp>
#include "NtpClient.hpp"
#include "lwip/def.h"
#include "lwip/dns.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "pico/time.h"

namespace
{
    udp_pcb pcb;
    udp_recv_fn receiveFn = nullptr;
    void *receiveArg = nullptr;
    dns_found_callback dnsFn = nullptr;
    void *dnsArg = nullptr;
    ip_addr_t serverAddress{0x01020304};
    err_t dnsResult = ERR_OK;
    bool failPcbAllocation = false;
    unsigned dnsCalls = 0;
    unsigned sends = 0;
    std::array<uint8_t, 48> lastRequest{};

    void resetNetwork()
    {
        receiveFn = nullptr;
        receiveArg = nullptr;
        dnsFn = nullptr;
        dnsArg = nullptr;
        dnsResult = ERR_OK;
        failPcbAllocation = false;
        dnsCalls = 0;
        sends = 0;
        lastRequest.fill(0);
        time_us_64_SET(1'000'000);
    }

    struct Results
    {
        unsigned times = 0;
        unsigned pulses = 0;
        unsigned failures = 0;
        NtpTimeResult lastTime{};
        NtpClient::Failure lastFailure = NtpClient::Failure::REQUEST;

        void time(const NtpTimeResult &value) { lastTime = value; ++times; }
        void pps(int32_t) { ++pulses; }
        void failure(NtpClient::Failure value) { lastFailure = value; ++failures; }
    };

    NtpClient makeClient(Results &results)
    {
        return NtpClient{
            NtpClient::TimeCallback::create<Results, &Results::time>(results),
            NtpClient::PpsCallback::create<Results, &Results::pps>(results),
            NtpClient::FailureCallback::create<Results, &Results::failure>(results)};
    }

    void deliver(const std::array<uint8_t, 48> &request, const ip_addr_t &source = serverAddress)
    {
        auto *response = new pbuf{};
        response->tot_len = 48;
        response->bytes[0] = 0x24; // NTP v4, server mode
        response->bytes[1] = 1;
        std::memcpy(response->bytes + 24, request.data() + 40, 8);
        const uint32_t seconds = lwip_htonl(2'208'988'800UL + 1'700'000'000UL);
        const uint32_t fraction = lwip_htonl(0x80000000UL);
        std::memcpy(response->bytes + 40, &seconds, 4);
        std::memcpy(response->bytes + 44, &fraction, 4);
        REQUIRE(receiveFn != nullptr);
        receiveFn(receiveArg, &pcb, response, &source, 123);
    }
}

udp_pcb *udp_new_ip_type(int) { return failPcbAllocation ? nullptr : &pcb; }
void udp_recv(udp_pcb *, udp_recv_fn callback, void *arg) { receiveFn = callback; receiveArg = arg; }
void udp_remove(udp_pcb *) {}
err_t udp_sendto(udp_pcb *, pbuf *packet, const ip_addr_t *, uint16_t)
{
    std::memcpy(lastRequest.data(), packet->bytes, lastRequest.size());
    ++sends;
    return ERR_OK;
}
err_t dns_gethostbyname(const char *, ip_addr_t *address, dns_found_callback callback, void *arg)
{
    ++dnsCalls;
    dnsFn = callback;
    dnsArg = arg;
    if (dnsResult == ERR_OK) { *address = serverAddress; }
    return dnsResult;
}
pbuf *pbuf_alloc(int, uint16_t size, int)
{
    auto *packet = new pbuf{};
    packet->tot_len = size;
    return packet;
}
uint8_t pbuf_free(pbuf *packet) { delete packet; return 1; }
err_t pbuf_take(pbuf *packet, const void *data, uint16_t size)
{
    std::memcpy(packet->bytes, data, size);
    return ERR_OK;
}
uint16_t pbuf_copy_partial(const pbuf *packet, void *target, uint16_t size, uint16_t offset)
{
    std::memcpy(target, packet->bytes + offset, size);
    return size;
}

TEST_CASE("NTP timeouts retry and ignore stale or unrelated replies")
{
    resetNetwork();
    Results results;
    auto client = makeClient(results);
    client.setServerName("time.example");
    REQUIRE(client.requestTime());
    REQUIRE(sends == 1);
    const auto previousRequest = lastRequest;

    time_us_64_SET(5'999'999);
    REQUIRE_FALSE(client.requestTime());
    REQUIRE(results.failures == 0);
    time_us_64_SET(6'000'000);
    REQUIRE_FALSE(client.requestTime());
    REQUIRE(results.failures == 1);
    REQUIRE(results.lastFailure == NtpClient::Failure::TIMEOUT);
    REQUIRE_FALSE(client.isPending());

    REQUIRE(client.requestTime());
    REQUIRE(sends == 2);
    REQUIRE(previousRequest != lastRequest);
    time_us_64_SET(6'020'000);
    deliver(previousRequest);
    REQUIRE(client.isPending());
    REQUIRE(results.times == 0);
    deliver(lastRequest, ip_addr_t{0x0a0b0c0d});
    REQUIRE(client.isPending());
    deliver(lastRequest);
    REQUIRE_FALSE(client.isPending());
    REQUIRE(results.times == 1);
    REQUIRE(results.pulses == 1);
    REQUIRE(results.lastTime.epochMs == 1'700'000'000'510ULL);
    REQUIRE(results.lastTime.receivedAtUs == 6'020'000);
}

TEST_CASE("Timed out DNS completion cannot start a stale UDP request")
{
    resetNetwork();
    dnsResult = ERR_INPROGRESS;
    Results results;
    auto client = makeClient(results);
    client.setServerName("time.example");
    REQUIRE(client.requestTime());
    REQUIRE(dnsCalls == 1);
    time_us_64_SET(6'000'000);
    REQUIRE_FALSE(client.requestTime());
    REQUIRE(results.lastFailure == NtpClient::Failure::TIMEOUT);
    REQUIRE(client.isPending()); // lwIP DNS callback is still outstanding
    REQUIRE_FALSE(client.requestTime());
    REQUIRE(dnsCalls == 1);
    dnsFn("time.example", &serverAddress, dnsArg);
    REQUIRE_FALSE(client.isPending());
    REQUIRE(sends == 0);
    dnsResult = ERR_OK;
    REQUIRE(client.requestTime());
    REQUIRE(sends == 1);
    time_us_64_SET(6'020'000);
    deliver(lastRequest);
    REQUIRE(results.times == 1);
}

TEST_CASE("NTP rejects slow replies and recovers after temporary PCB allocation failure")
{
    resetNetwork();
    failPcbAllocation = true;
    Results results;
    auto client = makeClient(results);
    client.setServerName("time.example");
    REQUIRE_FALSE(client.requestTime());
    REQUIRE(results.failures == 1);
    REQUIRE(results.lastFailure == NtpClient::Failure::REQUEST);
    failPcbAllocation = false;
    REQUIRE(client.requestTime());
    time_us_64_SET(1'051'000);
    deliver(lastRequest);
    REQUIRE(results.failures == 2);
    REQUIRE(results.lastFailure == NtpClient::Failure::ROUND_TRIP_TOO_LONG);
    REQUIRE(results.times == 0);
    REQUIRE_FALSE(client.isPending());
    REQUIRE(client.requestTime());
    time_us_64_SET(1'071'000);
    deliver(lastRequest);
    REQUIRE(results.times == 1);
}

TEST_CASE("A slow DNS lookup gives the UDP response its own timeout")
{
    resetNetwork();
    dnsResult = ERR_INPROGRESS;
    Results results;
    auto client = makeClient(results);
    client.setServerName("time.example");
    REQUIRE(client.requestTime());
    time_us_64_SET(5'900'000);
    dnsFn("time.example", &serverAddress, dnsArg);
    REQUIRE(sends == 1);
    time_us_64_SET(6'000'000);
    REQUIRE_FALSE(client.requestTime());
    REQUIRE(results.failures == 0);
    REQUIRE(client.isPending());
    // This slow packet is rejected for accuracy, not for the DNS duration.
    deliver(lastRequest);
    REQUIRE(results.lastFailure == NtpClient::Failure::ROUND_TRIP_TOO_LONG);
}

TEST_CASE("NTP request timeout works across a 32-bit monotonic clock wrap")
{
    resetNetwork();
    time_us_64_SET(0xffff'0000ULL);
    Results results;
    auto client = makeClient(results);
    client.setServerName("time.example");
    REQUIRE(client.requestTime());
    time_us_64_SET(0xffff'0000ULL + 5'000'000ULL);
    REQUIRE_FALSE(client.requestTime());
    REQUIRE(results.failures == 1);
    REQUIRE(results.lastFailure == NtpClient::Failure::TIMEOUT);
    REQUIRE_FALSE(client.isPending());
}
