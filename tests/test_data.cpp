#include "data/api_sync.h"
#include "data/calculators.h"
#include "data/database.h"
#include "data/i18n.h"
#include "data/models.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    } else {
        std::cout << "[PASS] " << msg << "\n";
    }
}

bool Approx(double a, double b, double eps = 0.05) {
    return std::fabs(a - b) <= eps;
}

std::filesystem::path FindDataDir() {
    std::vector<std::filesystem::path> candidates = {
        std::filesystem::current_path() / "data",
        std::filesystem::current_path().parent_path() / "data",
        std::filesystem::current_path().parent_path().parent_path() / "data",
        std::filesystem::path("C:/Users/bless/Projects/robrun-assistant/data"),
    };
    for (const auto& p : candidates) {
        if (std::filesystem::exists(p / "robrun_seed.sqlite") &&
            std::filesystem::exists(p / "i18n" / "en.json")) {
            return p;
        }
    }
    return std::filesystem::current_path() / "data";
}

} // namespace

int main() {
    const auto data_dir = FindDataDir();
    const auto seed_path = data_dir / "robrun_seed.sqlite";
    const auto i18n_dir = data_dir / "i18n";

    std::cout << "Using data dir: " << data_dir.string() << "\n";
    Check(std::filesystem::exists(seed_path), "Seed SQLite file exists");

    // Create isolated temporary working DB for persistence tests
    const auto tmp_db = std::filesystem::temp_directory_path() / "robrun_test_data_unit.sqlite";
    std::error_code ec;
    std::filesystem::remove(tmp_db, ec);
    std::filesystem::remove(tmp_db.string() + "-wal", ec);
    std::filesystem::remove(tmp_db.string() + "-shm", ec);

    // 1. Database Seed Integrity
    {
        rr::Database db;
        Check(db.Open(tmp_db, seed_path), "Database::Open with seed succeeds");
        Check(db.GetItemCount() == 482, "Item count == 482 (actual: " + std::to_string(db.GetItemCount()) + ")");
        Check(db.GetHeistCount() == 28, "Heist count == 28 (actual: " + std::to_string(db.GetHeistCount()) + ")");
        Check(db.GetWeaponCount() == 46, "Weapon count == 46 (actual: " + std::to_string(db.GetWeaponCount()) + ")");
        Check(db.GetCollectionCount() == 34, "Collection count == 34 (actual: " + std::to_string(db.GetCollectionCount()) + ")");

        const auto attr = db.GetMeta("attribution");
        Check(attr.find("metaforge.app") != std::string::npos, "Attribution contains metaforge.app");

        // Verify real item parsed dimensions & value_per_slot
        const auto rc = db.GetItemBySlug("rc-5-56-mk1");
        Check(rc.has_value(), "Item rc-5-56-mk1 found");
        if (rc) {
            Check(rc->width == 4 && rc->height == 2, "rc-5-56-mk1 size is 4x2");
            Check(rc->sell_price == 12800, "rc-5-56-mk1 sell_price == 12800");
            Check(Approx(rc->value_per_slot, 1600.0, 0.01), "rc-5-56-mk1 value_per_slot == 1600.0");
        }

        // Verify real heist with lat/lng & complete v2.0.0 breakdown
        const auto bank = db.GetHeistBySlug("looty-bay-bank");
        Check(bank.has_value(), "Heist looty-bay-bank found");
        if (bank) {
            Check(bank->potential_value > 1000000, "Looty Bay Bank potential value > $1M");
            Check(std::fabs(bank->map_lat) > 1.0 && std::fabs(bank->map_lng) > 1.0,
                  "Looty Bay Bank has real map coordinates");
            Check(!bank->requirements.empty(), "Looty Bay Bank has required gear entries");
            Check(bank->drill_count == 13 && bank->mini_drill_count == 3,
                  "Looty Bay Bank drill_count=13 & mini_drill_count=3");
            Check(bank->guaranteed_cash_min >= 350000 && !bank->guaranteed_loot.empty(),
                  "Looty Bay Bank has guaranteed cash & guaranteed loot items");
            Check(!bank->spots.empty() && bank->spots_count >= 28,
                  "Looty Bay Bank has parsed HeistSpot entries");
            Check(!bank->best_find_icon.empty() && !bank->requirements[0].icon_slug.empty(),
                  "Looty Bay Bank has real best_find_icon and requirement icon_slug");
        }

        const auto police = db.GetHeistBySlug("police-station");
        Check(police.has_value(), "Heist police-station found");
        if (police) {
            Check(police->usb_count == 2 && !police->usb_info.empty(),
                  "Police Station requires 2 USB Hacking Tools");
            Check(police->mini_drill_count == 3 && police->camera_count >= 1,
                  "Police Station has 3 mini-drill safes & camera count");
        }

        // Verify real map markers across all 4 maps
        const auto markers = db.GetMapMarkers("looty_bay");
        Check(markers.size() >= 100, "Looty Bay map has >= 100 real markers (heists/safes/ATMs/doors)");
        Check(!db.GetMapMarkers("sales_center").empty(), "Sales Center has real map markers");
        Check(!db.GetMapMarkers("lennys_motel").empty(), "Lenny's Motel has real map markers");
        Check(!db.GetMapMarkers("prison").empty(), "Prison has real map markers");

        // Verify real downloaded icons & stitched map PNGs on disk
        const auto assets_dir = data_dir.parent_path() / "assets";
        Check(std::filesystem::exists(assets_dir / "maps" / "looty_bay.png"), "Real looty_bay.png map exists");
        Check(std::filesystem::exists(assets_dir / "maps" / "sales_center.png"), "Real sales_center.png map exists");
        Check(std::filesystem::exists(assets_dir / "maps" / "lennys_motel.png"), "Real lennys_motel.png map exists");
        Check(std::filesystem::exists(assets_dir / "maps" / "prison.png"), "Real prison.png map exists");
        Check(std::filesystem::exists(assets_dir / "icons" / "gold_bar_1.png"), "Real gold_bar_1.png icon exists");
        Check(std::filesystem::exists(assets_dir / "icons" / "drill_1.png"), "Real drill_1.png icon exists");
        Check(std::filesystem::exists(assets_dir / "icons" / "mini_drill_1.png"), "Real mini_drill_1.png icon exists");

        // Verify FFmpeg defaults OFF & INSERT menu hotkey default
        const auto settings = db.LoadSettings();
        Check(!settings.ffmpeg_enabled, "AppSettings::ffmpeg_enabled defaults to false");
        Check(settings.language == "en", "AppSettings::language defaults to 'en'");
        Check(settings.hotkey_menu == "Insert", "AppSettings::hotkey_menu defaults to 'Insert'");
        Check(settings.show_pinned_heist_hud && settings.show_status_pill,
              "v2.0.0 HUD toggles default to true");

        // 2. Collection Progress Persistence & Icon Hydration
        const auto cols = db.GetAllCollections();
        Check(cols.size() == 34, "GetAllCollections returns 34 sets");
        Check(!cols.empty() && !cols[0].items.empty() && !cols[0].items[0].icon_slug.empty(),
              "First collection has items with real icon_slug");
        const int test_set_id = cols[0].id;
        const std::string test_item_slug = cols[0].items[0].item_slug;
        Check(db.UpdateCollectionProgress(test_set_id, test_item_slug, 1),
              "UpdateCollectionProgress succeeds");

        // Pin heist, add custom marker, add timer, add run, save settings
        Check(db.SetHeistPinned("looty-bay-bank", true), "SetHeistPinned succeeds");
        rr::MapMarker custom_pin;
        custom_pin.map_id = "looty_bay";
        custom_pin.category = "custom";
        custom_pin.label_en = "Stash Spot";
        custom_pin.label_tr = "Zula Noktası";
        custom_pin.x_norm = 0.42;
        custom_pin.y_norm = 0.63;
        custom_pin.user_created = true;
        const int pin_id = db.AddMapMarker(custom_pin);
        Check(pin_id > 0, "AddMapMarker returns valid ID");

        rr::RunRecord run;
        run.started_at = "2026-12-18T11:00:00Z";
        run.ended_at = "2026-12-18T11:18:00Z";
        run.duration_sec = 1080;
        run.outcome = "Extracted";
        run.avg_ping = 43;
        run.server_region = "eu-0";
        run.estimated_loot_value = 95000;
        const int run_id = db.InsertRun(run);
        Check(run_id > 0, "InsertRun returns valid ID");

        rr::AppSettings modified = settings;
        modified.language = "tr";
        modified.reduce_motion = true;
        Check(db.SaveSettings(modified), "SaveSettings succeeds");
        db.Close();

        // Reopen and verify persistence
        rr::Database db2;
        Check(db2.Open(tmp_db, seed_path), "Reopen persisted DB succeeds");
        const auto cols2 = db2.GetAllCollections();
        bool found_updated = false;
        for (const auto& s : cols2) {
            if (s.id == test_set_id) {
                for (const auto& req : s.items) {
                    if (req.item_slug == test_item_slug && req.owned_qty == 1) {
                        found_updated = true;
                    }
                }
            }
        }
        Check(found_updated, "Collection owned_qty persisted across reopen");
        Check(db2.GetPinnedHeistSlugs().count("looty-bay-bank") == 1, "Pinned heist persisted");
        Check(db2.GetAllRuns().size() == 1, "RunRecord persisted");
        const auto s2 = db2.LoadSettings();
        Check(s2.language == "tr" && s2.reduce_motion && !s2.ffmpeg_enabled,
              "Settings persisted cleanly with ffmpeg still OFF");

        // 3. Weapon DPS / TTK Math
        const auto w_rc = db2.GetWeaponBySlug("rc-5-56-mk1");
        const auto w_ap = db2.GetWeaponBySlug("ap-scalar-mk1");
        Check(w_rc.has_value() && w_ap.has_value(), "Both rc-5-56-mk1 and ap-scalar-mk1 exist in weapons table");
        if (w_rc && w_ap) {
            rr::WeaponStats copy = *w_rc;
            rr::calc::ComputeWeaponMetrics(copy, 100.0);
            Check(Approx(copy.dps_body, 177.78, 0.2), "rc-5-56-mk1 DPS body ~177.78");
            Check(Approx(copy.dps_head, 266.67, 0.2), "rc-5-56-mk1 DPS head ~266.67");
            Check(Approx(copy.ttk_100_body, 0.54, 0.01), "rc-5-56-mk1 TTK body ~0.54s");
            Check(Approx(copy.ttk_100_head, 0.36, 0.01), "rc-5-56-mk1 TTK head ~0.36s");

            const auto cmp = rr::calc::CompareWeapons(*w_ap, *w_rc, 100.0);
            Check(cmp.dps_body_diff > 0.0, "AP Scalar has higher body DPS than RC 5.56 Mk1");
            Check(cmp.ttk_body_diff < 0.0, "AP Scalar kills 100 HP faster than RC 5.56 Mk1");
        }

        // 4. Value-per-Slot Math & Ranking
        Check(Approx(rr::calc::ComputeValuePerSlot(12800, 4, 2), 1600.0, 0.001),
              "ComputeValuePerSlot(12800, 4, 2) == 1600.0");
        const auto ranked = rr::calc::RankByValuePerSlot(db2.GetAllItems(), 10);
        Check(ranked.size() == 10 && ranked.front().value_per_slot >= ranked.back().value_per_slot,
              "RankByValuePerSlot sorts descending");

        // 5. Business & Heist Calculators
        rr::calc::GrowRoomInput grow;
        grow.pot_count = 6;
        grow.seed_cost_each = 0;
        grow.yield_per_pot = 3;
        grow.sell_price_per_unit = 4000;
        grow.base_cycle_minutes = 60;
        grow.speed_upgrade_level = 5; // 50% -> 30 min
        const auto grow_res = rr::calc::CalculateGrowRoom(grow);
        Check(Approx(grow_res.effective_cycle_minutes, 30.0, 0.01), "GrowRoom 50% speed reduction -> 30 min");
        Check(Approx(grow_res.net_profit_per_hour, 144000.0, 1.0), "GrowRoom hourly profit math accurate");

        rr::calc::ChemLabInput chem;
        chem.batch_count = 1;
        chem.input_material_cost = 15000;
        chem.output_units_per_batch = 1;
        chem.output_sell_price = 75000;
        chem.base_brew_minutes = 60;
        const auto chem_res = rr::calc::CalculateChemLab(chem);
        Check(Approx(chem_res.net_profit_per_batch, 60000.0, 0.01), "ChemLab net profit == $60,000");
        Check(Approx(chem_res.roi_percent, 400.0, 0.01), "ChemLab ROI == 400%");

        rr::calc::JailInput jail;
        jail.wanted_stars = 3;
        jail.base_sentence_sec = 180;
        jail.extra_sec_per_star = 60;
        const auto jail_res = rr::calc::CalculateJailTime(jail);
        Check(jail_res.effective_sentence_sec == 360, "Jail sentence == 360s");

        rr::calc::ClanBusinessInput clan;
        clan.business_level = 1;
        clan.member_count = 4;
        clan.base_hourly_income = 20000;
        clan.upkeep_per_hour = 4000;
        clan.clan_tax_percent = 25.0;
        const auto clan_res = rr::calc::CalculateClanBusiness(clan);
        Check(Approx(clan_res.per_member_hourly, 3000.0, 0.01), "Clan business per-member hourly == $3,000");

        rr::calc::HeistProfitInput hp;
        hp.potential_payout = 100000;
        hp.required_gear_cost = 20000;
        hp.ammo_and_meds_cost = 5000;
        hp.success_rate_percent = 50.0;
        const auto hp_res = rr::calc::CalculateHeistProfit(hp);
        Check(Approx(hp_res.expected_value, 25000.0, 0.01), "Heist EV == $25,000");

        db2.Close();
    }

    // 6. EN & TR I18n Parity
    {
        auto& i18n = rr::I18n::Instance();
        Check(i18n.LoadDirectory(i18n_dir), "I18n::LoadDirectory succeeds");
        const auto en_keys = i18n.GetKeys("en");
        const auto tr_keys = i18n.GetKeys("tr");
        Check(en_keys.size() >= 200, "EN i18n has >= 200 keys (" + std::to_string(en_keys.size()) + ")");
        Check(en_keys == tr_keys, "EN and TR i18n have 100% matching key parity");

        Check(i18n.SetLanguage("en"), "Switch language to EN");
        Check(std::string(rr::I18n::T("nav.items")) == "Items Database", "EN translation lookup works");

        Check(i18n.SetLanguage("tr"), "Switch language to TR");
        Check(std::string(rr::I18n::T("nav.items")) == "Eşya Veritabanı", "TR translation lookup works");

        const auto formatted = rr::I18n::Format("scanner.drop_keep_fmt",
                                                {{"drop", "Bandage"}, {"keep", "Gold Bar"}, {"delta", "50000"}});
        Check(formatted.find("Gold Bar") != std::string::npos && formatted.find("50000") != std::string::npos,
              "I18n::Format substitutes placeholders");
    }

    // Cleanup temp DB
    std::filesystem::remove(tmp_db, ec);
    std::filesystem::remove(tmp_db.string() + "-wal", ec);
    std::filesystem::remove(tmp_db.string() + "-shm", ec);

    if (g_failures > 0) {
        std::cerr << "\nFAILED with " << g_failures << " failure(s).\n";
        return 1;
    }
    std::cout << "\nALL DATA TESTS PASSED!\n";
    return 0;
}
