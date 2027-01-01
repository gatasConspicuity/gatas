#include "../radiotunerrx_v2.hpp"

#include "FreeRTOS.h"
#include "task.h"
#include "../countryregulations_v2.hpp"

#include "etl/algorithm.h"
#include "etl/random.h"
#include "etl/utility.h"

#define GATAS_TUNE_LOG(fmt, ...) GATAS_LOG_IF(false, fmt, ##__VA_ARGS__)

GATAS::PostConstruct RadioTunerRx::postConstruct()
{
    for (size_t i = 0; i < GATAS_MAX_RADIOS; ++i)
    {
        if (auto *radio = static_cast<Radio *>(moduleByName(*this, Radio::NAMES[i])))
        {
            radioCtxList.emplace_back(this, *radio);
        }
    }
    if (radioCtxList.empty())
    {
        return GATAS::PostConstruct::DEP_NOT_FOUND;
    }

    if (xTaskCreate(radioTuneTask, RadioTunerRx::NAME.cbegin(), configMINIMAL_STACK_SIZE + 256, this, tskIDLE_PRIORITY + 2, &taskHandle) != pdPASS)
    {
        return GATAS::PostConstruct::TASK_ERROR;
    }

    return GATAS::PostConstruct::OK;
}

void RadioTunerRx::start()
{
    getBus().subscribe(*this);
    if (etl::any_of(configuredProtocols.begin(), configuredProtocols.end(),
                    [](const auto &config) { return config.protocol == GATAS::ConspicuityProtocol::ADSB && config.isRx(); }))
    {
        assignProtocolsWithTrafficBias();
    }
};

void RadioTunerRx::getData(etl::string_stream &stream, const etl::string_view path) const
{
    (void)path;
    stream << "{";
    stream << "\"_dummy\": 0";
    for (const auto &taskCtx : radioCtxList)
    {
        taskCtx.getData(stream);
    }
    stream << ",\"zone\":\"" << currentZone.value().c_str() << "\"";
    stream << "}";
}

//*********************** Tuner tasks ***********************

void RadioTunerRx::radioTuneTask(void *arg)
{
    RadioTunerRx *radioTunerRx = static_cast<RadioTunerRx *>(arg);
    bool taskBlocked = false;
    uint16_t nextDelayMs = 200;
    uint32_t lastTrafficReEvalUs = CoreUtils::timeUs32() + RE_EVALUATE_protocol_USEC;

    while (true)
    {
        uint32_t notifyValue = 0;
        xTaskNotifyWait(pdFALSE, ULONG_MAX, &notifyValue, TASK_DELAY_MS(nextDelayMs));

        if (notifyValue & TaskState::BLOCK)
        {
            taskBlocked = true;
            nextDelayMs = 100;
            radioTunerRx->eventSync.set(BIT_EVENT_DONE);
        }
        if (notifyValue & TaskState::UNBLOCK)
        {
            taskBlocked = false;
            radioTunerRx->eventSync.set(BIT_EVENT_DONE);
        }

        if (taskBlocked)
        {
            continue;
        }

        if (CoreUtils::isUsReached(lastTrafficReEvalUs))
        {
            lastTrafficReEvalUs = CoreUtils::timeUs32() + RE_EVALUATE_protocol_USEC;
            GATAS_INFO("Re-evaluating protocol assignment with traffic bias. Received packets");
            radioTunerRx->assignProtocolsFromTask();
        }

        const uint32_t loopStartMs = CoreUtils::msSinceMidnight();
        uint32_t nextBoundaryInMs = std::numeric_limits<uint32_t>::max();

        for (auto &&ref : radioTunerRx->radioCtxList)
        {
            if (ref.idlePending)
            {
                ref.idlePending = false;
                radioTunerRx->getBus().receive(GATAS::RadioControlMsg{GATAS::RadioParameters{}, ref.radioNo});
            }
            if (ref.protocolTimings.empty() || ref.maxTimeMs == 0)
            {
                continue;
            }

            // Position within the repeating cycle
            const int32_t cycleMs = loopStartMs % ref.maxTimeMs;

            // Find which entry covers this time
            size_t foundIdx = 0;
            for (size_t i = 0; i < ref.protocolTimings.size(); i++)
            {
                auto lenientCycleMs = cycleMs + 20;
                if (lenientCycleMs >= ref.protocolTimings[i].start() && lenientCycleMs < ref.protocolTimings[i].end())
                {
                    foundIdx = i;
                    break;
                }
            }

            //            GATAS_INFO("Radio %d cycleMs: %ld, ppsMS: %d  current entry: %u, start: %d, end: %d, ds: %s\n", ref.radioNo, cycleMs,  CoreUtils::msInSecond(), foundIdx, ref.protocolTimings[foundIdx].start, ref.protocolTimings[foundIdx].end, (ref.protocolTimings[foundIdx].protocolTimeConfig != nullptr) ? GATAS::toString(ref.protocolTimings[foundIdx].protocolTimeConfig->radioConfig.protocol()) : "NOOP");
            const auto &entry = ref.protocolTimings[foundIdx];

            if (ref.selectSlot(foundIdx))
            {
                auto frequency = CountryRegulations::getFrequency(entry.protocolTimeConfig->rfConfig, entry.channel);
                radioTunerRx->getBus().receive(GATAS::RadioControlMsg{
                    GATAS::RadioParameters(&entry.protocolTimeConfig->radioConfig, &entry.protocolTimeConfig->rfConfig, frequency, 0),
                    ref.radioNo});
                ref.statistics.taskActivity += 1;
            }

            // Time until this radio hits its next timing boundary.
            // We take the minimum across all radios so the task wakes on the earliest boundary.
            uint32_t timeToBoundary = static_cast<uint32_t>(entry.end() - cycleMs);
            if (timeToBoundary < nextBoundaryInMs)
            {
                nextBoundaryInMs = timeToBoundary;
            }
        }

        if (nextBoundaryInMs == std::numeric_limits<uint32_t>::max())
        {
            nextBoundaryInMs = 1000;
        }

        const uint32_t loopEndMs = CoreUtils::msSinceMidnight();
        const uint32_t loopElapsedMs = (loopEndMs >= loopStartMs)
                                           ? (loopEndMs - loopStartMs)
                                           : (86'400'000U - loopStartMs + loopEndMs);
        const int32_t correctedDelayMs = static_cast<int32_t>(nextBoundaryInMs) - static_cast<int32_t>(loopElapsedMs);
        nextDelayMs = static_cast<uint16_t>(etl::max(correctedDelayMs, static_cast<int32_t>(1)));
    }
}

