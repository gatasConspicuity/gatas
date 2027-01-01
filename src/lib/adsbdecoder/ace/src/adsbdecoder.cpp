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

// Allocate the decoder mutex and initialise libmodes and both aircraft caches.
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

// Subscribe after construction so incoming frames see initialised state.
void ADSBDecoder::start()
{
    getBus().subscribe(*this);
};

// Load the active aircraft ICAO and altitude limits, then clear cached rejections.
void ADSBDecoder::getConfiguration(const Configuration &config)
{
    const auto aircraft = config.gaTasConfig().conspicuity;
    // Only if we teh ownship is ICAO
    ownIcao= aircraft.addressType == GATAS::AddressType::ICAO && !aircraft.groundStation &&
                         aircraft.icaoAddress < 0xffffff ? aircraft.icaoAddress : 0U;
    // 3,000 ft is 914.4 m; round up to preserve the minimum in whole metres.
    constexpr int32_t minimumAltitudeFilterMetres = 915;
    filterAbove = etl::max(minimumAltitudeFilterMetres, config.valueByPath(minimumAltitudeFilterMetres, NAME, "filterAbove"));
    filterBelow = etl::max(minimumAltitudeFilterMetres, config.valueByPath(minimumAltitudeFilterMetres, NAME, "filterBelow"));
    ignoredAirplanes.clear();
}

// Refresh settings when the active configuration or ADS-B settings change.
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

// Accept ADS-B frames supplied without Manchester error flags.
void ADSBDecoder::on_receive(const GATAS::RadioRxMsg &msg)
{
    if (msg.protocol == GATAS::ConspicuityProtocol::ADSB)
    {
        processAdsbData(msg);
    }
}

// Route ADS-B frames by ingress. Only transceiver frames carry alignment flags and contribute to radio timing.
void ADSBDecoder::on_receive(const GATAS::RadioRxManchesterMsg &msg)
{
    if (msg.protocol != GATAS::ConspicuityProtocol::ADSB)
    {
        return;
    }

    switch (msg.ingress)
    {
    case GATAS::TrafficIngress::Dump1090:
        processAdsbData(msg, msg.errorSpan());
        return;
    case GATAS::TrafficIngress::Transceiver:
    {
        const auto start = CoreUtils::timeUs32Raw();
        processAdsbData(msg, msg.errorSpan(), msg.df17PrefixRestored, msg.df17EarlyLastBit, msg.df17EarlyLastBitError);
        const uint32_t elapsed = CoreUtils::timeUs32Raw() - start;
        modeS.decodeUs += elapsed;
        modeS.maxDecodeUs = etl::max(modeS.maxDecodeUs, elapsed);
        return;
    }
    default:
        return;
    }
}

// Update the ownship pressure offset from a transponder report and a fresh GPS fix.
bool ADSBDecoder::ownAltitude(int32_t feet)
{
    const auto fix = ownshipState.location.load();
    if (feet == MODE_S_INVALID_ALTITUDE || !fix.ownshipValid())
    {
        return false;
    }
    ownshipState.setPressureOffset(feet * FT_TO_M - fix.ellipseHeight, GATAS::PressureSource::ADSBOwnship);
    getBus().receive(GATAS::BarometricPressureMsg{});
    return true;
}

namespace
{
    struct FrameCheck
    {
        int8_t repair; // Zero for valid DF17, positive for repaired bits, -1 otherwise.
        bool damaged;
        bool badHeader;
    };

    // Check the Manchester mask once for classification and DF17 validation.
    FrameCheck checkFrame(const uint8_t *data, size_t length, etl::span<const uint8_t> errors, uint8_t *corrected)
    {
        // A flagged DF bit can make a full DF17 look like a short reply.
        const uint8_t differingBits = (data[0] ^ (17u << 3)) & 0xf8;
        const uint8_t headerErrors = errors.empty() ? 0 : errors[0] & 0xf8;
        const bool df17Candidate = length == GATAS::MAX_MODE_S_MESSAGE_LENGTH && (differingBits & ~headerErrors) == 0;
        if (!df17Candidate && (data[0] >> 3) < 16 && errors.size() > 7)
        {
            // The trailing half of a short LR2021 reply is unrelated RF energy.
            errors = errors.first(7);
        }
        const bool damaged = etl::any_of(errors.begin(), errors.end(), [](uint8_t mask) { return mask != 0; });
        int8_t repair = -1;
        if (df17Candidate && damaged)
        {
            std::memcpy(corrected, data, length);
            repair = ADSB::Correct({corrected, length}, errors);
        }
        else if (df17Candidate && ADSB::packetSyndrome({data, length}) == 0)
        {
            repair = 0;
        }
        return {repair, damaged, headerErrors != 0 && repair < 0};
    }

