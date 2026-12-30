#include <cmath>
#include <cstdio>
#include <cstring>
#include <etl/bit_stream.h>

#include "ace/debug.hpp"
#include "ace/semaphoreguard.hpp"
#include "ace/spinlockguard.hpp"
#include "../adsbdecoder.hpp"
#include "../errorCorrect.hpp"

namespace
{
    constexpr bool classifyModeS = true;
    // Combined closure for two aircraft at 250 kt or 2,000 ft/min each, rounded up.
    constexpr float horizontalFloorMps = 258.0f;
    constexpr float verticalFloorMps = 21.0f;
    constexpr float horizontalMarginMps = 50.0f * KN_TO_MS;
    constexpr float verticalMarginMps = 1'000.0f * FTPMIN_TO_MS;

    bool freshOwnship(uint32_t timestamp)
    {
        const uint32_t now = CoreUtils::timeUs32();
        return timestamp && now - timestamp <= GATAS::OwnshipState::OWNSHIP_POSITION_MAX_AGE_US;
    }

    // MB has no explicit BDS code. Reject inconsistent status/data pairs and
    // reserved fields, but even a plausible 4,0 reply remains unverified.
    etl::optional<uint16_t> commBSetting(const uint8_t *mb)
    {
        etl::bit_stream_reader bits(mb, 7, etl::endian::big);
        const auto consistent = [&](uint8_t width)
        {
            const bool available = bits.read_unchecked<bool>();
            const auto value = bits.read_unchecked<uint16_t>(width);
            return available || value == 0;
        };
        if (!consistent(12) || !consistent(12) || !bits.read_unchecked<bool>())
        {
            return etl::nullopt;
        }
        const auto pressure = bits.read_unchecked<uint16_t>(12);
        if (pressure < 1000 || pressure > 3000 || bits.read_unchecked<uint8_t>(8) != 0 ||
            !consistent(3) || bits.read_unchecked<uint8_t>(2) != 0 || !consistent(2))
        {
            return etl::nullopt;
        }
        return static_cast<uint16_t>(8000 + pressure);
    }
}

GATAS::PostConstruct ADSBDecoder::postConstruct()
{
    mutex = xSemaphoreCreateMutex();
    if (mutex == nullptr)
    {
        return GATAS::PostConstruct::MUTEX_ERROR;
    }
    GATAS_REGISTER_MUTEX(mutex, "ADSBDecoder_mutex");
    GATAS_INFO("1090 MHz whole preamble: %s", classifyModeS ? "MODE_S" : "DF17 tracking");
    mode_s_init(&state);
    state.fix_errors = false;
    ignoredAirplanes.clear();
    adsbDataCollector.clear();
    return GATAS::PostConstruct::OK;
}

void ADSBDecoder::start()
{
    getBus().subscribe(*this);
};

void ADSBDecoder::getConfiguration(const Configuration &config)
{
    const auto aircraft = config.gaTasConfig().conspicuity;
    const auto address = aircraft.addressType == GATAS::AddressType::ICAO && !aircraft.groundStation &&
                         aircraft.icaoAddress < 0xffffff ? aircraft.icaoAddress : 0U;
    ownIcao = address;
    // 3,000 ft is 914.4 m; round up to preserve the minimum in whole metres.
    constexpr int32_t minimumAltitudeFilterMetres = 915;
    filterAbove = etl::max(minimumAltitudeFilterMetres, config.valueByPath(minimumAltitudeFilterMetres, NAME, "filterAbove"));
    filterBelow = etl::max(minimumAltitudeFilterMetres, config.valueByPath(minimumAltitudeFilterMetres, NAME, "filterBelow"));
    ignoredAirplanes.clear();
}

void ADSBDecoder::on_receive(const GATAS::ConfigUpdatedMsg &msg)
{
    if (msg.moduleName == Configuration::NAME || msg.moduleName == ADSBDecoder::NAME)
    {
        if (auto guard = SemaphoreGuard(100, mutex))
        {
            getConfiguration(msg.config);
        }
    }
}

