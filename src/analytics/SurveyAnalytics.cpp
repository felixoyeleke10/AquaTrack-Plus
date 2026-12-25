#include "analytics/SurveyAnalytics.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace aquatrack::analytics {
namespace {

// Every observation's video and track as small consecutive numbers, so the
// passes below compare integers instead of (video name, track) pairs: a long
// sequence has tens of thousands of boxes and is recounted after each edit.
struct TrackNumbers {
    std::vector<std::uint32_t> video;  // per observation
    std::vector<std::uint32_t> track;  // per observation, unique across videos
    std::size_t tracks = 0;
};

TrackNumbers numberTracks(std::span<const domain::Observation> observations)
{
    TrackNumbers numbers;
    numbers.video.reserve(observations.size());
    numbers.track.reserve(observations.size());
    std::map<domain::VideoId, std::uint32_t> videos;
    std::vector<std::unordered_map<domain::LocalTrackId, std::uint32_t>> known;
    const domain::VideoId* previous = nullptr;
    std::uint32_t video = 0;
    for (const auto& observation : observations) {
        if (!previous || *previous != observation.videoId) {
            const auto [found, added] =
                videos.try_emplace(observation.videoId, std::uint32_t(videos.size()));
            if (added)
                known.emplace_back();
            video = found->second;
            previous = &observation.videoId;
        }
        const auto [track, added] =
            known[video].try_emplace(observation.localTrackId, std::uint32_t(numbers.tracks));
        if (added)
            ++numbers.tracks;
        numbers.video.push_back(video);
        numbers.track.push_back(track->second);
    }
    return numbers;
}

template <typename Key>
void sortUnique(std::vector<Key>& keys)
{
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
}

// Spans in trackSpans' order, each with its track number.
std::vector<std::pair<TrackSpan, std::uint32_t>> numberedSpans(
    std::span<const domain::Observation> observations, const TrackNumbers& numbers)
{
    std::vector<std::pair<TrackSpan, std::uint32_t>> spans(numbers.tracks);
    for (std::size_t index = 0; index < observations.size(); ++index) {
        const auto& observation = observations[index];
        auto& [span, number] = spans[numbers.track[index]];
        if (span.observations == 0) {
            number = numbers.track[index];
            span.videoId = observation.videoId;
            span.trackId = observation.localTrackId;
            span.firstFrame = span.lastFrame = observation.frameIndex;
            span.firstMs = span.lastMs = observation.timestampMs;
            span.className = observation.className;
        }
        span.firstFrame = std::min(span.firstFrame, observation.frameIndex);
        span.lastFrame = std::max(span.lastFrame, observation.frameIndex);
        span.firstMs = std::min(span.firstMs, observation.timestampMs);
        span.lastMs = std::max(span.lastMs, observation.timestampMs);
        ++span.observations;
    }
    std::sort(spans.begin(), spans.end(), [](const auto& left, const auto& right) {
        if (left.first.durationMs() != right.first.durationMs())
            return left.first.durationMs() > right.first.durationMs();
        if (left.first.trackId != right.first.trackId)
            return left.first.trackId < right.first.trackId;
        return left.first.videoId < right.first.videoId;
    });
    return spans;
}

}  // namespace

SurveySummary summarize(std::span<const domain::Observation> observations)
{
    SurveySummary result;
    if (observations.empty())
        return result;
    std::set<domain::GlobalTrackId> globalTracks;
    double confidenceSum = 0.0;
    result.firstObservationMs = observations.front().timestampMs;
    result.lastObservationMs = observations.front().timestampMs;
    for (const auto& observation : observations) {
        ++result.totalObservations;
        if (observation.globalTrackId)
            globalTracks.insert(*observation.globalTrackId);
        confidenceSum += observation.confidence;
        ++result.observationsByClass[observation.className];
        result.firstObservationMs = std::min(result.firstObservationMs, observation.timestampMs);
        result.lastObservationMs = std::max(result.lastObservationMs, observation.timestampMs);
    }
    result.uniqueLocalTracks = numberTracks(observations).tracks;
    result.uniqueGlobalTracks = globalTracks.size();
    result.meanConfidence = confidenceSum / static_cast<double>(observations.size());
    return result;
}