    // Some LR2021 captures start one bit early. Restore the consumed DF17
    // prefix and let the caller validate the alternate alignment by CRC.
    void realignEarlyDf17(const uint8_t *data, etl::span<const uint8_t> errors,
                          bool lastBit, bool lastBitError, uint8_t *aligned, uint8_t *alignedErrors)
    {
        for (size_t i = 0; i + 1 < errors.size(); ++i)
        {
            aligned[i] = static_cast<uint8_t>((data[i] << 1) | (data[i + 1] >> 7));
            alignedErrors[i] = static_cast<uint8_t>((errors[i] << 1) | (errors[i + 1] >> 7));
        }
        const size_t last = errors.size() - 1;
        aligned[last] = static_cast<uint8_t>((data[last] << 1) | lastBit);
        alignedErrors[last] = static_cast<uint8_t>((errors[last] << 1) | lastBitError);
        aligned[0] = static_cast<uint8_t>(0x80 | (aligned[0] & 0x3f));
        alignedErrors[0] &= 0x3f;
    }
}

// Classify transceiver captures by downlink format. Handle Mode S diagnostics and ownship replies here, then pass DF17 on for tracking.
ADSBDecoder::ModeSFrameResult ADSBDecoder::classifyRadioFrame(
    const uint8_t *data, size_t length, bool damaged, bool badHeader)
{
    const uint8_t df = data[0] >> 3;
    const size_t bytes = df < 16 ? 7 : 14;
    const bool truncated = length < bytes;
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
        return ModeSFrameResult::Dropped;
    }
    if (df != 17)
    {
        ++statistics.nonDf17;
        if (damaged)
        {
            return ModeSFrameResult::Dropped;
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
            return ModeSFrameResult::Dropped;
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
    return df == 17 ? ModeSFrameResult::Adsb : ModeSFrameResult::Processed;
}

// Record DF17 CRC results, repairs, and pressure-setting diagnostics for transceiver frames.
void ADSBDecoder::recordRadioDf17(const uint8_t *data, bool crcValid, bool clean, int8_t repair)
{
    const bool tc29 = crcValid && data[4] >> 1 == ((29 << 2) | 1);
    uint16_t setting = 0;
    if (tc29 && clean)
    {
        const uint16_t raw = ((data[6] & 15) << 5) | (data[7] >> 3);
        setting = raw ? 8000 + (raw - 1) * 8 : 0;
    }
    SpinlockGuard guard(CoreUtils::sharedSpinLock());
    if (crcValid)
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

// Validate the frame, try repair or realignment if needed, and route it to diagnostics or tracking.
void ADSBDecoder::processAdsbData(const GATAS::RadioRxMsgBase &msg, etl::span<const uint8_t> errors, bool df17PrefixRestored, bool earlyLastBit, bool earlyLastBitError)
{
    ++statistics.framesReceived;
    statistics.transceiverFramesReceived += msg.ingress == GATAS::TrafficIngress::Transceiver;
    struct FrameAccounting
    {
        uint32_t &processed;
        uint32_t &dropped;
        bool completed = false;

        // Mark frames that reached diagnostics or aircraft processing.
        void markProcessed()
        {
            ++processed;
            completed = true;
        }

        // Count early returns as dropped unless the frame was marked processed.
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
    if (data == nullptr ||
        (length != 7 && length != GATAS::MAX_MODE_S_MESSAGE_LENGTH))
    {
        return;
    }

    const bool radio = msg.ingress == GATAS::TrafficIngress::Transceiver && errors.size() == length;
    uint8_t corrected[GATAS::MAX_MODE_S_MESSAGE_LENGTH];
    auto check = checkFrame(data, length, errors, corrected);

    uint8_t aligned[GATAS::MAX_MODE_S_MESSAGE_LENGTH];
    uint8_t alignedErrors[GATAS::MAX_MODE_S_MESSAGE_LENGTH];
    const uint8_t captureStart = (data[0] >> 2) & 7;
    if (check.repair < 0 && df17PrefixRestored && length == sizeof(aligned) &&
        errors.size() == length && (captureStart == 1 || captureStart == 2))
    {
        realignEarlyDf17(data, errors, earlyLastBit, earlyLastBitError, aligned, alignedErrors);
        if ((aligned[0] >> 3) == 17)
        {
            const auto candidate = checkFrame(aligned, length, {alignedErrors, length}, corrected);
            if (candidate.repair >= 0)
            {
                data = aligned;
                check = candidate;
            }
        }
    }
    if (check.repair > 0)
    {
        ++statistics.correctedFrames;
        data = corrected;
    }

    if (radio && classifyModeS)
    {
        const auto result = classifyRadioFrame(data, length, check.damaged, check.badHeader);
        if (result != ModeSFrameResult::Adsb)
        {
            if (result == ModeSFrameResult::Processed)
            {
                accounting.markProcessed();
            }
            return;
        }
    }
    else if ((data[0] >> 3) != 17)
    {
        // Address-parity Mode S formats cannot use the DF17 checksum test.
        ++statistics.nonDf17;
        return;
    }
    if (length != GATAS::MAX_MODE_S_MESSAGE_LENGTH)
    {
        return;
    }

    const bool clean = check.repair == 0 && !check.damaged;
    if (radio)
    {
        recordRadioDf17(data, check.repair >= 0, clean, check.repair);
    }
    if (check.repair < 0)
    {
        ++statistics.crcErrors;
        return;
    }

    if (decodeTrackFrame(msg, data, clean))
    {
        accounting.markProcessed();
    }
}

// Check the validated ICAO against the ignore cache before calling libmodes and updating the aircraft collector.
bool ADSBDecoder::decodeTrackFrame(const GATAS::RadioRxMsgBase &msg, const uint8_t *data, bool clean)
{
    auto guard = SemaphoreGuard(10, mutex);
    if (!guard)
    {
        statistics.msgMissed += 1;
        return false;
    }

    // The validated bytes already contain the ICAO. Skip libmodes and collector
    // work for aircraft whose ignore interval is still active.
    const GATAS::AircraftAddress address = (static_cast<uint32_t>(data[1]) << 16) |
                                           (static_cast<uint32_t>(data[2]) << 8) | data[3];
    if (address && address == ownIcao)
    {
        // TC9–18 carry barometric altitude. Use clean local broadcasts for
        // ownship pressure and keep this address out of the traffic collector.
        const uint8_t typeCode = data[4] >> 3;
        if (!clean || msg.ingress != GATAS::TrafficIngress::Transceiver || typeCode < 9 || typeCode > 18)
        {
            return false;
        }
        mode_s_msg report;
        mode_s_decode_phase1(&state, &report, data, false);
        mode_s_decode_phase2(&state, &report);
        return ownAltitude(report.altitude);
    }
    const auto ignoreTime = CoreUtils::timeUs32Raw();
    if (ignoredAirplanes.contains(address, ignoreTime))
    {
        ++statistics.totalMsgIgnored;
        return false;
    }

    const auto usTime = CoreUtils::monotonic();
    const auto positionTime = CoreUtils::timeUs32();
    auto *aircraft = adsbDataCollector.start(address, msg.ingress, usTime);
    if (aircraft == nullptr)
    {
        return false;
    }

    // checkFrame already verified the CRC of the selected DF17 frame.
    mode_s_msg mm;
    mode_s_decode_phase1(&state, &mm, data, false);
    mode_s_decode_phase2(&state, &mm);

    collectTrackFields(*aircraft, msg, mm, usTime, clean);
    return !aircraft->positionUpdatedAndValid() ||
           filterAndPublishTrack(*aircraft, address, ignoreTime, positionTime, usTime);
}

// Merge the decoded callsign, CPR position, altitude, or velocity fields into the current aircraft record.
void ADSBDecoder::collectTrackFields(AdsbCombinedDataStatus &aircraft, const GATAS::RadioRxMsgBase &msg,
                                     const mode_s_msg &mm, uint64_t usTime, bool clean)
{
    /**
     * https://mode-s.org/decode/content/ads-b/1-basics.html
     */
    if (mm.metype >= 1 && mm.metype <= 4)
    {
        aircraft.updateCallsign(mm.flight, getAircraftCategory(mm.metype, mm.mesub));
    }
    else if (mm.metype == 0 || (mm.metype >= 9 && mm.metype <= 18) || (mm.metype >= 20 && mm.metype <= 22))
    {
        // Type 0 can supply altitude without a horizontal position.
        if (mm.metype != 0)
        {
            aircraft.pressureAlt = aircraft.pressureAltitudeAt(usTime);
            // Dump1090 AVR frames carry no signal-strength measurement.
            const int16_t positionRssiDbm = msg.ingress == GATAS::TrafficIngress::Dump1090 ? INT16_MIN : msg.rssidBm;
            if (mm.fflag)
            {
                aircraft.updateRawOdd(mm.raw_latitude, mm.raw_longitude, positionRssiDbm);
            }
            else
            {
                aircraft.updateRawEven(mm.raw_latitude, mm.raw_longitude, positionRssiDbm);
            }
        }

        if (mm.altitude != MODE_S_INVALID_ALTITUDE)
        {
            const auto metres = static_cast<int32_t>(mm.altitude * FT_TO_M);
            if (mm.metype >= 20)
            {
                aircraft.updateGnssAltitude(metres);
            }
            else
            {
                aircraft.updatePressureAltitude(metres);
            }
        }

    }
    else if (mm.metype == 19 && mm.mesub >= 1 && mm.mesub <= 4)
    {
        auto &difference = aircraft.gnssMinusBaroMetres;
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
            aircraft.verticalRateFpm = mm.vert_rate_sign ? -rateFpm : rateFpm;
        }
        // Only ground-vector reports supply true ground track.
        if ((mm.mesub == 1 || mm.mesub == 2) && mm.velocity != MODE_S_INVALID_GROUND_SPEED)
        {
            aircraft.updateVelocityHeading(mm.velocity, mm.heading);
        }
    }
}

// Apply the current altitude and radius filters, then cache the rejection or publish the position to AircraftTracker.
// Returns false for a rejected position.
bool ADSBDecoder::filterAndPublishTrack(AdsbCombinedDataStatus &aircraft, GATAS::AircraftAddress address,
                                        uint32_t ignoreTime, uint32_t positionTime, uint64_t usTime)
{
    statistics.totalMsgReceived += 1;
    auto ownship = ownshipState.location.load();
    auto fromOwn = CoreUtils::getDistanceRelNorthRelEastInt(ownship.lat, ownship.lon, aircraft.lat, aircraft.lon);

    const auto ellipseHeight = aircraft.ellipseHeight();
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
            const float closing = ownship.groundSpeed + aircraft.velocity * KN_TO_MS + horizontalMarginMps;
            distanceUs = filterCacheDurationUs(fromOwn.distance - radius,
                static_cast<uint32_t>(ceilf(fmaxf(horizontalFloorMps, closing))), 120);
        }
        if (altitudeOutside > 0)
        {
            const float closing = fabsf(ownship.verticalSpeed) + fabsf(aircraft.verticalRateFpm * FTPMIN_TO_MS) + verticalMarginMps;
            const auto outside = static_cast<uint32_t>(etl::min<int64_t>(altitudeOutside, UINT32_MAX));
            altitudeUs = filterCacheDurationUs(outside, static_cast<uint32_t>(ceilf(fmaxf(verticalFloorMps, closing))), 60);
        }
        // Both filters must pass. Use the current radius at the next evaluation.
        if (!ignoredAirplanes.insert(address, ignoreTime, etl::max(distanceUs, altitudeUs)))
        {
            statistics.ignoredAircraftFull += 1;
        }

        aircraft.markForEviction();
        return false;
    }

    GATAS::AircraftPositionInfo position{
        positionTime - ADSBDECODER_US_DELAY_SERIAL_AND_OVERHEAD,
        aircraft.callSign,
        address,
        GATAS::AddressType::ICAO,
        aircraft.positionIngress,
        GATAS::ConspicuityProtocol::ADSB,
        aircraft.category,
        false,                           // ADSB does not have privacy
        false,                           // No privacy
        true,
        aircraft.lat,
        aircraft.lon,
        ellipseHeight,
        aircraft.verticalRateFpm * FTPMIN_TO_MS,
        (float)aircraft.velocity * KN_TO_MS,
        static_cast<int16_t>(aircraft.heading),
        0.0f,
        fromOwn.distance,
        aircraft.squawk,
        aircraft.pressureAltitudeAt(usTime)};
    if (aircraft.positionIngress == GATAS::TrafficIngress::Transceiver && aircraft.gnssMinusBaroMetres)
    {
        position.adsbPressureOffset = -*aircraft.gnssMinusBaroMetres;
    }
    getBus().receive(GATAS::IngressAircraftPositionMsg{position, aircraft.positionRssiDbm});
    return true;
}