void ADSBDecoder::on_receive(const GATAS::RadioRxMsg &msg)
{
    processAdsbData(msg);
}

void ADSBDecoder::on_receive(const GATAS::RadioRxManchesterMsg &msg)
{
    if (msg.protocol != GATAS::ConspicuityProtocol::ADSB || msg.ingress != GATAS::TrafficIngress::Transceiver)
    {
        processAdsbData(msg, msg.errorSpan(), msg.df17PrefixRestored, msg.df17EarlyLastBit, msg.df17EarlyLastBitError);
        return;
    }
    const auto start = CoreUtils::timeUs32Raw();
    processAdsbData(msg, msg.errorSpan(), msg.df17PrefixRestored, msg.df17EarlyLastBit, msg.df17EarlyLastBitError);
    const uint32_t elapsed = CoreUtils::timeUs32Raw() - start;
    SpinlockGuard guard(CoreUtils::sharedSpinLock());
    modeS.decodeUs += elapsed;
    modeS.maxDecodeUs = etl::max(modeS.maxDecodeUs, elapsed);
}

void ADSBDecoder::ownAltitude(int32_t feet)
{
    // The reply carries pressure altitude only. Use a recent GNSS height so a stale fix cannot skew the offset.
    const auto fix = ownshipState.location.load();
    if (feet != MODE_S_INVALID_ALTITUDE && freshOwnship(fix.timestamp))
    {
        ownshipState.setPressureOffset(feet * FT_TO_M - fix.ellipseHeight, GATAS::PressureSource::ADSBOwnship);
        getBus().receive(GATAS::BarometricPressureMsg{});
    }
}

