#pragma once

#include "data/models.h"

#include <string>
#include <vector>

namespace rr::calc {

// ---- Value-per-Slot ----
double ComputeValuePerSlot(int sell_price, int width, int height);
std::vector<Item> RankByValuePerSlot(const std::vector<Item>& items, int limit = 0);

// ---- Weapon DPS & TTK ----
void ComputeWeaponMetrics(WeaponStats& weapon, double target_hp = 100.0);

struct WeaponComparison {
    double dps_body_diff = 0.0;
    double dps_head_diff = 0.0;
    double ttk_body_diff = 0.0;   // Negative means A kills faster than B
    double ttk_head_diff = 0.0;
    int shots_to_kill_body_a = 0;
    int shots_to_kill_body_b = 0;
    int shots_to_kill_head_a = 0;
    int shots_to_kill_head_b = 0;
    double mag_damage_a = 0.0;
    double mag_damage_b = 0.0;
    double sustained_dps_a = 0.0; // Includes reload time
    double sustained_dps_b = 0.0;
};

WeaponComparison CompareWeapons(const WeaponStats& a,
                                const WeaponStats& b,
                                double target_hp = 100.0);

// ---- Grow Room Calculator ----
struct GrowRoomInput {
    int pot_count = 4;
    int seed_cost_each = 500;
    int yield_per_pot = 1;
    int sell_price_per_unit = 2500;
    int base_cycle_minutes = 30;
    int speed_upgrade_level = 0; // 0..5
    int yield_upgrade_level = 0; // 0..5
    double speed_reduction_per_level = 0.10; // Editable rate per upgrade level
    double yield_bonus_per_level = 0.20;
};

struct GrowRoomResult {
    double effective_cycle_minutes = 0.0;
    double total_units = 0.0;
    double gross_revenue = 0.0;
    double total_seed_cost = 0.0;
    double net_profit_per_cycle = 0.0;
    double net_profit_per_hour = 0.0;
    std::string source_note;
};

GrowRoomResult CalculateGrowRoom(const GrowRoomInput& input);

// ---- Chemical Lab Calculator ----
struct ChemLabInput {
    int batch_count = 1;
    int input_material_cost = 4000;
    int output_units_per_batch = 1;
    int output_sell_price = 12000;
    int base_brew_minutes = 20;
    int lab_upgrade_level = 0; // 0..5
    double speed_reduction_per_level = 0.10;
    double quality_bonus_per_level = 0.10;
};

struct ChemLabResult {
    double effective_brew_minutes = 0.0;
    double gross_revenue = 0.0;
    double total_cost = 0.0;
    double net_profit_per_batch = 0.0;
    double net_profit_per_hour = 0.0;
    double roi_percent = 0.0;
    std::string source_note;
};

ChemLabResult CalculateChemLab(const ChemLabInput& input);

// ---- Jail Time & Bail Calculator ----
struct JailInput {
    int wanted_stars = 1; // 1..5
    int base_sentence_sec = 180;
    int extra_sec_per_star = 60;
    int bail_per_minute = 1500;
    int lawyer_upgrade_level = 0; // 0..5
    double reduction_per_level = 0.10;
    int tasks_completed = 0;
    int sec_reduced_per_task = 20;
};

struct JailResult {
    int raw_sentence_sec = 0;
    int effective_sentence_sec = 0;
    int estimated_bail_cost = 0;
    double cost_per_minute_saved = 0.0;
    std::string source_note;
};

JailResult CalculateJailTime(const JailInput& input);

// ---- Clan Business Calculator ----
struct ClanBusinessInput {
    int business_level = 1; // 1..10
    int member_count = 4;
    int base_hourly_income = 15000;
    double level_multiplier_step = 0.25;
    int upkeep_per_hour = 3000;
    double clan_tax_percent = 10.0;
    int hours_active = 4;
};

struct ClanBusinessResult {
    double gross_hourly = 0.0;
    double net_hourly = 0.0;
    double clan_treasury_hourly = 0.0;
    double per_member_hourly = 0.0;
    double total_net_for_period = 0.0;
    std::string source_note;
};

ClanBusinessResult CalculateClanBusiness(const ClanBusinessInput& input);

// ---- Heist / Raid Cost-Profit Calculator ----
struct HeistProfitInput {
    int potential_payout = 0;
    int required_gear_cost = 0;
    int ammo_and_meds_cost = 0;
    int team_size = 1;
    double success_rate_percent = 70.0;
    double fence_cut_percent = 0.0;
};

struct HeistProfitResult {
    int total_investment = 0;
    double gross_after_cut = 0.0;
    double net_profit_on_success = 0.0;
    double expected_value = 0.0;
    double per_player_profit = 0.0;
    double roi_percent = 0.0;
    std::string source_note;
};

HeistProfitResult CalculateHeistProfit(const HeistProfitInput& input);

} // namespace rr::calc
