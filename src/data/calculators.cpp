#include "data/calculators.h"

#include <algorithm>
#include <cmath>

namespace rr::calc {

namespace {

double Round2(double v) {
    return std::round(v * 100.0) / 100.0;
}

double Round4(double v) {
    return std::round(v * 10000.0) / 10000.0;
}

double ComputeSustainedDps(const WeaponStats& w) {
    if (w.damage <= 0.0 || w.rpm <= 0.0 || w.mag_size <= 0) {
        return 0.0;
    }
    const double mag_damage = w.damage * static_cast<double>(w.mag_size);
    const double firing_time = (w.mag_size > 1)
        ? static_cast<double>(w.mag_size - 1) * (60.0 / w.rpm)
        : 0.0;
    const double cycle_time = firing_time + std::max(0.0, w.reload_s);
    if (cycle_time <= 1e-9) {
        return w.dps_body;
    }
    return Round2(mag_damage / cycle_time);
}

} // namespace

double ComputeValuePerSlot(int sell_price, int width, int height) {
    if (sell_price <= 0) {
        return 0.0;
    }
    const int slots = std::max(1, std::max(1, width) * std::max(1, height));
    return Round2(static_cast<double>(sell_price) / static_cast<double>(slots));
}

std::vector<Item> RankByValuePerSlot(const std::vector<Item>& items, int limit) {
    std::vector<Item> ranked = items;
    for (auto& it : ranked) {
        if (it.value_per_slot <= 0.0 && it.sell_price > 0) {
            it.value_per_slot = ComputeValuePerSlot(it.sell_price, it.width, it.height);
        }
    }
    std::sort(ranked.begin(), ranked.end(), [](const Item& a, const Item& b) {
        if (a.value_per_slot != b.value_per_slot) {
            return a.value_per_slot > b.value_per_slot;
        }
        return a.sell_price > b.sell_price;
    });
    if (limit > 0 && static_cast<int>(ranked.size()) > limit) {
        ranked.resize(static_cast<size_t>(limit));
    }
    return ranked;
}

void ComputeWeaponMetrics(WeaponStats& weapon, double target_hp) {
    const double hp = std::max(1.0, target_hp);
    const double hs = std::max(1.0, weapon.headshot_mult);
    if (weapon.damage > 0.0 && weapon.rpm > 0.0) {
        weapon.dps_body = Round2(weapon.damage * weapon.rpm / 60.0);
        weapon.dps_head = Round2(weapon.damage * hs * weapon.rpm / 60.0);

        const int shots_body = std::max(1, static_cast<int>(std::ceil(hp / weapon.damage)));
        const int shots_head = std::max(1, static_cast<int>(std::ceil(hp / (weapon.damage * hs))));
        const double shot_interval = 60.0 / weapon.rpm;

        weapon.ttk_100_body = Round4(static_cast<double>(shots_body - 1) * shot_interval);
        weapon.ttk_100_head = Round4(static_cast<double>(shots_head - 1) * shot_interval);
    } else {
        weapon.dps_body = 0.0;
        weapon.dps_head = 0.0;
        weapon.ttk_100_body = 0.0;
        weapon.ttk_100_head = 0.0;
    }
}

WeaponComparison CompareWeapons(const WeaponStats& a,
                                const WeaponStats& b,
                                double target_hp) {
    WeaponStats wa = a;
    WeaponStats wb = b;
    ComputeWeaponMetrics(wa, target_hp);
    ComputeWeaponMetrics(wb, target_hp);

    const double hp = std::max(1.0, target_hp);
    WeaponComparison cmp;
    cmp.dps_body_diff = Round2(wa.dps_body - wb.dps_body);
    cmp.dps_head_diff = Round2(wa.dps_head - wb.dps_head);
    cmp.ttk_body_diff = Round4(wa.ttk_100_body - wb.ttk_100_body);
    cmp.ttk_head_diff = Round4(wa.ttk_100_head - wb.ttk_100_head);

    if (wa.damage > 0.0) {
        cmp.shots_to_kill_body_a = std::max(1, static_cast<int>(std::ceil(hp / wa.damage)));
        cmp.shots_to_kill_head_a = std::max(
            1, static_cast<int>(std::ceil(hp / (wa.damage * std::max(1.0, wa.headshot_mult)))));
    }
    if (wb.damage > 0.0) {
        cmp.shots_to_kill_body_b = std::max(1, static_cast<int>(std::ceil(hp / wb.damage)));
        cmp.shots_to_kill_head_b = std::max(
            1, static_cast<int>(std::ceil(hp / (wb.damage * std::max(1.0, wb.headshot_mult)))));
    }

    cmp.mag_damage_a = Round2(wa.damage * static_cast<double>(std::max(0, wa.mag_size)));
    cmp.mag_damage_b = Round2(wb.damage * static_cast<double>(std::max(0, wb.mag_size)));
    cmp.sustained_dps_a = ComputeSustainedDps(wa);
    cmp.sustained_dps_b = ComputeSustainedDps(wb);
    return cmp;
}

GrowRoomResult CalculateGrowRoom(const GrowRoomInput& input) {
    GrowRoomResult out;
    const int pots = std::max(1, input.pot_count);
    const int base_min = std::max(1, input.base_cycle_minutes);
    const int speed_lvl = std::clamp(input.speed_upgrade_level, 0, 5);
    const int yield_lvl = std::clamp(input.yield_upgrade_level, 0, 5);

    const double speed_factor = std::clamp(1.0 - speed_lvl * std::max(0.0, input.speed_reduction_per_level), 0.25, 1.0);
    const double yield_factor = 1.0 + yield_lvl * std::max(0.0, input.yield_bonus_per_level);

    out.effective_cycle_minutes = Round2(static_cast<double>(base_min) * speed_factor);
    out.total_units = Round2(static_cast<double>(pots) * std::max(1, input.yield_per_pot) * yield_factor);
    out.gross_revenue = Round2(out.total_units * std::max(0, input.sell_price_per_unit));
    out.total_seed_cost = Round2(static_cast<double>(pots) * std::max(0, input.seed_cost_each));
    out.net_profit_per_cycle = Round2(out.gross_revenue - out.total_seed_cost);
    out.net_profit_per_hour = (out.effective_cycle_minutes > 0.0)
        ? Round2(out.net_profit_per_cycle * (60.0 / out.effective_cycle_minutes))
        : 0.0;
    out.source_note =
        "Verified ROB RUN mechanics: 60 min base cycle, 6 bushes/table (36 max/room), "
        "Fan+Pump+UV reduces cycle to ~30 min; bushes regrow automatically (set seed cost to 0 for ongoing cycles). "
        "Source: robruncompanion.com & igamemag.com.";
    return out;
}

ChemLabResult CalculateChemLab(const ChemLabInput& input) {
    ChemLabResult out;
    const int batches = std::max(1, input.batch_count);
    const int base_min = std::max(1, input.base_brew_minutes);
    const int lvl = std::clamp(input.lab_upgrade_level, 0, 5);

    const double speed_factor = std::clamp(1.0 - lvl * std::max(0.0, input.speed_reduction_per_level), 0.30, 1.0);
    const double quality_factor = 1.0 + lvl * std::max(0.0, input.quality_bonus_per_level);

    out.effective_brew_minutes = Round2(static_cast<double>(base_min) * speed_factor);
    out.total_cost = Round2(static_cast<double>(batches) * std::max(0, input.input_material_cost));
    out.gross_revenue = Round2(static_cast<double>(batches) *
                               std::max(1, input.output_units_per_batch) *
                               std::max(0, input.output_sell_price) * quality_factor);
    out.net_profit_per_batch = Round2(out.gross_revenue - out.total_cost);
    out.net_profit_per_hour = (out.effective_brew_minutes > 0.0)
        ? Round2(out.net_profit_per_batch * (60.0 / out.effective_brew_minutes))
        : 0.0;
    out.roi_percent = (out.total_cost > 0.0)
        ? Round2((out.net_profit_per_batch / out.total_cost) * 100.0)
        : 0.0;
    out.source_note =
        "Verified ROB RUN mechanics: ~60 min Tier 1 reactor cook consuming Reagent Canisters; "
        "regional speed bonuses (20%-24%) shorten cook time. Source: timesaver.gg & igamemag.com.";
    return out;
}

JailResult CalculateJailTime(const JailInput& input) {
    JailResult out;
    const int stars = std::clamp(input.wanted_stars, 0, 10);
    const int lvl = std::clamp(input.lawyer_upgrade_level, 0, 5);
    const int tasks = std::max(0, input.tasks_completed);

    out.raw_sentence_sec = std::max(0, input.base_sentence_sec) +
                           stars * std::max(0, input.extra_sec_per_star);
    const double reduction_factor = std::clamp(1.0 - lvl * std::max(0.0, input.reduction_per_level), 0.25, 1.0);
    const int reduced = static_cast<int>(std::round(static_cast<double>(out.raw_sentence_sec) * reduction_factor));
    const int task_cut = tasks * std::max(0, input.sec_reduced_per_task);
    out.effective_sentence_sec = std::max(0, reduced - task_cut);

    const double minutes = static_cast<double>(out.effective_sentence_sec) / 60.0;
    out.estimated_bail_cost = static_cast<int>(std::round(minutes * std::max(0, input.bail_per_minute)));
    out.cost_per_minute_saved = (minutes > 0.0)
        ? Round2(static_cast<double>(out.estimated_bail_cost) / minutes)
        : 0.0;
    out.source_note =
        "Configurable sentence estimator. Note: ROB RUN also converts bases/cash to sentence & authority on 7-day Federal Raid wipes (timesaver.gg / robruncompanion.com).";
    return out;
}

ClanBusinessResult CalculateClanBusiness(const ClanBusinessInput& input) {
    ClanBusinessResult out;
    const int level = std::max(1, input.business_level);
    const int members = std::max(1, input.member_count);
    const int hours = std::max(1, input.hours_active);
    const double tax = std::clamp(input.clan_tax_percent, 0.0, 100.0) / 100.0;

    const double mult = 1.0 + static_cast<double>(level - 1) * std::max(0.0, input.level_multiplier_step);
    out.gross_hourly = Round2(static_cast<double>(std::max(0, input.base_hourly_income)) * mult);
    out.net_hourly = Round2(out.gross_hourly - static_cast<double>(std::max(0, input.upkeep_per_hour)));
    out.clan_treasury_hourly = Round2(std::max(0.0, out.net_hourly) * tax);
    const double distributable = out.net_hourly - out.clan_treasury_hourly;
    out.per_member_hourly = Round2(distributable / static_cast<double>(members));
    out.total_net_for_period = Round2(out.net_hourly * static_cast<double>(hours));
    out.source_note =
        "Transparent clan split model (territory business revenue - upkeep - clan treasury cut / active members). Adjust rates to match your clan governance.";
    return out;
}

HeistProfitResult CalculateHeistProfit(const HeistProfitInput& input) {
    HeistProfitResult out;
    const int team = std::max(1, input.team_size);
    const double p = std::clamp(input.success_rate_percent, 0.0, 100.0) / 100.0;
    const double cut = std::clamp(input.fence_cut_percent, 0.0, 100.0) / 100.0;

    out.total_investment = std::max(0, input.required_gear_cost) + std::max(0, input.ammo_and_meds_cost);
    out.gross_after_cut = Round2(static_cast<double>(std::max(0, input.potential_payout)) * (1.0 - cut));
    out.net_profit_on_success = Round2(out.gross_after_cut - static_cast<double>(out.total_investment));
    out.expected_value = Round2(p * out.net_profit_on_success - (1.0 - p) * static_cast<double>(out.total_investment));
    out.per_player_profit = Round2(out.net_profit_on_success / static_cast<double>(team));
    out.roi_percent = (out.total_investment > 0)
        ? Round2((out.net_profit_on_success / static_cast<double>(out.total_investment)) * 100.0)
        : 0.0;
    out.source_note =
        "Expected Value (EV) = P(success) * NetProfit - (1 - P(success)) * GearCost. Pair with MetaForge heist potential payout and required key costs.";
    return out;
}

} // namespace rr::calc