void ADSBDecoder::processAdsbData(const GATAS::RadioRxMsgBase &msg, etl::span<const uint8_t> errors, bool df17PrefixRestored, bool earlyLastBit, bool earlyLastBitError)
{
    ++statistics.framesReceived;
    statistics.transceiverFramesReceived += msg.ingress == GATAS::TrafficIngress::Transceiver;
    struct FrameAccounting
    {
        uint32_t &processed;
        uint32_t &dropped;
        bool completed = false;

        void markProcessed()
        {
            ++processed;
            completed = true;
        }

        ~FrameAccounting()
        {
            if (!completed)
            {
                ++dropped;
            }
        }
    } accounting{statistics.framesProcessed, statistics.framesDropped};

    const auto *data = msg.frame.get();
    const auto length = msg.lengthBytes;
    if (msg.protocol != GATAS::ConspicuityProtocol::ADSB || data == nullptr ||
        (length != 7 && length != GATAS::MAX_MODE_S_MESSAGE_LENGTH))
    {
        return;
    }

    const bool radio = msg.ingress == GATAS::TrafficIngress::Transceiver && errors.size() == length;
    uint8_t earlyFrame[GATAS::MAX_MODE_S_MESSAGE_LENGTH];
    uint8_t earlyErrors[GATAS::MAX_MODE_S_MESSAGE_LENGTH];
    const uint8_t captureStart = (data[0] >> 2) & 7;
    if (df17PrefixRestored && length == sizeof(earlyFrame) && errors.size() == length &&
        (captureStart == 1 || captureStart == 2))
    {
        // Some LR2021 captures begin one bit early. Only select the alternate
        // alignment when its reconstructed DF17 has a valid CRC after correction.
        for (size_t i = 0; i < length; ++i)
        {
            earlyFrame[i] = static_cast<uint8_t>((data[i] << 1) | (i + 1 < length ? data[i + 1] >> 7 : 0));
            earlyErrors[i] = static_cast<uint8_t>((errors[i] << 1) | (i + 1 < length ? errors[i + 1] >> 7 : 0));
        }
        earlyFrame[length - 1] |= earlyLastBit;
        earlyErrors[length - 1] |= earlyLastBitError;
        earlyFrame[0] = static_cast<uint8_t>(0x80 | (earlyFrame[0] & 0x3f));
        earlyErrors[0] &= 0x3f;
        uint8_t normalProbe[GATAS::MAX_MODE_S_MESSAGE_LENGTH];
        uint8_t earlyProbe[GATAS::MAX_MODE_S_MESSAGE_LENGTH];
        std::memcpy(normalProbe, data, length);
        std::memcpy(earlyProbe, earlyFrame, length);
        if ((earlyFrame[0] >> 3) == 17 &&
            ADSB::Correct({normalProbe, length}, errors) < 0 &&
            ADSB::Correct({earlyProbe, length}, {earlyErrors, length}) >= 0)
        {
            data = earlyFrame;
            errors = {earlyErrors, length};
        }
    }
    int8_t repair = -1;
    // Only flagged bits can be corrected. Keep candidates with a damaged DF field.
    uint8_t correctedData[GATAS::MAX_MODE_S_MESSAGE_LENGTH];
    const uint8_t differingBits = (data[0] ^ (17u << 3)) & 0xf8;
    if (length == sizeof(correctedData) && !errors.empty() && (differingBits & ~errors[0]) == 0)
    {
        std::memcpy(correctedData, data, length);
        repair = ADSB::Correct(etl::span<uint8_t>(correctedData, length), errors);
        if (repair > 0)
        {
            ++statistics.correctedFrames;
            data = correctedData;
        }
    }

    // A fixed capture always spans 112 bits. For short replies the second
    // half is unrelated RF energy. Only CRC-confirmed DF17 repair may
    // override an unreliable header. Never correct address-parity replies.
    const uint8_t df = data[0] >> 3;
    if (radio && classifyModeS)
    {
        const size_t bytes = df < 16 ? 7 : 14;
        const bool badHeader = (errors[0] & 0xf8) != 0 && repair < 0;
        const bool truncated = length < bytes;
        bool damaged = false;
        for (size_t i = 0; i < length && i < bytes; ++i)
        {
            damaged |= errors[i] != 0;
        }
        // DF4/20 carry address parity, not a plain CRC. Only accept the
        // configured ICAO and AC13 feet with Q=1 (the supported libmodes form).
        if (!damaged && !truncated && (df == 4 || df == 20) && (data[3] & 0x50) == 0x10)
        {
            const auto own = ownIcao;
            if (own && ADSB::packetSyndrome({data, bytes}) == own)
            {
                mode_s_msg reply{};
                reply.msgtype = df;
                std::memcpy(reply.msg, data, bytes);
                mode_s_decode_phase2(&state, &reply);
                ownAltitude(reply.altitude);
            }
        }
        const auto setting = !damaged && !truncated && (df == 20 || df == 21)
                                 ? commBSetting(data + 4)
                                 : etl::optional<uint16_t>{};
        const bool clean11 = df == 11 && !damaged && ADSB::packetSyndrome({data, 7}) == 0;
        SpinlockGuard guard(CoreUtils::sharedSpinLock());
        if (damaged)
        {
            ++modeS.manchesterErrors;
        }
        if (badHeader || truncated)
        {
            modeS.truncated += !badHeader && truncated;
            return;
        }
        if (df != 17)
        {
            ++statistics.nonDf17;
            if (damaged)
            {
                return;
            }
            switch (df)
            {
            case 0:
            case 4:
            case 5:
            case 11:
            case 16:
            case 18:
            case 19:
            case 20:
            case 21:
            case 24:
                ++modeS.unverified;
                break;
            default:
                ++modeS.unsupported;
                return;
            }
            if (setting)
            {
                modeS.commB = {modeS.commB.count + 1, *setting};
            }
            if (clean11)
            {
                ++modeS.zeroParity11;
                std::memcpy(modeS.last11, data, 7);
            }
        }
        ++modeS.df[df];
        ++(bytes == 7 ? modeS.shortFrames : modeS.longFrames);
        if (df != 17)
        {
            accounting.markProcessed();
            return;
        }
    }

    // Other Mode S formats can use overlaid parity and would inflate CRC errors.
    if ((data[0] >> 3) != 17)
    {
        ++statistics.nonDf17;
        return;
    }
    if (length != GATAS::MAX_MODE_S_MESSAGE_LENGTH)
    {
        return;
    }

    mode_s_msg mm;
    // Correct returns zero only for an unchanged CRC-valid frame.
    // Recheck repairs and all frames that skipped or failed correction.
    mode_s_decode_phase1(&state, &mm, data, repair != 0);
    const bool clean = mm.crcok && repair <= 0 && etl::all_of(errors.begin(), errors.end(),
        [](uint8_t mask) { return mask == 0; });
    const bool tc29 = mm.crcok && data[4] >> 1 == ((29 << 2) | 1);
    uint16_t setting = 0;
    if (tc29 && clean)
    {
        const uint16_t raw = ((data[6] & 15) << 5) | (data[7] >> 3);
        setting = raw ? 8000 + (raw - 1) * 8 : 0;
    }
    if (radio)
    {
        SpinlockGuard guard(CoreUtils::sharedSpinLock());
        if (mm.crcok)
        {
            if (classifyModeS && setting)
            {
                modeS.targetState = {modeS.targetState.count + 1, setting};
            }
            ++modeS.valid17;
            modeS.corrected17 += repair > 0;
            if (repair <= 0)
            {
                std::memcpy(modeS.last17, data, 14);
            }
        }
        else
        {
            ++modeS.invalid17;
        }
    }
    if (!mm.crcok)
    {
        statistics.crcErrors += 1;
        return;
    }

    if (auto guard = SemaphoreGuard(10, mutex))
    {
        if (mm.aa && mm.aa == ownIcao)
        {
            return;
        }
        auto usTime = CoreUtils::monotonic();
        const auto ignoreTime = CoreUtils::timeUs32Raw();
        auto positionTime = CoreUtils::timeUs32();
        if (ignoredAirplanes.contains(mm.aa, ignoreTime))
        {
            statistics.totalMsgIgnored += 1;
            return;
        }

        if (!adsbDataCollector.prepareIngress(mm.aa, msg.ingress, usTime))
        {
            return;
        }

        if (!adsbDataCollector.start(mm.aa, usTime))
        {
            statistics.knownAircraftFull += 1;
            return;
        }

        mode_s_decode_phase2(&state, &mm);
        adsbDataCollector.current().positionIngress = msg.ingress;

        /**
         * https://mode-s.org/decode/content/ads-b/1-basics.html
         */
        if (mm.metype >= 1 && mm.metype <= 4)
        {
            adsbDataCollector.updateCallsign(mm.flight, getAircraftCategory(mm.metype, mm.mesub));
        }
        else if (mm.metype == 0 || (mm.metype >= 9 && mm.metype <= 18) || (mm.metype >= 20 && mm.metype <= 22))
        {
            // Type 0 can supply altitude without a horizontal position.
            if (mm.metype != 0)
            {
                adsbDataCollector.current().pressureAlt = adsbDataCollector.pressureAltitudeAt(usTime);
                // Dump1090 AVR frames carry no signal-strength measurement.
                const int16_t positionRssiDbm = msg.ingress == GATAS::TrafficIngress::Dump1090 ? INT16_MIN : msg.rssidBm;
                if (mm.fflag)
                {
                    adsbDataCollector.updateRawOdd(mm.raw_latitude, mm.raw_longitude, positionRssiDbm);
                }
                else
                {
                    adsbDataCollector.updateRawEven(mm.raw_latitude, mm.raw_longitude, positionRssiDbm);
                }
            }

            if (mm.altitude != MODE_S_INVALID_ALTITUDE)
            {
                const auto metres = static_cast<int32_t>(mm.altitude * FT_TO_M);
                if (mm.metype >= 20)
                {
                    adsbDataCollector.updateGnssAltitude(metres);
                }
                else
                {
                    adsbDataCollector.updatePressureAltitude(metres);
                }
            }

        }
        else if (mm.metype == 19 && mm.mesub >= 1 && mm.mesub <= 4)
        {
            auto &difference = adsbDataCollector.current().gnssMinusBaroMetres;
            if (!clean || mm.gnssMinusBaroFeet == INT16_MIN)
            {
                difference.reset();
            }
            else
            {
                difference = static_cast<int16_t>(mm.gnssMinusBaroFeet * FT_TO_M);
            }
            if (mm.vert_rate != 0)
            {
                const int32_t rateFpm = (mm.vert_rate - 1) * 64;
                adsbDataCollector.current().verticalRateFpm = mm.vert_rate_sign ? -rateFpm : rateFpm;
            }
            // Only ground-vector reports supply true ground track.
            if ((mm.mesub == 1 || mm.mesub == 2) && mm.velocity != MODE_S_INVALID_GROUND_SPEED)
            {
                adsbDataCollector.updateVelocityHeading(mm.velocity, mm.heading);
            }
        }

        if (adsbDataCollector.positionUpdatedAndValid())
        {
            statistics.totalMsgReceived += 1;
            auto &current = adsbDataCollector.current();
            auto ownship = ownshipState.location.load();
            auto fromOwn = CoreUtils::getDistanceRelNorthRelEastInt(ownship.lat, ownship.lon, current.lat, current.lon);

            const auto ellipseHeight = current.ellipseHeight();
            // Altitude filtering + Radius filtering
            // to prevent aircraft taking up resources that are not a factor.
            const uint32_t radius = filterRadius;
            const bool distanceRejected = fromOwn.distance > radius;
            const int64_t heightDifference = static_cast<int64_t>(ellipseHeight) - ownship.ellipseHeight;
            const int64_t altitudeOutside = heightDifference > filterAbove ? heightDifference - filterAbove :
                (heightDifference < -static_cast<int64_t>(filterBelow) ? -heightDifference - filterBelow : 0);
            if (altitudeOutside > 0 || distanceRejected)
            {
                statistics.totalMsgIgnored += 1;
                // Assume at least 500 kt / 4,000 ft/min combined closure. Sum speed
                // magnitudes to allow for turns and add room for acceleration.
                uint32_t distanceUs = 0;
                uint32_t altitudeUs = 0;
                if (distanceRejected)
                {
                    const float closing = ownship.groundSpeed + current.velocity * KN_TO_MS + horizontalMarginMps;
                    distanceUs = filterCacheDurationUs(fromOwn.distance - radius,
                        static_cast<uint32_t>(ceilf(fmaxf(horizontalFloorMps, closing))), 120);
                }
                if (altitudeOutside > 0)
                {
                    const float closing = fabsf(ownship.verticalSpeed) + fabsf(current.verticalRateFpm * FTPMIN_TO_MS) + verticalMarginMps;
                    const auto outside = static_cast<uint32_t>(etl::min<int64_t>(altitudeOutside, UINT32_MAX));
                    altitudeUs = filterCacheDurationUs(outside, static_cast<uint32_t>(ceilf(fmaxf(verticalFloorMps, closing))), 60);
                }
                // Both filters must pass. Use the current radius at the next evaluation.
                if (!ignoredAirplanes.insert(mm.aa, ignoreTime, etl::max(distanceUs, altitudeUs)))
                {
                    statistics.ignoredAircraftFull += 1;
                }

                current.markForEviction();
                return;
            }

            // printf("Received  t:%06ld a:%06lX gnsAlt:%ldm gnsAlt:%0.2fft\n", usTime / 1'000'000, current.icao, current.ellipseHeight, current.ellipseHeight * M_TO_FT);
            GATAS::AircraftPositionInfo position{
                positionTime - ADSBDECODER_US_DELAY_SERIAL_AND_OVERHEAD,
                current.callSign,
                mm.aa,
                GATAS::AddressType::ICAO,
                current.positionIngress,
                GATAS::ConspicuityProtocol::ADSB,
                current.category,
                false,                           // ADSB does not have privacy
                false,                           // No privacy
                true,
                current.lat,
                current.lon,
                ellipseHeight,
                current.verticalRateFpm * FTPMIN_TO_MS,
                (float)current.velocity * KN_TO_MS,
                static_cast<int16_t>(current.heading),
                0.0f,
                fromOwn.distance,
                current.squawk,
                adsbDataCollector.pressureAltitudeAt(usTime)};
            if (current.positionIngress == GATAS::TrafficIngress::Transceiver && current.gnssMinusBaroMetres)
            {
                position.adsbPressureOffset = -*current.gnssMinusBaroMetres;
            }
            getBus().receive(GATAS::IngressAircraftPositionMsg{position, current.positionRssiDbm});
        }
        accounting.markProcessed();
    }
    else
    {
        statistics.msgMissed += 1;
    }
}

