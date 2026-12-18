#pragma once

#include "data/models.h"

#include <string>
#include <vector>

namespace rr {

struct MatchedLootCandidate {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    Item item;
    float confidence = 0.0f;
};

struct LootAdvisorConfig {
    double high_value_per_slot_threshold = 1500.0;
    double low_value_per_slot_threshold = 350.0;
};

// Evaluates matched items against incomplete Collection Table sets, active pinned
// Heist/Barter targets, and Value-per-Slot rankings, and generates concise EN/TR
// "Drop X -> Keep Y (+$delta)" backpack optimization recommendations.
class LootAdvisor {
public:
    LootAdvisor() = default;

    // Calibrates Value-per-Slot tier thresholds from the full catalog when >= 20 priced items exist.
    void CalibrateFromCatalog(const std::vector<Item>& catalog);

    void SetConfig(const LootAdvisorConfig& config) noexcept { config_ = config; }
    const LootAdvisorConfig& Config() const noexcept { return config_; }

    // Evaluates a single matched item candidate into a prioritized ScanBox.
    ScanBox EvaluateItem(const MatchedLootCandidate& candidate,
                         const std::vector<CollectionSet>& collections,
                         const std::vector<Heist>& heists,
                         const std::string& lang = "en") const;

    // Evaluates all matched candidates into a complete ScanResult with Drop/Keep summary.
    ScanResult BuildScanResult(const std::vector<MatchedLootCandidate>& candidates,
                               const std::vector<CollectionSet>& collections,
                               const std::vector<Heist>& heists,
                               const std::string& lang = "en",
                               double elapsed_ms = 0.0) const;

    // Generates concise EN/TR "Drop X -> Keep Y (+$delta)" optimization advice.
    static std::string GenerateDropKeepSummary(const std::vector<ScanBox>& boxes,
                                               const std::string& lang = "en");

    // Computes canonical Value-per-Slot = sell_price / max(1, width * height).
    static double ComputeValuePerSlot(const Item& item) noexcept;

private:
    LootAdvisorConfig config_{};
};

} // namespace rr
