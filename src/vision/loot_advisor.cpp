#include "vision/loot_advisor.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace rr {

namespace {

std::string FormatMoney(int amount) {
    const bool neg = amount < 0;
    long long v = neg ? -static_cast<long long>(amount) : static_cast<long long>(amount);
    std::string digits = std::to_string(v);
    std::string formatted;
    int count = 0;
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
        if (count > 0 && (count % 3) == 0) {
            formatted.push_back(',');
        }
        formatted.push_back(*it);
        ++count;
    }
    std::reverse(formatted.begin(), formatted.end());
    return (neg ? "-$" : "$") + formatted;
}

int PriorityRank(LootPriority p) noexcept {
    switch (p) {
        case LootPriority::CollectionNeeded: return 4;
        case LootPriority::HeistBarter:      return 3;
        case LootPriority::HighValueSlot:    return 2;
        case LootPriority::Neutral:          return 1;
        case LootPriority::LowValueDrop:     return 0;
        default:                             return 1;
    }
}

} // namespace

double LootAdvisor::ComputeValuePerSlot(const Item& item) noexcept {
    if (item.value_per_slot > 0.0) {
        return item.value_per_slot;
    }
    const int slots = std::max(1, item.Slots());
    return static_cast<double>(std::max(0, item.sell_price)) / static_cast<double>(slots);
}

void LootAdvisor::CalibrateFromCatalog(const std::vector<Item>& catalog) {
    std::vector<double> priced_vps;
    priced_vps.reserve(catalog.size());
    for (const auto& item : catalog) {
        const double vps = ComputeValuePerSlot(item);
        if (vps > 0.0) {
            priced_vps.push_back(vps);
        }
    }
    if (priced_vps.size() < 20) {
        return; // Keep deterministic default thresholds for small/synthetic catalogs
    }
    std::sort(priced_vps.begin(), priced_vps.end());
    const size_t n = priced_vps.size();
    const size_t low_idx = std::min(n - 1, (n * 30) / 100);
    const size_t high_idx = std::min(n - 1, (n * 75) / 100);
    config_.low_value_per_slot_threshold = priced_vps[low_idx];
    config_.high_value_per_slot_threshold = std::max(priced_vps[high_idx],
                                                     config_.low_value_per_slot_threshold + 1.0);
}

ScanBox LootAdvisor::EvaluateItem(const MatchedLootCandidate& candidate,
                                  const std::vector<CollectionSet>& collections,
                                  const std::vector<Heist>& heists,
                                  const std::string& lang) const {
    const bool is_tr = (lang == "tr");
    const Item& item = candidate.item;
    const double vps = ComputeValuePerSlot(item);

    ScanBox box{};
    box.x = candidate.x;
    box.y = candidate.y;
    box.w = candidate.w;
    box.h = candidate.h;
    box.item_slug = item.slug;
    box.display_name = item.DisplayName(lang);
    box.value_per_slot = vps;
    box.sell_price = item.sell_price;
    box.confidence = candidate.confidence;

    // 1. Highest override priority: Incomplete Collection Table set requirement.
    const CollectionSet* best_collection = nullptr;
    int best_remaining = 0;
    for (const auto& set : collections) {
        if (set.IsComplete()) {
            continue;
        }
        for (const auto& req : set.items) {
            if (req.RemainingQty() <= 0) {
                continue;
            }
            if (!item.slug.empty() && req.item_slug == item.slug) {
                if (!best_collection || set.payout_value > best_collection->payout_value) {
                    best_collection = &set;
                    best_remaining = req.RemainingQty();
                }
            }
        }
    }

    if (best_collection != nullptr) {
        box.priority = LootPriority::CollectionNeeded;
        box.tag = is_tr ? "KOLEKSİYON" : "COLLECTION";
        const std::string& set_name = best_collection->DisplayName(lang);
        if (is_tr) {
            box.advice = set_name + " için " + std::to_string(best_remaining) + "x gerekli";
        } else {
            box.advice = "Need " + std::to_string(best_remaining) + "x for " + set_name;
        }
        return box;
    }

    // 2. Second priority: Active pinned Heist / Barter requirement.
    const Heist* matched_heist = nullptr;
    const HeistRequirement* matched_req = nullptr;
    for (const auto& heist : heists) {
        if (!heist.pinned) {
            continue;
        }
        for (const auto& req : heist.requirements) {
            if (!item.slug.empty() && req.item_slug == item.slug) {
                matched_heist = &heist;
                matched_req = &req;
                break;
            }
        }
        if (matched_heist != nullptr) {
            break;
        }
    }

    if (matched_heist != nullptr && matched_req != nullptr) {
        box.priority = LootPriority::HeistBarter;
        box.tag = is_tr ? "SOYGUN / TAKAS" : "HEIST / BARTER";
        const std::string role_suffix = matched_req->role.empty() ? "" : (" (" + matched_req->role + ")");
        const int qty = std::max(1, matched_req->qty);
        if (is_tr) {
            box.advice = matched_heist->name + " için " +
                         (qty > 1 ? (std::to_string(qty) + "x ") : "") + "gerekli" + role_suffix;
        } else {
            box.advice = (qty > 1 ? ("Need " + std::to_string(qty) + "x for ") : "Needed for ") +
                         matched_heist->name + role_suffix;
        }
        return box;
    }

    // 3. Value-per-Slot tier classification.
    const int vps_rounded = static_cast<int>(std::lround(vps));
    if (vps >= config_.high_value_per_slot_threshold) {
        box.priority = LootPriority::HighValueSlot;
        box.tag = is_tr ? "YÜKSEK DEĞER" : "HIGH $/SLOT";
        if (is_tr) {
            box.advice = "Tut: " + FormatMoney(vps_rounded) + "/slot";
        } else {
            box.advice = "Keep: " + FormatMoney(vps_rounded) + "/slot";
        }
    } else if (vps <= config_.low_value_per_slot_threshold) {
        box.priority = LootPriority::LowValueDrop;
        box.tag = is_tr ? "BIRAKILABİLİR" : "LOW $/SLOT";
        if (is_tr) {
            box.advice = "Düşük verim: " + FormatMoney(vps_rounded) + "/slot";
        } else {
            box.advice = "Drop candidate: " + FormatMoney(vps_rounded) + "/slot";
        }
    } else {
        box.priority = LootPriority::Neutral;
        box.tag = FormatMoney(vps_rounded) + "/slot";
        if (is_tr) {
            box.advice = "Orta değer (" + FormatMoney(vps_rounded) + "/slot)";
        } else {
            box.advice = "Mid value (" + FormatMoney(vps_rounded) + "/slot)";
        }
    }

    return box;
}