uint32_t ADSBDecoder::filterCacheDurationUs(uint32_t distanceOutsideMetres, uint32_t closingMetresPerSecond, uint32_t maxSeconds)
{
    constexpr uint32_t receptionMarginSeconds = 15;
    const uint32_t crossingSeconds = distanceOutsideMetres / closingMetresPerSecond;
    if (crossingSeconds <= receptionMarginSeconds)
    {
        return 0;
    }
    return etl::min(crossingSeconds - receptionMarginSeconds, maxSeconds) * 1'000'000U;
}

bool ADSBDecoder::outOfAltitudeRange(const GATAS::OwnshipPositionInfo &opi, int32_t otherellipseHeight)
{
    return (otherellipseHeight - opi.ellipseHeight) > filterAbove || (opi.ellipseHeight - otherellipseHeight) > filterBelow;
}

void ADSBDecoder::on_receive(const GATAS::Every5SecMsg &msg)
{
    (void)msg;
    if (auto guard = SemaphoreGuaronce exd(10, mutex))
    {
        auto usTime = CoreUtils::monotonic();
        ignoredAirplanes.evictOldEntries(CoreUtils::timeUs32Raw());
        adsbDataCollector.evictOldEntries(usTime);
    }
}

void ADSBDecoder::on_receive(const GATAS::AdapativeRadiusMsg &msg)
{
    filterRadius = msg.radius;
}