std::vector<TimeBin> binObservations(std::span<const domain::Observation> observations,
                                     domain::TimestampMs binWidthMs, std::size_t maxBins)
{
    if (binWidthMs <= 0)
        throw std::invalid_argument("bin width must be positive");
    if (maxBins == 0)
        throw std::invalid_argument("bin cap must be positive");
    if (observations.empty())
        return {};
    const auto first = std::min_element(observations.begin(), observations.end(),
        [](const auto& left, const auto& right) { return left.timestampMs < right.timestampMs; })->timestampMs;
    const auto last = std::max_element(observations.begin(), observations.end(),
        [](const auto& left, const auto& right) { return left.timestampMs < right.timestampMs; })->timestampMs;
    // Widen the bin rather than allocating a vector proportional to the span:
    // a caller asking for 1 ms bins over an hour would otherwise request
    // millions of bins and their per-bin track sets.
    const auto span = last - first;
    if (span / binWidthMs + 1 > static_cast<domain::TimestampMs>(maxBins))
        binWidthMs = span / static_cast<domain::TimestampMs>(maxBins) + 1;
    const auto count = static_cast<std::size_t>(span / binWidthMs) + 1;
    std::vector<TimeBin> bins(count);
    const auto numbers = numberTracks(observations);
    std::vector<std::pair<std::size_t, std::uint32_t>> present;  // (bin, track)
    present.reserve(observations.size());
    for (std::size_t index = 0; index < count; ++index) {
        bins[index].startMs = first + static_cast<domain::TimestampMs>(index) * binWidthMs;
        bins[index].endMs = bins[index].startMs + binWidthMs;
    }
    for (std::size_t item = 0; item < observations.size(); ++item) {
        const auto index =
            static_cast<std::size_t>((observations[item].timestampMs - first) / binWidthMs);
        ++bins[index].observations;
        present.emplace_back(index, numbers.track[item]);
    }
    sortUnique(present);
    for (const auto& [index, track] : present)
        ++bins[index].uniqueTracks;
    return bins;
}

std::vector<SpeciesStats> speciesBreakdown(std::span<const domain::Observation> observations)
{
    struct Accumulator {
        std::size_t observations = 0;
        double confidenceSum = 0.0;
        domain::TimestampMs firstMs = 0;
        domain::TimestampMs lastMs = 0;
        std::set<std::pair<domain::VideoId, domain::LocalTrackId>> tracks;
    };
    std::map<std::string, Accumulator> byClass;

    for (const auto& observation : observations) {
        auto& entry = byClass[observation.className];
        if (entry.observations == 0) {
            entry.firstMs = observation.timestampMs;
            entry.lastMs = observation.timestampMs;
        }
        ++entry.observations;
        entry.confidenceSum += observation.confidence;
        entry.firstMs = std::min(entry.firstMs, observation.timestampMs);
        entry.lastMs = std::max(entry.lastMs, observation.timestampMs);
        entry.tracks.emplace(observation.videoId, observation.localTrackId);
    }

    std::vector<SpeciesStats> result;
    result.reserve(byClass.size());
    for (const auto& [className, entry] : byClass) {
        SpeciesStats stats;
        stats.className = className;
        stats.observations = entry.observations;
        stats.uniqueTracks = entry.tracks.size();
        stats.meanConfidence =
            entry.observations == 0 ? 0.0 : entry.confidenceSum / double(entry.observations);
        stats.firstSeenMs = entry.firstMs;
        stats.lastSeenMs = entry.lastMs;
        result.push_back(std::move(stats));
    }
    std::sort(result.begin(), result.end(),
              [](const SpeciesStats& left, const SpeciesStats& right) {
                  if (left.observations != right.observations)
                      return left.observations > right.observations;
                  return left.className < right.className;
              });
    return result;
}