// ******************** Message bus receive handlers ********************

void RadioTunerRx::on_receive(const GATAS::OwnshipPositionMsg &)
{
    const auto position = ownshipState.location.load();
    static auto lastTime = CoreUtils::timeUs32Raw();

    if (CoreUtils::isUsReachedRaw(lastTime) || currentZone.value() == CountryRegulations::Zone::ZONE0)
    {
        lastTime = CoreUtils::timeUs32Raw() + UPDATE_ZONE_REGULATION_EVERY;
        currentZone.set(CountryRegulations::zone(position.lat, position.lon));

        if (currentZone.isModified())
        {
            assignProtocolsWithTrafficBias();
        }
    }
}

void RadioTunerRx::on_receive(const GATAS::IngressAircraftPositionMsg &msg)
{
    const auto index = GATAS::radioProtocolIndex(msg.position.protocol);
    if (msg.position.ingress == GATAS::TrafficIngress::Transceiver && index < slotReceive.size())
    {
        slotReceive[index] += 1;
    }
}

void RadioTunerRx::on_receive(const GATAS::ConfigUpdatedMsg &msg)
{
    if (msg.moduleName == Configuration::NAME)
    {
        const auto protocols = msg.config.gaTasConfig().protocols;
        if (!blockTasks())
        {
            return;
        }
        configuredProtocols = protocols;
        clearTrafficStats();
        assignProtocolsFromTask();
        releaseTasks();
    }
}

void RadioTunerRx::on_receive_unknown(const etl::imessage &msg)
{
    (void)msg;
}

uint8_t RadioTunerRx::hasReceived(size_t index)
{
    uint8_t priority = 0;
    const uint16_t receiveCount = slotReceive[index];
    if (receiveCount > 5) // We can properly optmise this by getting data frame the aircraft tracker
    {
        priority = 2;
    }
    else if (receiveCount > 0) // At least one aircraft
    {
        priority = 1;
    }
    slotReceive[index] = 0;
    return priority;
}

void RadioTunerRx::clearTrafficStats()
{
    etl::fill(slotReceive.begin(), slotReceive.end(), 0);
}