void ADSBDecoder::getData(etl::string_stream &stream, const etl::string_view path) const
{
    if (path == "/api/ADSBDecoder/modes.json")
    {
        modeSData(stream);
        return;
    }
    stream << "{";
    stream << "\"framesReceived:k\":" << statistics.framesReceived;
    stream << ",\"transceiverFramesReceived:k\":" << statistics.transceiverFramesReceived;
    stream << ",\"framesProcessed:k\":" << statistics.framesProcessed;
    stream << ",\"framesDropped:k\":" << statistics.framesDropped;
    stream << ",\"crcErrors\":" << statistics.crcErrors;
    stream << ",\"nonDf17\":" << statistics.nonDf17;
    stream << ",\"correctedFrames\":" << statistics.correctedFrames;
    stream << ",\"adsbDataCollectorSize\":" << adsbDataCollector.size();
    stream << ",\"adsbDataCollectorFull\":" << statistics.knownAircraftFull;
    stream << ",\"ignoredAircraftSize\":" << ignoredAirplanes.size();
    stream << ",\"ignoredAircraftFull\":" << statistics.ignoredAircraftFull;
    stream << ",\"totalMsgReceived:k\":" << statistics.totalMsgReceived;
    stream << ",\"totalMsgIgnored:k\":" << statistics.totalMsgIgnored;
    stream << ",\"msgMissed:k\":" << statistics.msgMissed;
    stream << ",\"filterRadius:mi\":" << filterRadius;
    stream << ",\"modeS\":";
    modeSData(stream);
    stream << "}";
}

