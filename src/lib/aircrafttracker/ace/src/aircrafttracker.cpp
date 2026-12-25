#include "../aircrafttracker.hpp"
#include "ace/debug.hpp"
#include "ace/coreutils.hpp"
#include "ace/models.hpp"
#include "ace/measure.hpp"

#include "etl/algorithm.h"

GATAS::PostConstruct AircraftTracker::postConstruct()
{
    trackedAircraftMutex = xSemaphoreCreateMutex();
    if (trackedAircraftMutex == nullptr)
    {
        return GATAS::PostConstruct::MUTEX_ERROR;
    }
    if (xTaskCreate(aircraftTrackerTrampoline, AircraftTracker::NAME.cbegin(), configMINIMAL_STACK_SIZE + 512, this, tskIDLE_PRIORITY + 2, &taskHandle) != pdPASS)
    {
        vSemaphoreDelete(trackedAircraftMutex);
        return GATAS::PostConstruct::TASK_ERROR;
    }

    sendTimerHandle = xTimerCreate(AircraftTracker::NAME.cbegin(),
                                   TASK_DELAY_MS(1000 / TIMESLICES),
                                   pdTRUE,
                                   this,
                                   sendTimerCallback);
    if (sendTimerHandle == nullptr)
    {
        vTaskDelete(taskHandle);
        vSemaphoreDelete(trackedAircraftMutex);
        return GATAS::PostConstruct::TIMER_ERROR;
    }

    GATAS_REGISTER_MUTEX(trackedAircraftMutex, "AircraftTracker_mutex");
    return GATAS::PostConstruct::OK;
}

void AircraftTracker::start()
{
    if (xTimerStart(sendTimerHandle, portMAX_DELAY) != pdPASS)
    {
        GATAS_WARN("AircraftTracker: failed to start send timer");
    }
    getBus().subscribe(*this);
};

void AircraftTracker::on_receive(const GATAS::ConfigUpdatedMsg &msg)
{
    if (msg.moduleName == Configuration::NAME || msg.moduleName == AircraftTracker::NAME)
    {
        auto gaTasConfig = msg.config.gaTasConfig();
        ownshipAddress = gaTasConfig.conspicuity.icaoAddress;
        groundStation = gaTasConfig.conspicuity.groundStation;
        trackedAircraft.ddbEnabled(msg.config.valueByPath(false, NAME, "ddbEnabled"));
        trackedAircraft.pathPrediction(msg.config.valueByPath(false, NAME, "ppEnabled"));
        trackedAircraft.prefixEnabled(msg.config.valueByPath(false, NAME, "prefixEnabled"));
        trackedAircraft.showSquawk(msg.config.valueByPath(false, NAME, "showSquawk"));
    }
}

void AircraftTracker::on_receive_unknown(const etl::imessage &msg)
{
    (void)msg;
}

void AircraftTracker::on_receive(const GATAS::Every5SecMsg &msg)
{
    (void)msg;
    xTaskNotify(taskHandle, TaskState::MAINTAIN, eSetBits);
}

void AircraftTracker::on_receive(const GATAS::Every30SecMsg &)
{
    xTaskNotify(taskHandle, TaskState::ESTIMATE_PRESSURE, eSetBits);
}