void RadioTunerRx::assignProtocolsFromTask()
{
    etl::array<uint8_t, GATAS::RADIO_PROTOCOLS.size()> receiveBoost = {};
    for (const auto &dsc : configuredProtocols)
    {
        const auto index = GATAS::radioProtocolIndex(dsc.protocol);
        if (index < receiveBoost.size())
        {
            receiveBoost[index] = hasReceived(index);
        }
    }
    assignProtocolsImpl(etl::span<const uint8_t>(receiveBoost));
}

void RadioTunerRx::assignProtocolsWithTrafficBias()
{
    if (!blockTasks())
    {
        return;
    }

    assignProtocolsFromTask();
    releaseTasks();
}

void RadioTunerRx::assignProtocolsImpl(etl::span<const uint8_t> receiveBoost)
{
    auto availableTimings = CountryRegulations::getProtocolRxTimingsForZone(currentZone.value(), configuredProtocols);
    auto guard = BaseModule::lockSharedMutex();

    const size_t radioCount = radioCtxList.size();
    if (radioCount == 0)
    {
        return;
    }

    const auto repeatCount = [receiveBoost](const CountryRegulations::ProtocolRxTimeSlot &timing) -> uint8_t
    {
        if (timing.radioConfig.combinedRx == GATAS::CombinedRadioRx::AdslFlarm ||
            timing.radioConfig.combinedRx == GATAS::CombinedRadioRx::AdslOgn)
        {
            const auto other = GATAS::radioProtocolIndex(timing.radioConfig.combinedRx == GATAS::CombinedRadioRx::AdslFlarm
                                                             ? GATAS::ConspicuityProtocol::FLARM
                                                             : GATAS::ConspicuityProtocol::OGN);
            const auto adsl = GATAS::radioProtocolIndex(GATAS::ConspicuityProtocol::ADSL_M_BAND);
            return etl::min<uint8_t>(etl::max(receiveBoost[other], receiveBoost[adsl]), 2) + 1;
        }
        const auto index = GATAS::radioProtocolIndex(timing.radioConfig.protocol());
        return index < receiveBoost.size() ? etl::min<uint8_t>(receiveBoost[index], 2) + 1 : 1;
    };

    struct Assignment
    {
        size_t timingIndex;
        size_t compatibleRadios;
    };
    constexpr size_t maxTimings = decltype(availableTimings)::MAX_SIZE;
    etl::vector<Assignment, maxTimings> assignments;
    bool hasCombinedFlarm = false;
    bool hasCombinedOgn = false;
    for (size_t i = 0; i < availableTimings.size(); ++i)
    {
        hasCombinedFlarm |= availableTimings[i]->radioConfig.combinedRx == GATAS::CombinedRadioRx::AdslFlarm;
        hasCombinedOgn |= availableTimings[i]->radioConfig.combinedRx == GATAS::CombinedRadioRx::AdslOgn;
        const auto capability = availableTimings[i]->rfConfig.capability;
        const size_t compatibleRadios = etl::count_if(radioCtxList.begin(), radioCtxList.end(), [capability](const auto &ctx)
        {
            return ctx.radio.supportsRx(capability);
        });
        if (compatibleRadios != 0)
        {
            assignments.push_back({i, compatibleRadios});
        }
    }
    const bool reserveAdsb = radioCount >= 3 && hasCombinedFlarm && hasCombinedOgn;

    // Reserve airtime for the protocols with the fewest capable receivers first.
    etl::insertion_sort(assignments.begin(), assignments.end(), [&availableTimings, reserveAdsb](const auto &a, const auto &b)
    {
        const bool aAdsb = availableTimings[a.timingIndex]->radioConfig.protocol() == GATAS::ConspicuityProtocol::ADSB;
        const bool bAdsb = availableTimings[b.timingIndex]->radioConfig.protocol() == GATAS::ConspicuityProtocol::ADSB;
        if (reserveAdsb && aAdsb != bAdsb)
        {
            return aAdsb;
        }
        return a.compatibleRadios < b.compatibleRadios;
    });

    etl::vector<uint8_t, maxTimings> owners(availableTimings.size(), UINT8_MAX);
    etl::array<uint32_t, GATAS_MAX_RADIOS> assignedAirtimeMs{};
    etl::array<bool, GATAS_MAX_RADIOS> adsbRadio{};
    for (const auto &assignment : assignments)
    {
        const auto &timing = *availableTimings[assignment.timingIndex];
        size_t best = radioCount;
        const bool unreservedAvailable = etl::any_of(radioCtxList.begin(), radioCtxList.end(), [&](const auto &ctx)
        {
            const size_t index = &ctx - radioCtxList.data();
            return !adsbRadio[index] && ctx.radio.supportsRx(timing.rfConfig.capability);
        });
        // Keep the rotating starting index to break ties between equally loaded radios.
        for (size_t offset = 0; offset < radioCount; ++offset)
        {
            const size_t candidate = (assignment.timingIndex + offset) % radioCount;
            if ((!unreservedAvailable || !adsbRadio[candidate]) && radioCtxList[candidate].radio.supportsRx(timing.rfConfig.capability) &&
                (best == radioCount || assignedAirtimeMs[candidate] < assignedAirtimeMs[best]))
            {
                best = candidate;
            }
        }

        uint32_t airtimeMs = 0;
        for (const auto &slot : timing.timeSlots)
        {
            airtimeMs += slot.end - slot.start;
        }
        assignedAirtimeMs[best] += airtimeMs * repeatCount(timing);
        if (reserveAdsb && timing.radioConfig.protocol() == GATAS::ConspicuityProtocol::ADSB)
        {
            adsbRadio[best] = true;
        }
        owners[assignment.timingIndex] = radioCtxList[best].radioNo;
    }

    for (auto &ctx : radioCtxList)
    {
        const bool hadSchedule = ctx.idlePending || !ctx.protocolTimings.empty();
        const auto previous = !ctx.idlePending && ctx.currentProtocolIdx < ctx.protocolTimings.size()
                                  ? ctx.protocolTimings[ctx.currentProtocolIdx]
                                  : RxTiming{};
        ctx.clear();
        uint16_t secondIndex = 0;

        for (size_t i = 0; i < availableTimings.size(); i++)
        {
            if (owners[i] == ctx.radioNo)
            {
                const auto *timing = availableTimings[i];
                const auto repeats = repeatCount(*timing);
                for (uint8_t repeat = 0; repeat < repeats; ++repeat)
                {
                    appendProtocolTimings(ctx, timing, secondIndex);
                }
            }
        }
        ctx.idlePending = hadSchedule && ctx.protocolTimings.empty();

        // Shuffle
        // TODO: We can optmisr htis properly bynot caling this
        // when receiveBoost contains all, or near all protocols?
        spreadSecondIndex(ctx);

        // Fill NOOP gaps: prefer same-radio protocols first, then other radios
        for (auto &entry : ctx.protocolTimings)
        {
            if (entry.protocolTimeConfig != nullptr)
            {
                continue;
            }
            const uint16_t midMs = static_cast<uint16_t>((entry.start() + entry.end()) / 2);
            if (!fillNoop(entry, midMs, availableTimings, owners, ctx, true))
            {
                fillNoop(entry, midMs, availableTimings, owners, ctx, false);
            }
        }

        // Keep an unchanged ADS-B receiver listening: reissuing its control
        // restarts RX and clears the FIFO, potentially losing a frame.
        if (previous.protocolTimeConfig &&
            previous.protocolTimeConfig->radioConfig.protocol() == GATAS::ConspicuityProtocol::ADSB)
        {
            for (size_t i = 0; i < ctx.protocolTimings.size(); ++i)
            {
                const auto &entry = ctx.protocolTimings[i];
                if (entry.protocolTimeConfig == previous.protocolTimeConfig && entry.channel == previous.channel)
                {
                    ctx.currentProtocolIdx = i;
                    break;
                }
            }
        }
    }
}

