#include "data/api_sync.h"

#include "data/calculators.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <regex>
#include <sstream>
#include <unordered_map>

#if __has_include(<nlohmann/json.hpp>)
#include <nlohmann/json.hpp>
#else
#include "nlohmann/json.hpp"
#endif

namespace rr {

namespace {

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::string CurrentUtcIso() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm utc_tm{};
    gmtime_s(&utc_tm, &t);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  utc_tm.tm_year + 1900, utc_tm.tm_mon + 1, utc_tm.tm_mday,
                  utc_tm.tm_hour, utc_tm.tm_min, utc_tm.tm_sec);
    return std::string(buf);
}

std::string RarityFromJson(const nlohmann::json& j) {
    if (j.is_number_integer()) {
        switch (j.get<int>()) {
            case 1: return "Common";
            case 2: return "Uncommon";
            case 3: return "Rare";
            case 4: return "Epic";
            case 5: return "Legendary";
            case 6: return "Unique";
            default: return "Standard";
        }
    }
    return "Standard";
}

std::pair<int, int> ParseSizeString(const std::string& size_str) {
    if (size_str.empty()) return {1, 1};
    static const std::regex re(R"((\d+)\D+(\d+))");
    std::smatch m;
    if (std::regex_search(size_str, m, re) && m.size() >= 3) {
        const int w = std::max(1, std::stoi(m[1].str()));
        const int h = std::max(1, std::stoi(m[2].str()));
        return {w, h};
    }
    return {1, 1};
}

std::string JsonStringOr(const nlohmann::json& obj, const char* key, const std::string& def = {}) {
    if (!obj.is_object() || !obj.contains(key)) return def;
    const auto& v = obj[key];
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number_integer()) return std::to_string(v.get<long long>());
    return def;
}

int JsonIntOr(const nlohmann::json& obj, const char* key, int def = 0) {
    if (!obj.is_object() || !obj.contains(key)) return def;
    const auto& v = obj[key];
    if (v.is_number_integer()) return v.get<int>();
    if (v.is_number_float()) return static_cast<int>(v.get<double>());
    return def;
}

double JsonDoubleOr(const nlohmann::json& obj, const char* key, double def = 0.0) {
    if (!obj.is_object() || !obj.contains(key)) return def;
    const auto& v = obj[key];
    if (v.is_number()) return v.get<double>();
    return def;
}

std::string SummarizeBarter(const nlohmann::json& barter) {
    if (!barter.is_object()) return {};
    std::ostringstream oss;
    bool first = true;
    if (barter.contains("parts") && barter["parts"].is_array()) {
        for (const auto& p : barter["parts"]) {
            if (!first) oss << " + ";
            first = false;
            const int qty = std::max(1, JsonIntOr(p, "qty", 1));
            const std::string name = JsonStringOr(p, "name", JsonStringOr(p, "slug", "Item"));
            oss << qty << "x " << name;
        }
    }
    const int cash = JsonIntOr(barter, "cash", 0);
    if (cash > 0) {
        if (!first) oss << " + ";
        oss << "$" << cash;
    }
    return oss.str();
}

std::string SummarizePurchase(const nlohmann::json& purchase) {
    if (!purchase.is_array() || purchase.empty()) return {};
    std::ostringstream oss;
    bool first = true;
    for (const auto& entry : purchase) {
        if (!entry.is_array() || entry.empty()) continue;
        if (!first) oss << " / ";
        first = false;
        oss << (entry[0].is_string() ? entry[0].get<std::string>() : "");
        if (entry.size() >= 2 && entry[1].is_string() && !entry[1].get<std::string>().empty()) {
            oss << " (" << entry[1].get<std::string>() << ")";
        }
    }
    return oss.str();
}

std::string ComputeSecurityLevel(int cameras, int alarms, int open_sec, int potential) {
    if (potential >= 500000 || (cameras >= 4 && alarms >= 1) || open_sec >= 240) return "Maximum";
    if (cameras >= 2 || alarms >= 1 || potential >= 120000) return "High";
    if (cameras >= 1 || potential >= 50000) return "Medium";
    return "Low";
}

} // namespace