std::vector<DurationBucket> trackDurationHistogram(std::span<const domain::Observation> observations,
                                                   std::size_t buckets)
{
    if (buckets == 0)
        throw std::invalid_argument("bucket count must be positive");
    const auto spans = trackSpans(observations);
    if (spans.empty())
        return {};

    domain::TimestampMs longest = 0;
    for (const auto& span : spans)
        longest = std::max(longest, span.durationMs());
    // Every track being instantaneous is a real answer, not a divide by zero.
    const auto width = std::max<domain::TimestampMs>(1, longest / domain::TimestampMs(buckets) + 1);

    std::vector<DurationBucket> result(buckets);
    for (std::size_t index = 0; index < buckets; ++index) {
        result[index].lowerMs = domain::TimestampMs(index) * width;
        result[index].upperMs = result[index].lowerMs + width;
    }
    for (const auto& span : spans) {
        const auto index =
            std::min(buckets - 1, static_cast<std::size_t>(span.durationMs() / width));
        ++result[index].tracks;
    }
    return result;
}

std::vector<TrackSpan> trackSpans(std::span<const domain::Observation> observations)
{
    auto spans = numberedSpans(observations, numberTracks(observations));
    std::vector<TrackSpan> result;
    result.reserve(spans.size());
    for (auto& [span, number] : spans)
        result.push_back(std::move(span));
    return result;
}

std::size_t peakConcurrentTracks(std::span<const domain::Observation> observations)
{
    const auto numbers = numberTracks(observations);
    std::vector<std::tuple<std::uint32_t, std::int64_t, std::uint32_t>> present;
    present.reserve(observations.size());
    for (std::size_t index = 0; index < observations.size(); ++index)
        present.emplace_back(numbers.video[index], observations[index].frameIndex, numbers.track[index]);
    sortUnique(present);
    std::size_t peak = 0;
    std::size_t start = 0;
    for (std::size_t index = 0; index < present.size(); ++index) {
        if (std::get<0>(present[index]) != std::get<0>(present[start]) ||
            std::get<1>(present[index]) != std::get<1>(present[start]))
            start = index;
        peak = std::max(peak, index - start + 1);
    }
    return peak;
}

std::vector<IdSwitchCandidate> idSwitchCandidates(std::span<const domain::Observation> observations,
                                                  domain::TimestampMs maxGapMs)
{
    if (maxGapMs <= 0)
        return {};
    const auto numbers = numberTracks(observations);
    const auto spans = numberedSpans(observations, numbers);

    // Last and first box of every track, to compare geometry across the gap.
    struct Ends {
        const domain::Observation* first = nullptr;
        const domain::Observation* last = nullptr;
    };
    std::vector<Ends> ends(numbers.tracks);
    for (std::size_t index = 0; index < observations.size(); ++index) {
        const auto& observation = observations[index];
        auto& track = ends[numbers.track[index]];
        if (!track.last || observation.frameIndex >= track.last->frameIndex)
            track.last = &observation;
        if (!track.first || observation.frameIndex <= track.first->frameIndex)
            track.first = &observation;
    }

    // Tracks by start time: only those starting within the gap can follow on,
    // and comparing every pair is slow with thousands of tracks.
    std::vector<std::pair<domain::TimestampMs, std::size_t>> starts;
    starts.reserve(spans.size());
    for (std::size_t index = 0; index < spans.size(); ++index)
        starts.emplace_back(spans[index].first.firstMs, index);
    std::sort(starts.begin(), starts.end());

    std::vector<IdSwitchCandidate> candidates;
    std::vector<std::size_t> following;
    for (const auto& [ending, endingNumber] : spans) {
        following.clear();
        for (auto it = std::lower_bound(starts.begin(), starts.end(),
                                        std::make_pair(ending.lastMs, std::size_t(0)));
             it != starts.end() && it->first - ending.lastMs <= maxGapMs; ++it)
            following.push_back(it->second);
        std::sort(following.begin(), following.end());
        for (const std::size_t next : following) {
            const auto& [starting, startingNumber] = spans[next];
            if (ending.videoId != starting.videoId || ending.trackId == starting.trackId)
                continue;
            const auto gap = starting.firstMs - ending.lastMs;
            if (gap < 0 || gap > maxGapMs)
                continue;

            const auto& before = ends[endingNumber].last->box;
            const auto& after = ends[startingNumber].first->box;
            if (before.area() <= 0.0F || after.area() <= 0.0F)
                continue;

            // Similarity blends centre proximity and size agreement, both
            // normalised by the boxes themselves so it is resolution free.
            const float scale = std::sqrt(std::max(before.area(), after.area()));
            const float dx = before.centerX() - after.centerX();
            const float dy = before.centerY() - after.centerY();
            const float distance = std::sqrt(dx * dx + dy * dy) / std::max(scale, 1.0F);
            const float sizeRatio = std::min(before.area(), after.area())
                / std::max(before.area(), after.area());
            const double similarity =
                std::clamp(double(sizeRatio) * std::exp(-double(distance)), 0.0, 1.0);
            if (similarity < 0.5)
                continue;

            candidates.push_back({ending.videoId, ending.trackId, starting.trackId,
                                  starting.firstMs, gap, similarity});
        }
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const IdSwitchCandidate& left, const IdSwitchCandidate& right) {
                  return left.similarity > right.similarity;
              });
    return candidates;
}