/**
 * Ensure that adjacent protcols are spread acros the whole schedule
 * effectivly this means that if OGN was received, we ensure that OGN os not listend to twwice after eachother, but spread more evenly.
 * Example OGN, FANET, OGN, ADSL,  instead of OGN, OGN, FABET, ADSL
 * 
 * */
void RadioTunerRx::spreadSecondIndex(RadioProtocolCtx &ctx)
{
    using IndexVector = etl::vector<uint16_t, MAX_RX_TIMINGS>;

    IndexVector unique;

    // 1. Collect unique secondIndex values (stable order)
    for (const auto &e : ctx.protocolTimings)
    {
        bool found = false;
        for (const auto &v : unique)
        {
            if (v == e.secondIndex)
            {
                found = true;
                break;
            }
        }

        if (!found)
        {
            unique.push_back(e.secondIndex);
        }
    }

    const uint16_t N = unique.size();
    if (N <= 2)
    {
        return; // nothing to improve
    }

    // 2. Build new order: even indices first, then odd
    IndexVector order;

    for (uint16_t i = 0; i < N; i += 2)
    {
        order.push_back(unique[i]);
    }

    for (uint16_t i = 1; i < N; i += 2)
    {
        order.push_back(unique[i]);
    }

    // 3. Rebuild vector in new order (stable within groups)
    TimeSlotVector result;

    for (uint16_t newIdx = 0; newIdx < order.size(); ++newIdx)
    {
        uint16_t oldIdx = order[newIdx];

        for (const auto &e : ctx.protocolTimings)
        {
            if (e.secondIndex == oldIdx)
            {
                RxTiming copy = e;
                copy.secondIndex = newIdx; // reassign to compact index
                result.push_back(copy);
            }
        }
    }

    // 4. Replace original
    ctx.protocolTimings = result;
}