// Estimate when the aircraft could cross a filter boundary and allow time to receive fresh reports before then.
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

// Check whether the target is above or below the configured altitude window around ownship.
bool ADSBDecoder::outOfAltitudeRange(const GATAS::OwnshipPositionInfo &opi, int32_t otherellipseHeight)
{
    return (otherellipseHeight - opi.ellipseHeight) > filterAbove || (opi.ellipseHeight - otherellipseHeight) > filterBelow;
}

// Free expired ignore entries and old collector records during periodic maintenance.
void ADSBDecoder::on_receive(const GATAS::Every5SecMsg &msg)
{
    (void)msg;
    if (auto guard = SemaphoreGuard(10, mutex))
    {
        auto usTime = CoreUtils::monotonic();
        ignoredAirplanes.evictOldEntries(CoreUtils::timeUs32Raw());
        adsbDataCollector.evictOldEntries(usTime);
    }
}

// Use the tracker's latest radius when evaluating the next aircraft position.
void ADSBDecoder::on_receive(const GATAS::AdapativeRadiusMsg &msg)
{
    filterRadius = msg.radius;
}

// Serve the decoder status or the dedicated Mode S diagnostics as JSON.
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
    stream << ",\"adsbDataCollectorFull\":" << adsbDataCollector.fullRejections();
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

// Map the ADS-B identification type and category to the shared aircraft category.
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

// Snapshot Mode S counters and sample frames for the diagnostics response.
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