GATAS::AircraftCategory ADSBDecoder::getAircraftCategory(uint8_t typeCode, uint8_t category)
{
    using AC = GATAS::AircraftCategory;
    // DO-260B identification type codes 2, 3 and 4 select sets C, B and A.
    // B4 groups ultralights, hang gliders and paragliders under GDL90 emitter 12.
    static constexpr AC::enum_type categories[][8] = {
        {AC::UNKNOWN, AC::SURFACE_EMERGENCY_VEHICLE, AC::SURFACE_VEHICLE, AC::POINT_OBSTACLE,
         AC::CLUSTER_OBSTACLE, AC::LINE_OBSTACLE, AC::UNKNOWN, AC::UNKNOWN},
        {AC::UNKNOWN, AC::GLIDER, AC::LIGHT_THAN_AIR, AC::SKY_DIVER,
         AC::ULTRA_LIGHT_FIXED_WING, AC::UNKNOWN, AC::UN_MANNED, AC::SPACE_VEHICLE},
        {AC::UNKNOWN, AC::LIGHT, AC::SMALL, AC::LARGE,
         AC::HIGH_VORTEX, AC::HEAVY_ICAO, AC::AEROBATIC, AC::ROTORCRAFT}
    };
    if (typeCode < 2 || typeCode > 4 || category > 7)
    {
        return AC::UNKNOWN;
    }
    return categories[typeCode - 2][category];
}

