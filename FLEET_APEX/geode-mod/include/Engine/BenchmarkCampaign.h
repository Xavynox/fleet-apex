/**
 * FLEET APEX v0.7.7 - Benchmark campaign model and bounded persistence
 *
 * A campaign groups independent captures of the same test scenario so that
 * configurations can be compared. This header is Geode-free and host-testable:
 * it reads and writes plain JSON text and never touches a gameplay callback.
 *
 * ---------------------------------------------------------------------------
 * WHAT A RECORD IS
 * ---------------------------------------------------------------------------
 * `RunRecord` is a finished, self-contained run: immutable metadata, the
 * full-run statistics the recorder computed, per-subsystem summaries and the
 * incidents it captured. It is created from a stopped `BenchmarkRecorder` (or
 * imported as an EXTERNAL baseline) and never mutated afterwards.
 *
 * Provenance is explicit and travels with every export:
 *   INTERNAL CAPTURE              recorded by this mod, while it was running
 *   EXTERNAL BASELINE (raw)       externally measured frame samples, imported
 *   EXTERNAL BASELINE (aggregate) externally measured aggregates only
 *
 * The mod cannot measure a game-only baseline: while FLEET APEX is not
 * installed nothing records. An EXTERNAL record is therefore a supported
 * import path, never a capture this build invented.
 *
 * ---------------------------------------------------------------------------
 * STORAGE RULES
 * ---------------------------------------------------------------------------
 *   - Bounded: kMaxCampaigns campaigns, kMaxRunsPerCampaign runs, with the
 *     limits configurable at construction. Exceeding them is REFUSED with an
 *     error, never silently evicted: losing evidence to make room is worse than
 *     asking the user to delete something.
 *   - Duplicate run ids inside a campaign are refused, so two captures can
 *     never be counted as one configuration's two runs.
 *   - Saving writes a temporary file and renames it over the previous one, so a
 *     failed write cannot corrupt the stored campaigns. The previous file is
 *     left intact when the temporary cannot be written.
 *   - Loading validates every record; one corrupt record rejects the file with
 *     a reason instead of being half-loaded. A schema from the future is
 *     rejected rather than guessed at.
 *   - No cloud, no automatic upload, nothing personal. See BenchmarkMetadata.h.
 *
 * No file operation happens on the gameplay thread: the dashboard calls
 * save()/load() from a control handler or the pause menu.
 */

#ifndef FLEET_APEX_BENCHMARK_CAMPAIGN_H
#define FLEET_APEX_BENCHMARK_CAMPAIGN_H

#include "BenchmarkMetadata.h"
#include "BenchmarkRecorder.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace fleetapex {

/// Bounded storage defaults. A campaign of 64 runs is already more evidence
/// than a phone validation session needs; the limit exists so the file stays
/// small enough to write between two frames of a pause menu.
constexpr size_t kMaxCampaigns = 24;
constexpr size_t kMaxRunsPerCampaign = 64;
/// Hard cap on the stored document, enforced on load.
constexpr size_t kMaxStoreBytes = 4u * 1024u * 1024u;
/// Incidents kept per run in a stored record (the ring capacity).
constexpr size_t kMaxStoredIncidents = BenchmarkRecorder::kIncidentCapacity;

/// The six absolute frame thresholds every record reports, in milliseconds.
/// Sub-frame values first, then the four the recorder has always exported.
constexpr std::array<double, 6> kRunThresholds{16.67, 25.0, 33.3, 50.0, 100.0, 250.0};
constexpr std::array<const char*, 6> kRunThresholdNames{
    "count_16_67ms", "count_25ms", "count_33_3ms", "count_50ms", "count_100ms",
    "count_250ms"};

/// One finished run. Fields that a source could not supply are marked
/// unavailable (`hasFrameStatistics`, `hasCpuCallback`, ...) and export as
/// `null`/empty, never as zero.
struct RunRecord {
    BenchmarkMetadata metadata;

    bool hasFrameStatistics = false;
    /// Ordered statistics (percentiles, min/max, threshold counts) were
    /// supplied. An aggregate-only baseline has the mean but not these, and they
    /// are never reconstructed from it.
    bool hasOrderedStatistics = false;
    /// Incident counts were supplied (an imported aggregate may omit them).
    bool hasIncidentCounts = false;
    uint64_t frames = 0;
    double durationMs = 0.0;
    double averageMs = 0.0;
    double medianMs = 0.0;
    double p90Ms = 0.0;
    double p95Ms = 0.0;
    double p99Ms = 0.0;
    double p999Ms = 0.0;
    bool p999Reliable = false;
    double minMs = 0.0;
    double maxMs = 0.0;
    double standardDeviationMs = 0.0;
    double averageFps = 0.0;

    /// Counts and per-1000-frame rates at each entry of kRunThresholds.
    std::array<uint64_t, 6> thresholdCounts{};
    std::array<double, 6> thresholdPer1000{};

    bool hasCpuCallback = false;
    uint64_t cpuCallbackSamples = 0;
    double cpuCallbackAverageMs = 0.0;
    double cpuCallbackP95Ms = 0.0;