bool RadioTunerRx::appendProtocolTimings(RadioProtocolCtx &ctx, const CountryRegulations::ProtocolRxTimeSlot *timing, uint16_t &secondIndex)
{
    if (timing == nullptr)
    {
        return false;
    }

    static constexpr uint16_t MAX_NOOP_MS = 200;
    static constexpr uint16_t SECOND_END = 1000;
    uint16_t prevRelEnd = 0;

    for (const auto &slot : timing->timeSlots)
    {
        const uint16_t slotRelStart = slot.start;
        while (prevRelEnd < slotRelStart && !ctx.protocolTimings.full())
        {
            const uint16_t fillRelEnd = etl::min(static_cast<uint16_t>(prevRelEnd + MAX_NOOP_MS), slotRelStart);
            ctx.protocolTimings.push_back({nullptr, CountryRegulations::Channel::NOOP, prevRelEnd, fillRelEnd, secondIndex});
            prevRelEnd = fillRelEnd;
        }
        if (!ctx.protocolTimings.full())
        {
            const uint16_t cappedRelEnd = etl::min(slot.end, SECOND_END);
            ctx.protocolTimings.push_back({timing, slot.channel, slotRelStart, cappedRelEnd, secondIndex});
            prevRelEnd = cappedRelEnd;
        }
    }

    while (prevRelEnd < SECOND_END && !ctx.protocolTimings.full())
    {
        const uint16_t fillRelEnd = etl::min(static_cast<uint16_t>(prevRelEnd + MAX_NOOP_MS), SECOND_END);
        ctx.protocolTimings.push_back({nullptr, CountryRegulations::Channel::NOOP, prevRelEnd, fillRelEnd, secondIndex});
        prevRelEnd = fillRelEnd;
    }

    ++secondIndex;
    ctx.maxTimeMs = static_cast<uint32_t>(secondIndex) * 1000U;
    return !ctx.protocolTimings.full();
}

bool RadioTunerRx::fillNoop(RxTiming &entry, uint16_t midMs,
                           etl::span<const CountryRegulations::ProtocolRxTimeSlot *> timings,
                           etl::span<const uint8_t> owners, const RadioProtocolCtx &ctx, bool sameRadio)
{
    for (size_t si = 0; si < timings.size(); si++)
    {
        const bool isOwnRadio = owners[si] == ctx.radioNo;
        if (isOwnRadio != sameRadio || !ctx.radio.supportsRx(timings[si]->rfConfig.capability))
        {
            continue;
        }
        const auto *fitting = CountryRegulations::findFittingTiming(midMs, timings[si]->timeSlots);
        if (fitting != nullptr)
        {
            entry.protocolTimeConfig = timings[si];
            entry.channel = fitting->channel;
            return true;
        }
    }
    return false;
}

bool RadioTunerRx::blockTasks()
{
    eventSync.clear(BIT_EVENT_DONE);
    xTaskNotify(taskHandle, TaskState::BLOCK, eSetBits);

    if (!eventSync.wait(BIT_EVENT_DONE, pdMS_TO_TICKS(2000)))
    {
        GATAS_WARN("Failed to wait for event sync");
        // Cancel a pause that may still be pending on a delayed worker.
        releaseTasks();
        return false;
    }
    return true;
}

void RadioTunerRx::releaseTasks()
{
    xTaskNotify(taskHandle, TaskState::UNBLOCK, eSetBits);
}