ApiSync::~ApiSync() {
    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }
}

bool ApiSync::HttpGet(const std::string& url,
                      std::string& out_body,
                      std::string& out_error,
                      int timeout_ms) {
    out_body.clear();
    out_error.clear();

    const std::wstring wurl = Utf8ToWide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[256]{};
    wchar_t path_buf[2048]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path_buf));

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        out_error = "Invalid URL: " + url;
        return false;
    }

    const std::wstring wua = Utf8ToWide(kUserAgent);
    HINTERNET hSession = WinHttpOpen(wua.c_str(),
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        out_error = "WinHttpOpen failed";
        return false;
    }

    WinHttpSetTimeouts(hSession, timeout_ms, timeout_ms, timeout_ms, timeout_ms);

    HINTERNET hConnect = WinHttpConnect(hSession, uc.lpszHostName, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        out_error = "WinHttpConnect failed";
        return false;
    }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", uc.lpszUrlPath,
                                            nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        out_error = "WinHttpOpenRequest failed";
        return false;
    }

    const wchar_t* headers = L"Accept: application/json\r\n";
    BOOL sent = WinHttpSendRequest(hRequest, headers, static_cast<DWORD>(-1),
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    BOOL received = sent ? WinHttpReceiveResponse(hRequest, nullptr) : FALSE;

    if (!received) {
        out_error = "HTTP request failed for " + url;
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    WinHttpQueryHeaders(hRequest,
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX,
                        &status_code, &status_size, WINHTTP_NO_HEADER_INDEX);

    if (status_code < 200 || status_code >= 300) {
        out_error = "HTTP status " + std::to_string(status_code) + " for " + url;
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
        std::string chunk(avail, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(hRequest, chunk.data(), avail, &read)) {
            break;
        }
        out_body.append(chunk.data(), read);
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return true;
}

SyncResult ApiSync::SyncFromMetaForge(Database& db) {
    SyncResult res;
    res.timestamp_iso = CurrentUtcIso();
    res.attribution = kAttribution;

    if (!db.IsOpen()) {
        res.status_message = "Database is not open.";
        return res;
    }

    std::string items_body, heists_body, weapons_body, shipments_body, err;

    if (!HttpGet(std::string(kMetaForgeBaseUrl) + "/items", items_body, err)) {
        res.status_message = "Items fetch error: " + err;
        return res;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(250));

    if (!HttpGet(std::string(kMetaForgeBaseUrl) + "/heists", heists_body, err)) {
        res.status_message = "Heists fetch error: " + err;
        return res;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(250));

    if (!HttpGet(std::string(kMetaForgeBaseUrl) + "/weapons", weapons_body, err)) {
        res.status_message = "Weapons fetch error: " + err;
        return res;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(250));

    const bool has_shipments = HttpGet(std::string(kMetaForgeBaseUrl) + "/shipments", shipments_body, err);

    try {
        std::unordered_map<std::string, std::pair<std::string, int>> ship_by_slug;
        if (has_shipments && !shipments_body.empty()) {
            const auto ship_json = nlohmann::json::parse(shipments_body);
            const auto& ship_items = ship_json.contains("items") ? ship_json["items"] : nlohmann::json::object();
            if (ship_json.contains("nodes") && ship_json["nodes"].is_array()) {
                res.shipments_synced = static_cast<int>(ship_json["nodes"].size());
                for (const auto& node : ship_json["nodes"]) {
                    const std::string item_id = JsonStringOr(node, "item");
                    if (!item_id.empty() && ship_items.contains(item_id)) {
                        const std::string slug = JsonStringOr(ship_items[item_id], "slug");
                        if (!slug.empty()) {
                            const int t = JsonIntOr(node, "tier", 0);
                            std::string tstr = (t == 1) ? "I" : (t == 2) ? "II" : (t == 3) ? "III" : (t == 4) ? "IV" : "";
                            ship_by_slug[slug] = {tstr, JsonIntOr(node, "cost", 0)};
                        }
                    }
                }
            }
        }

        // Parse items
        const auto items_json = nlohmann::json::parse(items_body);
        std::vector<Item> items;
        std::unordered_map<std::string, Item> item_lookup;
        if (items_json.contains("items") && items_json["items"].is_array()) {
            items.reserve(items_json["items"].size());
            for (const auto& ji : items_json["items"]) {
                Item it;
                it.slug = JsonStringOr(ji, "slug");
                if (it.slug.empty()) continue;
                it.name_en = JsonStringOr(ji, "name", it.slug);
                it.category = JsonStringOr(ji, "category");
                it.item_type = JsonStringOr(ji, "type");
                it.tier = JsonStringOr(ji, "tier");
                it.rarity = ji.contains("rarity") ? RarityFromJson(ji["rarity"]) : "Standard";
                auto [w, h] = ParseSizeString(JsonStringOr(ji, "size"));
                it.width = w;
                it.height = h;
                it.stack_size = std::max(1, JsonIntOr(ji, "stack", 1));
                it.sell_price = JsonIntOr(ji, "sell", 0);
                it.buy_price = JsonIntOr(ji, "buy", 0);
                it.value_per_slot = calc::ComputeValuePerSlot(it.sell_price, it.width, it.height);
                it.icon_slug = JsonStringOr(ji, "icon");
                it.note_text = JsonStringOr(ji, "note");
                it.description_text = JsonStringOr(ji, "text");
                it.stats_json = ji.contains("stats") ? ji["stats"].dump() : "[]";
                if (ji.contains("shipment") && ji["shipment"].is_object()) {
                    it.shipment_tier = JsonStringOr(ji["shipment"], "tier");
                    it.shipment_price = JsonIntOr(ji["shipment"], "price", 0);
                } else if (auto sit = ship_by_slug.find(it.slug); sit != ship_by_slug.end()) {
                    it.shipment_tier = sit->second.first;
                    it.shipment_price = sit->second.second;
                }
                item_lookup[it.slug] = it;
                items.push_back(std::move(it));
            }
        }

        // Parse weapons
        const auto weapons_json = nlohmann::json::parse(weapons_body);
        std::vector<WeaponStats> weapons;
        if (weapons_json.contains("weapons") && weapons_json["weapons"].is_array()) {
            weapons.reserve(weapons_json["weapons"].size());
            for (const auto& jw : weapons_json["weapons"]) {
                WeaponStats w;
                w.slug = JsonStringOr(jw, "slug");
                if (w.slug.empty()) continue;
                w.name = JsonStringOr(jw, "name", w.slug);
                const int pellets = std::max(1, JsonIntOr(jw, "pellets", 1));
                w.damage = JsonDoubleOr(jw, "damage", 0.0) * static_cast<double>(pellets);
                w.headshot_mult = JsonDoubleOr(jw, "head", 1.0);
                const double cooldown_ms = JsonDoubleOr(jw, "cooldownMs", 0.0);
                w.rpm = (cooldown_ms > 0.0) ? (60000.0 / cooldown_ms) : 0.0;
                w.mag_size = JsonIntOr(jw, "magazine", 0);
                w.range_m = JsonDoubleOr(jw, "fullRange", 0.0);
                w.reload_s = JsonDoubleOr(jw, "reloadMs", 0.0) / 1000.0;
                w.aim_s = JsonDoubleOr(jw, "aimMs", 0.0) / 1000.0;
                w.draw_s = JsonDoubleOr(jw, "drawMs", 0.0) / 1000.0;
                w.weapon_class = JsonStringOr(jw, "type");
                w.rarity = jw.contains("rarity") ? RarityFromJson(jw["rarity"]) : "Standard";
                w.icon_slug = JsonStringOr(jw, "icon");
                if (auto iit = item_lookup.find(w.slug); iit != item_lookup.end()) {
                    w.width = iit->second.width;
                    w.height = iit->second.height;
                    w.sell_price = iit->second.sell_price;
                    w.buy_price = iit->second.buy_price;
                    if (w.icon_slug.empty()) w.icon_slug = iit->second.icon_slug;
                }
                calc::ComputeWeaponMetrics(w);
                weapons.push_back(std::move(w));
            }
        }

        // Parse heists (complete v2.0.0 details)
        const auto heists_json = nlohmann::json::parse(heists_body);
        const std::string sec_cam_txt = heists_json.contains("securityText")
            ? JsonStringOr(heists_json["securityText"], "camera") : "";
        const std::string sec_alarm_txt = heists_json.contains("securityText")
            ? JsonStringOr(heists_json["securityText"], "alarm") : "";

        std::vector<Heist> heists;
        if (heists_json.contains("heists") && heists_json["heists"].is_array()) {
            heists.reserve(heists_json["heists"].size());
            for (const auto& jh : heists_json["heists"]) {
                Heist h;
                h.slug = JsonStringOr(jh, "slug");
                if (h.slug.empty()) continue;
                h.name = JsonStringOr(jh, "name", h.slug);
                h.heist_type = JsonStringOr(jh, "type");
                h.description = JsonStringOr(jh, "description");
                h.map_lat = JsonDoubleOr(jh, "lat", 0.0);
                h.map_lng = JsonDoubleOr(jh, "lng", 0.0);
                h.open_seconds = JsonIntOr(jh, "openSeconds", 0);
                h.potential_value = JsonIntOr(jh, "potential", 0);
                h.usb_count = JsonIntOr(jh, "usb", 0);
                h.random_spots_count = JsonIntOr(jh, "randomSpots", 0);

                if (jh.contains("security") && jh["security"].is_object()) {
                    h.camera_count = JsonIntOr(jh["security"], "cameras", 0);
                    h.alarm_count = JsonIntOr(jh["security"], "alarms", 0);
                }
                h.security_level = ComputeSecurityLevel(h.camera_count, h.alarm_count, h.open_seconds, h.potential_value);

                {
                    std::ostringstream ss;
                    ss << h.camera_count << " camera(s), " << h.alarm_count << " alarm panel(s).";
                    if (h.alarm_count > 0 && !sec_alarm_txt.empty()) ss << " " << sec_alarm_txt;
                    else if (h.camera_count > 0 && !sec_cam_txt.empty()) ss << " " << sec_cam_txt;
                    h.security_summary = ss.str();
                }

                if (h.usb_count > 0) {
                    h.usb_info = std::to_string(h.usb_count) + "x USB Hacking Tool (hack computers in locked rooms)";
                }

                if (jh.contains("bestFind") && jh["bestFind"].is_object()) {
                    h.best_find_slug = JsonStringOr(jh["bestFind"], "slug");
                    h.best_find_icon = JsonStringOr(jh["bestFind"], "icon");
                    h.best_find_sell = JsonIntOr(jh["bestFind"], "sell", 0);
                    const std::string bf = JsonStringOr(jh["bestFind"], "name");
                    h.best_find = (h.best_find_sell > 0)
                        ? (bf + " ($" + std::to_string(h.best_find_sell) + ")")
                        : bf;
                }

                if (jh.contains("spots") && jh["spots"].is_array()) {
                    for (const auto& js : jh["spots"]) {
                        HeistSpot sp;
                        sp.spot_type = JsonStringOr(js, "type");
                        sp.count = JsonIntOr(js, "count", 0);
                        sp.random_count = JsonIntOr(js, "random", 0);
                        sp.unlock_sec = JsonDoubleOr(js, "unlockSec", 0.0);
                        if (js.contains("drill") && js["drill"].is_object()) {
                            sp.drill_sec = JsonIntOr(js["drill"], "sec", 0);
                            if (js["drill"].contains("item") && js["drill"]["item"].is_object()) {
                                sp.drill_item_slug = JsonStringOr(js["drill"]["item"], "slug");
                                sp.drill_item_name = JsonStringOr(js["drill"]["item"], "name");
                                sp.drill_icon_slug = JsonStringOr(js["drill"]["item"], "icon");
                            }
                            if (sp.drill_item_slug == "mini-drill") {
                                h.mini_drill_count += sp.count;
                            } else {
                                h.drill_count += sp.count;
                            }
                        }
                        if (js.contains("tools") && js["tools"].is_array()) {
                            for (const auto& jt : js["tools"]) {
                                const std::string ts = JsonStringOr(jt, "slug");
                                if (ts == "drill") {
                                    h.drill_count += std::max(1, sp.count);
                                    sp.drill_item_slug = ts;
                                    sp.drill_item_name = JsonStringOr(jt, "name", "Drill");
                                    sp.drill_icon_slug = JsonStringOr(jt, "icon", "drill_1");
                                } else if (ts == "mini-drill") {
                                    h.mini_drill_count += std::max(1, sp.count);
                                }
                            }
                        }
                        h.spots_count += sp.count;
                        h.spots.push_back(std::move(sp));
                    }
                }

                if (jh.contains("guaranteed") && jh["guaranteed"].is_object()) {
                    const auto& g = jh["guaranteed"];
                    if (g.contains("cash") && g["cash"].is_array() && g["cash"].size() >= 2) {
                        h.guaranteed_cash_min = g["cash"][0].get<int>();
                        h.guaranteed_cash_max = g["cash"][1].get<int>();
                    }
                    if (g.contains("items") && g["items"].is_array()) {
                        for (const auto& gi : g["items"]) {
                            if (!gi.contains("item") || !gi["item"].is_object()) continue;
                            HeistLootItem li;
                            li.item_slug = JsonStringOr(gi["item"], "slug");
                            li.name = JsonStringOr(gi["item"], "name", li.item_slug);
                            li.icon_slug = JsonStringOr(gi["item"], "icon");
                            li.rarity = gi["item"].contains("rarity") ? RarityFromJson(gi["item"]["rarity"]) : "Standard";
                            li.sell_price = JsonIntOr(gi, "sell", 0);
                            if (gi.contains("qty") && gi["qty"].is_array() && gi["qty"].size() >= 2) {
                                li.min_qty = gi["qty"][0].get<int>();
                                li.max_qty = gi["qty"][1].get<int>();
                            }
                            h.guaranteed_loot.push_back(std::move(li));
                        }
                    }
                }

                if (jh.contains("possible") && jh["possible"].is_array()) {
                    for (const auto& jp : jh["possible"]) {
                        HeistLootItem li;
                        li.item_slug = JsonStringOr(jp, "slug");
                        li.name = JsonStringOr(jp, "name", li.item_slug);
                        li.icon_slug = JsonStringOr(jp, "icon");
                        li.rarity = jp.contains("rarity") ? RarityFromJson(jp["rarity"]) : "Standard";
                        li.sell_price = JsonIntOr(jp, "sell", 0);
                        h.possible_loot.push_back(std::move(li));
                    }
                }

                if (jh.contains("gear") && jh["gear"].is_array()) {
                    for (const auto& jg : jh["gear"]) {
                        HeistRequirement req;
                        req.item_slug = JsonStringOr(jg, "slug");
                        req.name = JsonStringOr(jg, "name", req.item_slug);
                        req.role = JsonStringOr(jg, "role");
                        req.why_text = JsonStringOr(jg, "why");
                        req.sell_price = JsonIntOr(jg, "sell", 0);
                        req.buy_price = JsonIntOr(jg, "buy", 0);
                        req.icon_slug = JsonStringOr(jg, "icon");
                        req.rarity = jg.contains("rarity") ? RarityFromJson(jg["rarity"]) : "Standard";
                        req.qty = 1;
                        if (jg.contains("spots") && jg["spots"].is_number_integer()) {
                            const int spn = jg["spots"].get<int>();
                            req.opens_summary = std::to_string(spn) + " spot(s)";
                        } else if (jg.contains("safes") && jg["safes"].is_number_integer() && jg["safes"].get<int>() > 0) {
                            req.opens_summary = std::to_string(jg["safes"].get<int>()) + " safe(s)";
                        } else if (jg.contains("opens") && jg["opens"].is_object()) {
                            std::ostringstream os;
                            bool f = true;
                            for (auto it = jg["opens"].begin(); it != jg["opens"].end(); ++it) {
                                if (!f) os << ", ";
                                f = false;
                                os << it.value().dump() << " " << it.key();
                            }
                            req.opens_summary = os.str();
                        }
                        if (jg.contains("purchase")) {
                            req.purchase_source = SummarizePurchase(jg["purchase"]);
                        }
                        if (jg.contains("barter") && jg["barter"].is_object()) {
                            req.barter_summary = SummarizeBarter(jg["barter"]);
                            req.barter_json = jg["barter"].dump();
                        }
                        if (req.item_slug == "drill" && h.drill_count == 0) h.drill_count = 1;
                        if (req.item_slug == "mini-drill" && h.mini_drill_count == 0) h.mini_drill_count = 1;
                        h.requirements.push_back(std::move(req));
                    }
                }

                {
                    std::ostringstream ds;
                    if (h.drill_count > 0) ds << "Bank Drill (" << h.drill_count << " vault spot(s))";
                    if (h.mini_drill_count > 0) {
                        if (h.drill_count > 0) ds << " + ";
                        ds << "Mini Drill (" << h.mini_drill_count << " safe(s))";
                    }
                    h.drill_info = ds.str();
                }

                heists.push_back(std::move(h));
            }
        }

        if (!db.UpsertItems(items) || !db.UpsertWeapons(weapons) || !db.UpsertHeists(heists)) {
            res.status_message = "SQLite upsert error: " + db.LastError();
            return res;
        }

        db.SetMeta("fetched_at_utc", res.timestamp_iso);
        db.SetMeta("attribution", kAttribution);
        db.SetMeta("items_count", std::to_string(items.size()));
        db.SetMeta("weapons_count", std::to_string(weapons.size()));
        db.SetMeta("heists_count", std::to_string(heists.size()));

        res.ok = true;
        res.items_synced = static_cast<int>(items.size());
        res.weapons_synced = static_cast<int>(weapons.size());
        res.heists_synced = static_cast<int>(heists.size());
        res.status_message = "Synced " + std::to_string(res.items_synced) + " items, " +
                             std::to_string(res.heists_synced) + " heists, " +
                             std::to_string(res.weapons_synced) + " weapons from metaforge.app.";
    } catch (const std::exception& ex) {
        res.status_message = std::string("JSON parse error: ") + ex.what();
    }

    {
        std::lock_guard<std::mutex> lock(result_mutex_);
        last_result_ = res;
    }
    return res;
}

bool ApiSync::StartSyncAsync(Database& db, std::function<void(const SyncResult&)> callback) {
    bool expected = false;
    if (!syncing_.compare_exchange_strong(expected, true)) {
        return false;
    }
    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }
    worker_thread_ = std::thread([this, &db, cb = std::move(callback)]() {
        SyncResult r = SyncFromMetaForge(db);
        {
            std::lock_guard<std::mutex> lock(result_mutex_);
            last_result_ = r;
        }
        syncing_.store(false);
        if (cb) {
            cb(r);
        }
    });
    return true;
}

bool ApiSync::IsSyncing() const {
    return syncing_.load();
}

SyncResult ApiSync::GetLastResult() const {
    std::lock_guard<std::mutex> lock(result_mutex_);
    return last_result_;
}

UpdateCheckResult ApiSync::CheckGitHubManifest(const std::string& manifest_url,
                                               const std::string& current_version) const {
    UpdateCheckResult out;
    std::string body, err;
    if (!HttpGet(manifest_url, body, err, 10000)) {
        out.error_message = err;
        return out;
    }
    try {
        const auto j = nlohmann::json::parse(body);
        out.latest_version = JsonStringOr(j, "version", JsonStringOr(j, "tag_name"));
        out.download_url = JsonStringOr(j, "download_url", JsonStringOr(j, "html_url"));
        out.changelog = JsonStringOr(j, "notes", JsonStringOr(j, "body"));
        out.ok = !out.latest_version.empty();
        out.update_available = out.ok && (out.latest_version != current_version);
    } catch (const std::exception& ex) {
        out.error_message = ex.what();
    }
    return out;
}

} // namespace rr