void AircraftTracker::getData(etl::string_stream &stream, const etl::string_view path) const
{
    (void)path;
    auto guard = SemaphoreGuard<>(portMAX_DELAY, trackedAircraftMutex);
    stream << "{";
    for (size_t i = 0; i < GATAS::RADIO_PROTOCOLS.size(); ++i)
    {
        stream << "\"" << GATAS::toString(GATAS::RADIO_PROTOCOLS[i]) << ":AntPolar\":";
        antennaRadiationPattern[i].serialize(stream);
        stream << ",";
    }
    stream << "\"queueFull:err\":" << statistics.queueFullErr;
    stream << ",\"numberOfObjectsTracking\":" << trackedAircraft.size();
    stream << ",\"positionsProcessed:k\":" << statistics.positionsProcessed;
    stream << ",\"adaptiveRadius:m\":" << trackedAircraft.radius();
    const char *pressureSource = "None";
    const auto selected = ownshipState.bestPressureOffset();
    if (selected)
    {
        switch (selected->source)
        {
        case GATAS::PressureSource::SensorInternal: pressureSource = "Sensor"; break;
        case GATAS::PressureSource::ADSBOwnship: pressureSource = "Ownship Mode S"; break;
        case GATAS::PressureSource::SensorExternal: pressureSource = "Mobile"; break;
        case GATAS::PressureSource::ADSBDerived: pressureSource = "ADS-B derived"; break;
        case GATAS::PressureSource::CalculatedInternal: pressureSource = "Calculated locally"; break;
        case GATAS::PressureSource::CalculatedExternal: pressureSource = "Server"; break;
        default: break;
        }
    }
    stream << ",\"ownshipPressureSource\":\"" << pressureSource << "\"";
    stream << ",\"aircraft:aoa\":[";
    bool first = true;
    trackedAircraft.forEachPosition([&](const GATAS::AircraftPositionInfo &aircraft)
    {
        if (!first)
        {
            stream << ",";
        }
        first = false;
        stream << "\"";
        CoreUtils::streamIcaoAddress(stream, aircraft.address, aircraft.addressType);
        stream << "," << GATAS::toString(aircraft.protocol) << "," << aircraft.distanceFromOwn << ",";
        if (const auto altitude = CoreUtils::resolveTrafficAltitude(aircraft, ownshipState, false))
        {
            stream << altitude.value();
        }
        stream << "\"";
    });
    stream << "]";
    stream << "}";
}

void AircraftTracker::on_receive(const GATAS::IngressAircraftPositionsMsg &msg)
{
    GATAS_MEASURE("on_receive", 1000);
    auto op = ownshipState.location.load();
    for (const auto &aircraft : msg.positions)
    {
        if (ownshipAddress == aircraft.address)
        {
            continue;
        }
        const auto protocol = GATAS::radioProtocolIndex(aircraft.protocol);
        if (ownshipPositionValid && aircraft.ingress == GATAS::TrafficIngress::Transceiver &&
            protocol < antennaRadiationPattern.size())
        {
            antennaRadiationPattern[protocol].put(aircraft, msg.rssidBm, op.lat, op.lon, op.track);
        }
        if (!enqueuePosition(aircraft))
        {
            GATAS_WARN("Queue Full");
            break;
        }
    }
    xTaskNotify(taskHandle, TaskState::NEW, eSetBits);
}

void AircraftTracker::on_receive(const GATAS::OwnshipPositionMsg &)
{
    ownshipPositionValid = true;
}

void AircraftTracker::on_receive(const GATAS::RadioTxPositionRequestMsg &msg)
{
    GATAS_MEASURE("on_receive", 1000);

    // radioParameters.id == 1 means O-Band Uplink
    // We do that here, because we neeed to send 10 aircraft instead of just ownship
    // Only function as ADSL uplink in ground station mode
    if (groundStation && msg.radioParameters.config->protocol() == GATAS::ConspicuityProtocol::ADSL_O_BAND_HDR && msg.radioParameters.id == 1)
    {
        if (!tXqueue.full())
        {
            tXqueue.push(Tx_Struct{msg.radioParameters, msg.radioNo});
        }
        xTaskNotify(taskHandle, TaskState::CLOSEST_10, eSetBits);
    }
}

void AircraftTracker::on_receive(const GATAS::IngressAircraftPositionMsg &msg)
{
    if (ownshipAddress == msg.position.address)
    {
        // Ignore ownship so we don't get our own plane on EFB's
        return;
    }

    const auto protocol = GATAS::radioProtocolIndex(msg.position.protocol);
    auto op = ownshipState.location.load();
    if (ownshipPositionValid && msg.position.ingress == GATAS::TrafficIngress::Transceiver &&
        protocol < antennaRadiationPattern.size())
    {
        antennaRadiationPattern[protocol].put(msg, op.lat, op.lon, op.track);
    }

    if (!enqueuePosition(msg.position))
    {
        return;
    }
    xTaskNotify(taskHandle, TaskState::NEW, eSetBits);
}

void AircraftTracker::aircraftTrackerTrampoline(void *arg)
{
    static_cast<AircraftTracker *>(arg)->aircraftTrackerTask(arg);
}

