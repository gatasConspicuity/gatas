#pragma once

#include <cstdint>

#include "ace/constants.hpp"
#include "ace/models.hpp"
#include "ace/basemodule.hpp"
#include "ace/messages.hpp"
#include "ace/coreutils.hpp"

#include "adsbdatacollector.hpp"
#include "addresscache.hpp"

#include "mode-s.hpp"

#include "FreeRTOS.h"
#include "semphr.h"

/**
 * ADSBDecoder decodes ADSB message from a ADSB device and forwards that as NMEA Strings
 */
class ADSBDecoder : public BaseModule, etl::message_router<ADSBDecoder, GATAS::ConfigUpdatedMsg, GATAS::Every5SecMsg, GATAS::AdapativeRadiusMsg, GATAS::RadioRxMsg, GATAS::RadioRxManchesterMsg>
{
private:
    static constexpr uint8_t MAX_PLANES_TRACKED = 48;
    static constexpr uint8_t MAX_ADDRESS_CACHE_SIZE = 100;  // Address cache size for ignore planes that are to for/to high etc..
    static constexpr uint32_t ADSBDECODER_US_DELAY_SERIAL_AND_OVERHEAD = 20'000; // Delay in us to know 'exact' timing

    friend class message_router;

private:
    struct
    {
        // Every decoder input ends in exactly one of processed or dropped.
        uint32_t framesReceived = 0;
        // Counts only ADS-B frames from RxDataFrameQueue.
        uint32_t transceiverFramesReceived = 0;
        uint32_t framesProcessed = 0;
        uint32_t framesDropped = 0;
        uint32_t nonDf17 = 0;
        uint32_t crcErrors = 0;
        uint32_t correctedFrames = 0;
        uint32_t ignoredAircraftFull = 0;
        uint32_t totalMsgReceived = 0;
        uint32_t totalMsgIgnored = 0;
        uint32_t msgMissed = 0;
    } statistics;


    struct SettingReport
    {
        uint32_t count = 0;
        uint16_t tenthsHpa = 0;
    };

    // Only the 1090 MHz Manchester input contributes to this snapshot.
    struct ModeSStats
    {
        SettingReport targetState;
        SettingReport commB;
        uint32_t decodeUs = 0;
        uint32_t maxDecodeUs = 0;
        uint32_t df[32]{};
        uint32_t shortFrames = 0;
        uint32_t longFrames = 0;
        uint32_t manchesterErrors = 0;
        uint32_t truncated = 0;
        uint32_t unsupported = 0;
        uint32_t unverified = 0;
        uint32_t valid17 = 0;
        uint32_t invalid17 = 0;
        uint32_t corrected17 = 0;
        uint32_t zeroParity11 = 0;
        uint8_t last11[7]{};
        uint8_t last17[14]{};
    } modeS;
    uint32_t ownIcao = 0;

    bool ownAltitude(int32_t feet);

    void modeSData(etl::string_stream &stream) const;

    AddressCache<MAX_ADDRESS_CACHE_SIZE> ignoredAirplanes;
    AdsbDataCollector<MAX_PLANES_TRACKED, 5'000'000> adsbDataCollector;

    SemaphoreHandle_t mutex;
    uint32_t filterRadius=100'000;
    GATAS::OwnshipState &ownshipState;
    mode_s_t state;
    int32_t filterAbove; // Filter out all aircraft above me in meters. 1000 means all aircraft 1000m or more above me will not get processed
    int32_t filterBelow; // Filter out all aircraft below me in meters. 100 means all aircraft 100m below me or more are not processed
public:
    static constexpr const etl::string_view NAME = "ADSBDecoder";
    ADSBDecoder(etl::imessage_bus &bus, const Configuration &config, GATAS::OwnshipState &ownshipState_) : BaseModule(bus, NAME), mutex(nullptr), filterRadius(100000), ownshipState(ownshipState_)
    {
        getConfiguration(config);
    }

    virtual ~ADSBDecoder()
    {
    }

    virtual GATAS::PostConstruct postConstruct() override;

    virtual void start() override;

    virtual void getData(etl::string_stream &stream, const etl::string_view path) const override;

private:
    void getConfiguration(const Configuration &config);

    void on_receive(const GATAS::ConfigUpdatedMsg &msg);

    void on_receive(const GATAS::Every5SecMsg &msg);

    void on_receive(const GATAS::AdapativeRadiusMsg &msg);

    void on_receive(const GATAS::RadioRxMsg &msg);
    void on_receive(const GATAS::RadioRxManchesterMsg &msg);

    void processAdsbData(const GATAS::RadioRxMsgBase &msg, etl::span<const uint8_t> errors = {}, bool df17PrefixRestored = false, bool earlyLastBit = false, bool earlyLastBitError = false);

    enum class ModeSFrameResult { Adsb, Processed, Dropped };
    ModeSFrameResult classifyRadioFrame(const uint8_t *data, size_t length, bool damaged, bool badHeader);
    void recordRadioDf17(const uint8_t *data, bool crcValid, bool clean, int8_t repair);
    bool decodeTrackFrame(const GATAS::RadioRxMsgBase &msg, const uint8_t *data, bool clean);

    static void collectTrackFields(AdsbCombinedDataStatus &aircraft, const GATAS::RadioRxMsgBase &msg,
                                   const mode_s_msg &mm, uint64_t usTime, bool clean);
    bool filterAndPublishTrack(AdsbCombinedDataStatus &aircraft, GATAS::AircraftAddress address,
                               uint32_t ignoreTime, uint32_t positionTime, uint64_t usTime);

    bool outOfAltitudeRange(const GATAS::OwnshipPositionInfo &opi, int32_t otherellipseHeight);
    static uint32_t filterCacheDurationUs(uint32_t distanceOutsideMetres, uint32_t closingMetresPerSecond, uint32_t maxSeconds);

    void on_receive_unknown(const etl::imessage &msg)
    {
        (void)msg;
    }

    static GATAS::AircraftCategory getAircraftCategory(uint8_t typeCode, uint8_t category);
};