std::vector<SurveyEvent> notableEvents(std::span<const domain::Observation> observations,
                                       domain::TimestampMs binWidthMs,
                                       const std::vector<IdSwitchCandidate>* idSwitches)
{
    std::vector<SurveyEvent> events;
    if (observations.empty() || binWidthMs <= 0)
        return events;

    const auto bins = binObservations(observations, binWidthMs);
    if (bins.empty())
        return events;

    // Sustained activity: bins whose unique-track count is well above the mean.
    double meanTracks = 0.0;
    for (const auto& bin : bins)
        meanTracks += double(bin.uniqueTracks);
    meanTracks /= double(bins.size());
    const auto busiest = std::max_element(
        bins.cbegin(), bins.cend(),
        [](const TimeBin& left, const TimeBin& right) { return left.uniqueTracks < right.uniqueTracks; });
    if (busiest != bins.cend() && double(busiest->uniqueTracks) > meanTracks * 1.5
        && busiest->uniqueTracks > 1) {
        events.push_back({busiest->startMs, busiest->endMs,
                          "High activity period (" + std::to_string(busiest->uniqueTracks)
                              + " tracks)",
                          EventSeverity::Info});
    }

    const auto peak = peakConcurrentTracks(observations);
    if (peak >= 5) {
        events.push_back({0, 0, "Crowded frames detected (peak " + std::to_string(peak)
                                    + " simultaneous)",
                          EventSeverity::Info});
    }

    std::vector<IdSwitchCandidate> found;
    if (!idSwitches) {
        found = idSwitchCandidates(observations);
        idSwitches = &found;
    }
    for (const auto& candidate : *idSwitches) {
        events.push_back({candidate.atMs, candidate.atMs,
                          "Possible identity switch: track "
                              + std::to_string(candidate.endingTrack) + " to "
                              + std::to_string(candidate.startingTrack),
                          EventSeverity::Alert});
        if (events.size() > 12)
            break;
    }

    // Short tracks are usually detector noise or a missed re-association.
    std::size_t fleeting = 0;
    for (const auto& span : trackSpans(observations))
        if (span.observations <= 2)
            ++fleeting;
    if (fleeting > 0) {
        events.push_back({0, 0,
                          std::to_string(fleeting) +
                              (fleeting == 1 ? " very short track worth checking" : " very short tracks worth checking"),
                          EventSeverity::Warning});
    }

    std::sort(events.begin(), events.end(),
              [](const SurveyEvent& left, const SurveyEvent& right) { return left.atMs < right.atMs; });
    return events;
}

}  // namespace aquatrack::analytics