std::string LootAdvisor::GenerateDropKeepSummary(const std::vector<ScanBox>& boxes,
                                                 const std::string& lang) {
    if (boxes.empty()) {
        return {};
    }
    const bool is_tr = (lang == "tr");

    // Find weakest droppable item (LowValueDrop with lowest value_per_slot).
    const ScanBox* drop_candidate = nullptr;
    for (const auto& box : boxes) {
        if (box.priority == LootPriority::LowValueDrop) {
            if (!drop_candidate || box.value_per_slot < drop_candidate->value_per_slot ||
                (box.value_per_slot == drop_candidate->value_per_slot && box.sell_price < drop_candidate->sell_price)) {
                drop_candidate = &box;
            }
        }
    }

    // Find strongest keepable item (highest priority tier, tie-broken by value_per_slot).
    const ScanBox* keep_candidate = nullptr;
    for (const auto& box : boxes) {
        if (&box == drop_candidate) {
            continue;
        }
        if (box.priority == LootPriority::LowValueDrop) {
            continue;
        }
        if (!keep_candidate) {
            keep_candidate = &box;
            continue;
        }
        const int r_cur = PriorityRank(box.priority);
        const int r_best = PriorityRank(keep_candidate->priority);
        if (r_cur > r_best || (r_cur == r_best && box.value_per_slot > keep_candidate->value_per_slot)) {
            keep_candidate = &box;
        }
    }

    if (drop_candidate && keep_candidate) {
        const int price_delta = keep_candidate->sell_price - drop_candidate->sell_price;
        const int vps_delta = static_cast<int>(std::lround(keep_candidate->value_per_slot - drop_candidate->value_per_slot));

        std::string delta_str;
        if (price_delta > 0) {
            delta_str = "+" + FormatMoney(price_delta);
        } else if (vps_delta > 0) {
            delta_str = "+" + FormatMoney(vps_delta) + "/slot";
        } else if (keep_candidate->priority == LootPriority::CollectionNeeded) {
            delta_str = is_tr ? "Koleksiyon" : "Collection";
        } else if (keep_candidate->priority == LootPriority::HeistBarter) {
            delta_str = is_tr ? "Soygun" : "Heist";
        } else {
            delta_str = "+$0";
        }

        if (is_tr) {
            return "Bırak: " + drop_candidate->display_name + " -> Tut: " +
                   keep_candidate->display_name + " (" + delta_str + ")";
        }
        return "Drop " + drop_candidate->display_name + " -> Keep " +
               keep_candidate->display_name + " (" + delta_str + ")";
    }

    // No low-value item to drop, but highlight highest priority collection/heist item if present.
    if (keep_candidate && keep_candidate->priority == LootPriority::CollectionNeeded) {
        if (is_tr) {
            return "Tut: " + keep_candidate->display_name + " (Koleksiyon gerekli)";
        }
        return "Keep " + keep_candidate->display_name + " (Collection needed)";
    }

    if (keep_candidate && keep_candidate->priority == LootPriority::HeistBarter) {
        if (is_tr) {
            return "Tut: " + keep_candidate->display_name + " (Soygun/Takas)";
        }
        return "Keep " + keep_candidate->display_name + " (Heist/Barter)";
    }

    return {};
}

ScanResult LootAdvisor::BuildScanResult(const std::vector<MatchedLootCandidate>& candidates,
                                        const std::vector<CollectionSet>& collections,
                                        const std::vector<Heist>& heists,
                                        const std::string& lang,
                                        double elapsed_ms) const {
    ScanResult result{};
    result.valid = true;
    result.elapsed_ms = elapsed_ms;
    result.boxes.reserve(candidates.size());

    int total_value = 0;
    for (const auto& candidate : candidates) {
        ScanBox box = EvaluateItem(candidate, collections, heists, lang);
        total_value += std::max(0, box.sell_price);
        result.boxes.push_back(std::move(box));
    }

    result.total_estimated_value = total_value;
    result.drop_keep_summary = GenerateDropKeepSummary(result.boxes, lang);
    return result;
}

} // namespace rr