void AircraftTracker::sendTimerCallback(TimerHandle_t timer)
{
    auto tracker = static_cast<AircraftTracker *>(pvTimerGetTimerID(timer));
    if (tracker != nullptr && tracker->taskHandle != nullptr)
    {
        xTaskNotify(tracker->taskHandle, TaskState::TIMER, eSetBits);
    }
}

void AircraftTracker::aircraftTrackerTask(void *arg)
{
    (void)arg;
    while (true)
    {
        uint32_t notifyValue = 0;
        xTaskNotifyWait(pdFALSE, ULONG_MAX, &notifyValue, portMAX_DELAY);
        etl::optional<float> pressureOffset;
        {
            auto guard = SemaphoreGuard<>(portMAX_DELAY, trackedAircraftMutex);

            // Handle timers
            if (notifyValue & TaskState::MAINTAIN)
            {
                maintenance();
                getBus().receive(GATAS::AdapativeRadiusMsg(trackedAircraft.radius()));
            }

            // Apply new measurements before a simultaneous timer tick predicts output.
            if (notifyValue & TaskState::NEW)
            {
                handleNew();
            }

            if (notifyValue & TaskState::ESTIMATE_PRESSURE)
            {
                pressureOffset = trackedAircraft.nearbyPressureOffset(ownshipState.location.load());
            }

            if (ownshipPositionValid && (notifyValue & TaskState::TIMER))
            {
                sendEligibleAircraft();
            }

            // Handle timers
            if (ownshipPositionValid && (notifyValue & TaskState::CLOSEST_10))
            {
                closest10();
            }
        }

        if (pressureOffset)
        {
            ownshipState.setPressureOffset(*pressureOffset, GATAS::PressureSource::ADSBDerived);
            getBus().receive(GATAS::BarometricPressureMsg{});
        }
    }
}

void AircraftTracker::handleNew()
{
    GATAS::AircraftPositionInfo position;
    while (queue.pop(position))
    {
        trackedAircraft.insert(position);
        statistics.positionsProcessed += 1;
    }
}

bool AircraftTracker::enqueuePosition(const GATAS::AircraftPositionInfo &position)
{
    if (queue.push(position))
    {
        return true;
    }

    statistics.queueFullErr += 1;
    return false;
}

void AircraftTracker::handleTrackedAircraft(const GATAS::AircraftPositionInfo &position)
{
    getBus().receive(GATAS::EgressAircraftPositionMsg(position));
}

void AircraftTracker::sendEligibleAircraft()
{
    auto op = ownshipState.location.load();

    trackedAircraft.sendScheduled(
        etl::delegate<void(const GATAS::AircraftPositionInfo &)>::create<AircraftTracker, &AircraftTracker::handleTrackedAircraft>(*this), op);
}

void AircraftTracker::closest10()
{
    if (Tx_Struct msg; tXqueue.pop(msg))
    {
        constexpr size_t ADS_L_UPLINK_BYTES = GATAS::AdslObandUplinkAircraft::MAX_SIZE * sizeof(GATAS::AircraftPositionInfo);
        static_assert(ADS_L_UPLINK_BYTES <= GATAS::LARGE_POOL_BLOCK_SIZE, "ADS-L uplink exceeds pool block size");

        auto &pool = getGlobalPool();
        PoolOwnedPtr<GATAS::GlobalPoolConfiguration, uint8_t> storage(pool, static_cast<uint8_t *>(pool.alloc(ADS_L_UPLINK_BYTES)));
        if (storage)
        {
            etl::vector_ext<GATAS::AircraftPositionInfo> aircraft(storage.get(), GATAS::AdslObandUplinkAircraft::MAX_SIZE);
            trackedAircraft.adslUplinkTrigger(ownshipState.location.load(), aircraft);
            getBus().receive(GATAS::EgressAircraftPositionsMsg(aircraft, msg.radioParameters, msg.radioNo));
        }
        tXqueue.clear();
    }
}

void AircraftTracker::maintenance()
{
    trackedAircraft.maintenance();
    getBus().receive(GATAS::TrackerStatsMsg{static_cast<uint8_t>(trackedAircraft.size())});
}