void ADSBDecoder::modeSData(etl::string_stream &stream) const
{
    ModeSStats snapshot;
    {
        SpinlockGuard guard(CoreUtils::sharedSpinLock());
        snapshot = modeS;
    }
    stream << "{\"mode\":\"" << (classifyModeS ? "MODE_S" : "DF17") << "\"";
#if configGENERATE_RUN_TIME_STATS == 1
    stream << ",\"uptimeUs\":" << CoreUtils::timeUs32Raw() << ",\"idleUs\":" << ulTaskGetIdleRunTimeCounter();
#endif
    stream << ",\"decodeUs\":" << snapshot.decodeUs << ",\"maxDecodeUs\":" << snapshot.maxDecodeUs;
    stream << ",\"heapFree\":" << CoreUtils::getFreeHeap() << ",\"pool32Used\":" << getGlobalPool().blocksUsed<0>();
    stream << ",\"adsbSettings\":" << snapshot.targetState.count << ",\"commBCandidates\":" << snapshot.commB.count;
    stream << ",\"short\":" << snapshot.shortFrames << ",\"long\":" << snapshot.longFrames;
    stream << ",\"manchesterErrors\":" << snapshot.manchesterErrors << ",\"truncated\":" << snapshot.truncated;
    stream << ",\"unsupported\":" << snapshot.unsupported << ",\"unverified\":" << snapshot.unverified;
    stream << ",\"valid17\":" << snapshot.valid17 << ",\"invalid17\":" << snapshot.invalid17;
    stream << ",\"corrected17\":" << snapshot.corrected17 << ",\"zeroParity11\":" << snapshot.zeroParity11;
    stream << ",\"df\":[";
    for (size_t i = 0; i < 32; ++i)
    {
        stream << (i ? "," : "") << snapshot.df[i];
    }
    const auto hex = [&](const auto &frame)
    {
        constexpr char digits[] = "0123456789abcdef";
        for (uint8_t byte : frame)
        {
            const char pair[] = {digits[byte >> 4], digits[byte & 15], 0};
            stream << pair;
        }
    };
    stream << "],\"last11\":\"";
    hex(snapshot.last11);
    stream << "\",\"last17\":\"";
    hex(snapshot.last17);
    stream << "\"}";
}