    bool hasRecorderOverhead = false;
    double recorderOverheadAverageMs = 0.0;
    double recorderOverheadMaxMs = 0.0;

    uint64_t incidentsCaptured = 0;
    uint64_t incidentsDropped = 0;
    std::array<uint64_t, kIncidentTypeCount> incidentTypeCounts{};
    std::vector<SpikeIncident> incidents;

    std::array<SubsystemSummary, kSubsystemCount> subsystems{};

    /// Build a record from a STOPPED recorder. Returns a record with
    /// `hasFrameStatistics == false` when the recorder has no result, so an
    /// unfinished capture can never be stored as a run.
    static RunRecord fromRecorder(const BenchmarkRecorder& recorder,
                                  const BenchmarkMetadata& metadata);

    /// Total incidents of one type, including ones the ring dropped.
    uint64_t incidentCount(IncidentType type) const;

    /// Incidents of one type per minute of recorded gameplay (0 when the
    /// duration is unknown).
    double incidentRatePerMinute(IncidentType type) const;

    bool hasIncidentType(IncidentType type) const { return incidentCount(type) > 0; }

    /// Structural problems: metadata issues plus inconsistent statistics.
    std::vector<std::string> validate() const;

    /// A run this record cannot support: no frame statistics, or zero frames.
    bool usable() const { return hasFrameStatistics && frames > 0; }
};

/// A named group of independent runs of one test scenario.
struct Campaign {
    std::string id;
    std::string label;
    std::string scenario;
    std::string createdAtUtc;
    std::vector<RunRecord> runs;

    size_t countByProvenance(RunProvenance provenance) const;
    /// Runs usable for a comparison (frame statistics present).
    size_t usableRuns() const;
    const RunRecord* findRun(const std::string& runId) const;
};

/// Bounded, validating collection of campaigns. Not thread-safe: it is used
/// from the pause-menu thread only.
class CampaignStore {
public:
    CampaignStore() = default;
    explicit CampaignStore(size_t maxCampaigns, size_t maxRunsPerCampaign)
        : m_maxCampaigns(maxCampaigns), m_maxRunsPerCampaign(maxRunsPerCampaign) {}

    size_t maxCampaigns() const { return m_maxCampaigns; }
    size_t maxRunsPerCampaign() const { return m_maxRunsPerCampaign; }

    /// Create a campaign with a unique id. Refused with a reason at the limit.
    Campaign* createCampaign(const std::string& label, const std::string& scenario,
                             std::string& error);
    /// Remove a campaign. Returns false when the id is unknown.
    bool deleteCampaign(const std::string& id);

    Campaign* find(const std::string& id);
    const Campaign* find(const std::string& id) const;
    Campaign* at(size_t index);
    const Campaign* at(size_t index) const;
    size_t count() const { return m_campaigns.size(); }
    const std::vector<Campaign>& campaigns() const { return m_campaigns; }
    bool empty() const { return m_campaigns.empty(); }

    /// Append a run. Refused when the campaign is unknown, the record is
    /// unusable, its run id already exists in that campaign, or the run limit is
    /// reached. A refusal never changes stored data.
    bool addRun(const std::string& campaignId, RunRecord record, std::string& error);

    /// Remove one run by id (the documented retention action; nothing is
    /// evicted automatically).
    bool removeRun(const std::string& campaignId, const std::string& runId);

    /// Serialize the whole store. Always valid JSON, bounded by the limits.
    std::string toJson() const;

    /// Replace the store from JSON text. On failure nothing is changed and
    /// `error` says why.
    bool fromJson(const std::string& text, std::string& error);

    /// Write to `path` through a temporary file + rename. Returns false and
    /// leaves `path` untouched when the write fails.
    bool save(const std::string& path, std::string& error) const;
    /// Read and validate `path`. On failure the current store is unchanged.
    bool load(const std::string& path, std::string& error);

    /// Remove every campaign (used by tests and by an explicit user action).
    void clear();

private:
    std::vector<Campaign> m_campaigns;
    size_t m_maxCampaigns = kMaxCampaigns;
    size_t m_maxRunsPerCampaign = kMaxRunsPerCampaign;
    uint64_t m_campaignCounter = 0;
    uint64_t m_runCounter = 0;

    std::string nextCampaignId();
    std::string nextRunId(const Campaign& campaign) const;
    void noteIdsFrom(const std::string& id, bool campaign);
};

// --- record / campaign serialization -------------------------------------

std::string runRecordToJson(const RunRecord& record);
/// Parse and validate one record document. Rejects a bad schema, a missing run
/// id, negative or impossible counts, an unsupported provenance and an
/// oversized incident list.
bool runRecordFromJson(const std::string& text, RunRecord& out, std::string& error);

std::string campaignToJson(const Campaign& campaign);
bool campaignFromJson(const std::string& text, Campaign& out, std::string& error);

/// One header + one row per run. Units are in the column names; a value the
/// run did not measure is an empty field, never 0.
std::string campaignToCsv(const Campaign& campaign);
/// A readable report: metadata, per-run results, incidents, comparison notes
/// and every caveat that applies.
std::string campaignToText(const Campaign& campaign);

} // namespace fleetapex

#endif // FLEET_APEX_BENCHMARK_CAMPAIGN_H
