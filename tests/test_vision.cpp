#include "vision/inventory_scanner.h"
#include "vision/loot_advisor.h"
#include "vision/ocr_engine.h"
#include "vision/screen_capture.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

void Expect(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    } else {
        std::cout << "[PASS] " << msg << "\n";
    }
}

rr::Item MakeItem(const std::string& slug,
                  const std::string& name_en,
                  const std::string& name_tr,
                  int width,
                  int height,
                  int sell_price) {
    rr::Item it{};
    it.slug = slug;
    it.name_en = name_en;
    it.name_tr = name_tr;
    it.width = width;
    it.height = height;
    it.sell_price = sell_price;
    it.value_per_slot = static_cast<double>(sell_price) / static_cast<double>(std::max(1, width * height));
    return it;
}

std::vector<uint8_t> MakeGradientBgra(int w, int h, bool horizontal_bright_right, int bias = 0) {
    std::vector<uint8_t> buf(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 255);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int v = horizontal_bright_right
                        ? (x * 220) / std::max(1, w - 1) + (y * 25) / std::max(1, h - 1)
                        : ((w - 1 - x) * 220) / std::max(1, w - 1) + ((h - 1 - y) * 25) / std::max(1, h - 1);
            v = std::clamp(v + bias, 0, 255);
            const size_t idx = (static_cast<size_t>(y) * w + x) * 4u;
            buf[idx + 0] = static_cast<uint8_t>(v); // B
            buf[idx + 1] = static_cast<uint8_t>(v); // G
            buf[idx + 2] = static_cast<uint8_t>(v); // R
            buf[idx + 3] = 255;                     // A
        }
    }
    return buf;
}

void TestFuzzyMatchingEnTrAndOcrTypos() {
    std::vector<rr::Item> catalog = {
        MakeItem("gold-watch", "Gold Watch", "Altın Saat", 1, 1, 2800),
        MakeItem("silver-ring", "Silver Ring", "Gümüş Yüzük", 1, 1, 1200),
        MakeItem("diamond-necklace", "Diamond Necklace", "Elmas Kolye", 1, 1, 6400),
        MakeItem("rusted-wrench", "Rusted Wrench", "Paslı İngiliz Anahtarı", 2, 2, 400),
        MakeItem("vault-drill", "Vault Drill", "Kasa Matkabı", 2, 2, 3200),
        MakeItem("iron-key", "Iron Key", "Demir Anahtar", 1, 1, 900)
    };

    rr::ItemMatcher matcher;
    matcher.SetCatalog(catalog);

    // Exact English match
    auto m1 = matcher.MatchText("Gold Watch");
    Expect(m1.has_value() && m1->item->slug == "gold-watch" && m1->confidence >= 0.99f,
           "Exact English item match");

    // Exact Turkish match with diacritics
    auto m2 = matcher.MatchText("Gümüş Yüzük");
    Expect(m2.has_value() && m2->item->slug == "silver-ring" && m2->matched_turkish,
           "Exact Turkish item match with diacritics");

    // Turkish diacritic-stripped OCR output (e.g. WinRT OCR drops cedilla/umlaut)
    auto m3 = matcher.MatchText("Gumus Yuzuk");
    Expect(m3.has_value() && m3->item->slug == "silver-ring" && m3->confidence >= 0.95f,
           "Turkish item match resilient to missing diacritics");

    auto m3b = matcher.MatchText("Pasli Ingiliz Anahtari");
    Expect(m3b.has_value() && m3b->item->slug == "rusted-wrench" && m3b->confidence >= 0.95f,
           "Turkish dotless/dotted I folding match");

    // OCR confusable typos: 0/O, 1/l/I, rn/m
    auto m4 = matcher.MatchText("G0ld Watch");
    Expect(m4.has_value() && m4->item->slug == "gold-watch" && m4->confidence >= 0.90f,
           "OCR 0/O typo resilience ('G0ld Watch' -> Gold Watch)");

    auto m5 = matcher.MatchText("S1lver R1ng");
    Expect(m5.has_value() && m5->item->slug == "silver-ring" && m5->confidence >= 0.90f,
           "OCR 1/l/I typo resilience ('S1lver R1ng' -> Silver Ring)");

    auto m6 = matcher.MatchText("lron Key");
    Expect(m6.has_value() && m6->item->slug == "iron-key" && m6->confidence >= 0.90f,
           "OCR l/I typo resilience ('lron Key' -> Iron Key)");

    auto m7 = matcher.MatchText("Diarnond Necklace");
    Expect(m7.has_value() && m7->item->slug == "diamond-necklace" && m7->confidence >= 0.90f,
           "OCR rn/m typo resilience ('Diarnond Necklace' -> Diamond Necklace)");

    // OCR line with HUD quantity + price noise
    auto m8 = matcher.MatchText("Gold Watch  x2  $2,800");
    Expect(m8.has_value() && m8->item->slug == "gold-watch" && m8->confidence >= 0.90f,
           "OCR line with quantity & price HUD noise stripped cleanly");

    // Unrelated HUD text must not false-match
    auto m9 = matcher.MatchText("FPS 144  PING 38ms");
    Expect(!m9.has_value(), "Random HUD telemetry text rejected without false positives");
}

void TestDHashSimilarityAndIconMatching() {
    auto img_a = MakeGradientBgra(64, 64, true, 0);
    auto img_a_bright = MakeGradientBgra(96, 96, true, 20); // Resized + brighter
    auto img_b = MakeGradientBgra(64, 64, false, 0);        // Opposite gradient

    const uint64_t h_a = rr::vision_util::ComputeDHashBgra(img_a.data(), 64, 64, 64 * 4);
    const uint64_t h_a_bright = rr::vision_util::ComputeDHashBgra(img_a_bright.data(), 96, 96, 96 * 4);
    const uint64_t h_b = rr::vision_util::ComputeDHashBgra(img_b.data(), 64, 64, 64 * 4);
    const uint64_t h_a_rgba = rr::vision_util::ComputeDHashRgba(img_a.data(), 64, 64);

    Expect(h_a != 0, "Non-trivial gradient produces non-zero dHash");
    Expect(rr::vision_util::HammingDistance64(h_a, h_a) == 0, "Identical image has Hamming distance 0");
    Expect(h_a == h_a_rgba, "BGRA and RGBA dHash match for grayscale/symmetric channels");
    Expect(rr::vision_util::DHashSimilarity(h_a, h_a_bright) >= 0.90f,
           "Resized + brightness-shifted icon keeps >= 0.90 dHash similarity");
    Expect(rr::vision_util::DHashSimilarity(h_a, h_b) <= 0.20f,
           "Opposite gradient icon has <= 0.20 dHash similarity");

    rr::ItemMatcher matcher;
    matcher.SetCatalog({
        MakeItem("gold-watch", "Gold Watch", "Altın Saat", 1, 1, 2800),
        MakeItem("rusted-wrench", "Rusted Wrench", "Paslı Anahtar", 2, 2, 400)
    });
    matcher.RegisterIconHash("gold-watch", h_a);
    matcher.RegisterIconHash("rusted-wrench", h_b);

    auto icon_hit = matcher.MatchIconHash(h_a_bright, 0.85f);
    Expect(icon_hit.has_value() && icon_hit->matched_by_icon && icon_hit->item->slug == "gold-watch",
           "ItemMatcher::MatchIconHash resolves resized icon to gold-watch");
}

void TestLootAdvisorPriorityAndDropKeepSummary() {
    rr::LootAdvisor advisor;
    rr::LootAdvisorConfig cfg{};
    cfg.high_value_per_slot_threshold = 1500.0;
    cfg.low_value_per_slot_threshold = 350.0;
    advisor.SetConfig(cfg);

    rr::Item low_junk = MakeItem("scrap-pipe", "Scrap Pipe", "Hurda Boru", 2, 2, 400);       // $100/slot
    rr::Item low_needed = MakeItem("rusted-wrench", "Rusted Wrench", "Paslı Anahtar", 2, 2, 480); // $120/slot (but collection!)
    rr::Item mid_item = MakeItem("silver-ring", "Silver Ring", "Gümüş Yüzük", 1, 1, 900);    // $900/slot
    rr::Item high_item = MakeItem("diamond-necklace", "Diamond Necklace", "Elmas Kolye", 1, 1, 6400); // $6400/slot
    rr::Item heist_item = MakeItem("vault-drill", "Vault Drill", "Kasa Matkabı", 2, 2, 2400); // $600/slot (pinned heist!)

    // Incomplete collection needing rusted-wrench (2 remaining)
    rr::CollectionSet tools_set{};
    tools_set.id = 1;
    tools_set.name_en = "Basic Crate: Tools";
    tools_set.name_tr = "Temel Sandık: Aletler";
    tools_set.crate_tier = "Basic";
    tools_set.payout_value = 50000;
    tools_set.items = {
        {"rusted-wrench", "Rusted Wrench", 3, 1} // remaining = 2
    };

    // Completed collection (must NOT override)
    rr::CollectionSet done_set{};
    done_set.id = 2;
    done_set.name_en = "Completed Scrap Set";
    done_set.name_tr = "Tamamlanan Set";
    done_set.payout_value = 50000;
    done_set.items = {
        {"scrap-pipe", "Scrap Pipe", 1, 1} // already satisfied
    };

    // Pinned heist requiring 2x vault-drill
    rr::Heist pinned_heist{};
    pinned_heist.id = 10;
    pinned_heist.slug = "bank-vault";
    pinned_heist.name = "Bank Vault";
    pinned_heist.pinned = true;
    rr::HeistRequirement drill_req{};
    drill_req.item_slug = "vault-drill";
    drill_req.name = "Vault Drill";
    drill_req.role = "Breach";
    drill_req.why_text = "Opens main vault door";
    drill_req.sell_price = 2400;
    drill_req.qty = 2;
    pinned_heist.requirements = {drill_req};

    // Unpinned heist requiring scrap-pipe (must NOT promote to HeistBarter)
    rr::Heist unpinned_heist{};
    unpinned_heist.id = 11;
    unpinned_heist.slug = "dock-shed";
    unpinned_heist.name = "Dock Shed";
    unpinned_heist.pinned = false;
    unpinned_heist.requirements = {
        {"scrap-pipe", "Scrap Pipe", "Barter", "", 400, ""}
    };

    std::vector<rr::CollectionSet> collections = {tools_set, done_set};
    std::vector<rr::Heist> heists = {pinned_heist, unpinned_heist};

    auto eval = [&](const rr::Item& item, const std::string& lang) {
        rr::MatchedLootCandidate c{100.0f, 100.0f, 80.0f, 32.0f, item, 0.95f};
        return advisor.EvaluateItem(c, collections, heists, lang);
    };

    // 1. Value-per-slot classification
    auto b_high = eval(high_item, "en");
    Expect(b_high.priority == rr::LootPriority::HighValueSlot && std::fabs(b_high.value_per_slot - 6400.0) < 0.01,
           "High value-per-slot item classified as HighValueSlot");

    auto b_mid = eval(mid_item, "en");
    Expect(b_mid.priority == rr::LootPriority::Neutral,
           "Mid value-per-slot item classified as Neutral");

    auto b_low = eval(low_junk, "en");
    Expect(b_low.priority == rr::LootPriority::LowValueDrop,
           "Low value-per-slot item classified as LowValueDrop (completed set & unpinned heist ignored)");

    // 2. CollectionNeeded override priority (even though $120/slot is low!)
    auto b_col_en = eval(low_needed, "en");
    Expect(b_col_en.priority == rr::LootPriority::CollectionNeeded &&
               b_col_en.advice.find("Basic Crate: Tools") != std::string::npos &&
               b_col_en.advice.find("2x") != std::string::npos,
           "CollectionNeeded overrides LowValueDrop with exact EN set name & remaining count");

    auto b_col_tr = eval(low_needed, "tr");
    Expect(b_col_tr.priority == rr::LootPriority::CollectionNeeded &&
               b_col_tr.advice.find("Temel Sandık: Aletler") != std::string::npos &&
               b_col_tr.advice.find("2x") != std::string::npos,
           "CollectionNeeded includes exact TR set name & remaining count");

    // 3. Pinned Heist / Barter priority (including multi-qty requirement)
    auto b_heist = eval(heist_item, "en");
    Expect(b_heist.priority == rr::LootPriority::HeistBarter &&
               b_heist.advice.find("Bank Vault") != std::string::npos &&
               b_heist.advice.find("2x") != std::string::npos,
           "Pinned heist requirement classified as HeistBarter with exact qty & heist name");

    // 4. Drop/Keep optimization summary in EN & TR
    std::vector<rr::MatchedLootCandidate> batch = {
        {10, 10, 60, 24, low_junk, 0.95f},
        {90, 10, 60, 24, high_item, 0.98f}
    };
    auto res_en = advisor.BuildScanResult(batch, collections, heists, "en", 4.2);
    Expect(res_en.valid && res_en.total_estimated_value == 6800 &&
               res_en.drop_keep_summary.find("Drop Scrap Pipe -> Keep Diamond Necklace (+$6,000)") != std::string::npos,
           "EN Drop/Keep summary matches exact delta: " + res_en.drop_keep_summary);

    auto res_tr = advisor.BuildScanResult(batch, collections, heists, "tr", 4.2);
    Expect(res_tr.valid &&
               res_tr.drop_keep_summary.find("Bırak: Hurda Boru -> Tut: Elmas Kolye (+$6,000)") != std::string::npos,
           "TR Drop/Keep summary matches exact delta: " + res_tr.drop_keep_summary);

    // 5. Collection override prioritized as Keep target in Drop/Keep summary
    std::vector<rr::MatchedLootCandidate> batch_col = {
        {10, 10, 60, 24, low_junk, 0.95f},
        {90, 10, 60, 24, low_needed, 0.95f},
        {170, 10, 60, 24, high_item, 0.98f}
    };
    auto res_col = advisor.BuildScanResult(batch_col, collections, heists, "en", 3.5);
    Expect(res_col.drop_keep_summary.find("Keep Rusted Wrench") != std::string::npos,
           "CollectionNeeded item takes top Keep priority in Drop/Keep summary");
}

void TestContainerHeaderPanelDetectionAndScannerPipeline() {
    // EN & TR container header detection
    Expect(rr::vision_util::HasContainerHeader({{"TRUNK", 0, 0, 80, 24, {}}}),
           "Detects EN container header 'TRUNK'");
    Expect(rr::vision_util::HasContainerHeader({{"ST0RAGE", 0, 0, 90, 24, {}}}),
           "Detects OCR-noisy EN container header 'ST0RAGE'");
    Expect(rr::vision_util::HasContainerHeader({{"ÇANTA", 0, 0, 80, 24, {}}}),
           "Detects TR container header 'ÇANTA'");
    Expect(rr::vision_util::HasContainerHeader({{"BAGAJ", 0, 0, 80, 24, {}}}),
           "Detects TR container header 'BAGAJ'");
    Expect(rr::vision_util::HasContainerHeader({{"DEPO", 0, 0, 80, 24, {}}}),
           "Detects TR container header 'DEPO'");
    Expect(!rr::vision_util::HasContainerHeader({{"LOOTY BAY - EU 42ms", 0, 0, 200, 24, {}}}),
           "Rejects non-container HUD header text");

    // Synthetic 1920x1080 frame with a dark inventory panel in the right half
    rr::CapturedFrame frame{};
    frame.width = 1920;
    frame.height = 1080;
    frame.stride = 1920 * 4;
    frame.bgra.assign(static_cast<size_t>(frame.stride) * frame.height, 180); // Bright daytime scene
    for (int y = 180; y < 860; ++y) {
        uint8_t* row = frame.bgra.data() + static_cast<size_t>(y) * frame.stride;
        for (int x = 1100; x < 1760; ++x) {
            row[x * 4 + 0] = 28;
            row[x * 4 + 1] = 24;
            row[x * 4 + 2] = 22;
            row[x * 4 + 3] = 255;
        }
    }

    const auto panels = rr::InventoryScanner::DetectInventoryPanels(frame);
    Expect(!panels.empty() && !panels[0].cells.empty(),
           "DetectInventoryPanels finds dark 1080p inventory panel and grid cells");

    const auto fp1 = rr::InventoryScanner::ComputeFrameFingerprint(frame);
    const auto fp2 = rr::InventoryScanner::ComputeFrameFingerprint(frame);
    Expect(rr::InventoryScanner::ComputeFingerprintDiff(fp1, fp2) == 0.0f,
           "Static frame produces 0.0 fingerprint diff");

    // End-to-end headless EvaluateOcrLines test
    rr::InventoryScanner scanner;
    scanner.UpdateCatalog({
        MakeItem("gold-watch", "Gold Watch", "Altın Saat", 1, 1, 2800),
        MakeItem("scrap-pipe", "Scrap Pipe", "Hurda Boru", 2, 2, 400)
    });
    scanner.SetLanguage("en");

    std::vector<rr::OcrLine> ocr_lines = {
        {"BAG", 1120.0f, 195.0f, 60.0f, 22.0f, {}},
        {"G0ld Watch $2,800", 1140.0f, 260.0f, 160.0f, 22.0f, {}},
        {"Scrap Pipe x1", 1140.0f, 340.0f, 130.0f, 22.0f, {}}
    };

    const auto scan = scanner.EvaluateOcrLines(ocr_lines, 5.1);
    Expect(scan.valid && scan.boxes.size() == 2 && scan.total_estimated_value == 3200 &&
               scan.drop_keep_summary.find("Drop Scrap Pipe -> Keep Gold Watch (+$2,400)") != std::string::npos,
           "End-to-end InventoryScanner::EvaluateOcrLines builds accurate ScanBoxes & summary");
}

void TestRealIconLibraryLoadingAndScaling() {
    // Locate assets/icons relative to CWD or build directory.
    namespace fs = std::filesystem;
    fs::path icons_dir;
    for (const fs::path& candidate : {
             fs::path("assets/icons"),
             fs::path("../assets/icons"),
             fs::path("../../assets/icons")}) {
        std::error_code ec;
        if (fs::exists(candidate, ec) && fs::is_directory(candidate, ec)) {
            icons_dir = candidate;
            break;
        }
    }

    if (icons_dir.empty()) {
        std::cout << "[INFO] assets/icons directory not found from CWD; skipping real icon dir check\n";
        return;
    }

    // Count PNG files present in assets/icons
    size_t png_files = 0;
    std::vector<std::string> sample_stems;
    for (const auto& entry : fs::directory_iterator(icons_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".png") {
            ++png_files;
            if (sample_stems.size() < 482) {
                sample_stems.push_back(entry.path().stem().string());
            }
        }
    }
    if (png_files == 0) {
        std::cout << "[INFO] assets/icons is empty; skipping real icon load check\n";
        return;
    }

    // Build catalog entries matching every downloaded icon stem so we benchmark full-scale binding & lookup.
    std::vector<rr::Item> icon_catalog;
    icon_catalog.reserve(sample_stems.size());
    for (size_t i = 0; i < sample_stems.size(); ++i) {
        rr::Item it = MakeItem("item-" + std::to_string(i),
                               "Item " + sample_stems[i],
                               "Esya " + sample_stems[i],
                               1, 1, 1000 + static_cast<int>(i));
        it.icon_slug = sample_stems[i];
        icon_catalog.push_back(std::move(it));
    }

    // 1. Synchronous parallel LoadIconLibrary benchmark & verification (cold + warm cache).
    rr::InventoryScanner scanner;
    scanner.UpdateCatalog(icon_catalog);

    const int loaded = scanner.LoadIconLibrary(icons_dir);
    const double cold_or_first_ms = scanner.LastIconLoadMs();
    // Second load exercises validated dHash cache path (typical startup after first run).
    const int loaded_warm = scanner.LoadIconLibrary(icons_dir);
    const double warm_ms = scanner.LastIconLoadMs();
    std::cout << "[INFO] LoadIconLibrary: " << loaded << "/" << png_files
              << " PNGs hashed & bound (" << scanner.BoundIconCount()
              << " bound) cold=" << cold_or_first_ms << " ms, warm=" << warm_ms << " ms\n";

    Expect(loaded == static_cast<int>(png_files) && loaded_warm == static_cast<int>(png_files),
           "LoadIconLibrary loads 100% of real downloaded assets/icons/*.png");
    Expect(scanner.BoundIconCount() == icon_catalog.size(),
           "All catalog items bind cleanly to real icon dHashes via icon_slug");
    Expect(cold_or_first_ms < 2000.0,
           "Parallel LoadIconLibrary cold load completes cleanly (" + std::to_string(cold_or_first_ms) + " ms)");
    Expect(warm_ms < 50.0,
           "Cached LoadIconLibrary startup completes in < 50 ms (" + std::to_string(warm_ms) + " ms)");

    // 2. Verify lookup accuracy & L1-cache scaling across all 481+ real icons.
    const auto first_hash = scanner.Matcher().FindCachedIconHash(sample_stems.front());
    const auto mid_hash = scanner.Matcher().FindCachedIconHash(sample_stems[sample_stems.size() / 2]);
    Expect(first_hash.has_value() && mid_hash.has_value(),
           "Real downloaded PNG icon hashes are retrievable from cache");

    const auto t0 = std::chrono::steady_clock::now();
    int exact_hits = 0;
    for (size_t i = 0; i < std::min<size_t>(100, sample_stems.size()); ++i) {
        auto h = scanner.Matcher().FindCachedIconHash(sample_stems[i]);
        if (h) {
            auto match = scanner.Matcher().MatchIconHash(*h, 0.98f);
            if (match && match->matched_by_icon && match->item != nullptr) {
                ++exact_hits;
            }
        }
    }
    const double lookup_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    std::cout << "[INFO] 100 full-catalog dHash lookups across " << scanner.BoundIconCount()
              << " icons took " << lookup_ms << " ms (" << exact_hits << "/100 hits)\n";
    Expect(exact_hits >= 95 && lookup_ms < 5.0,
           "Full-catalog dHash matching is accurate and scales in < 5 ms for 100 queries");

    // 3. Non-blocking LoadIconLibraryAsync guarantees zero UI startup frame hitch (< 5 ms call).
    rr::InventoryScanner async_scanner;
    async_scanner.UpdateCatalog(icon_catalog);
    const auto a0 = std::chrono::steady_clock::now();
    async_scanner.LoadIconLibraryAsync(icons_dir);
    const double call_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - a0).count();
    Expect(call_ms < 5.0,
           "LoadIconLibraryAsync returns immediately without frame hitch (< 5 ms)");
    while (async_scanner.IsIconLibraryLoading()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Expect(async_scanner.LoadedIconCount() == png_files &&
               async_scanner.BoundIconCount() == icon_catalog.size(),
           "LoadIconLibraryAsync populates all real icons thread-safely");
    async_scanner.Shutdown();

    // 4. Transparent RGBA alpha-compositing stability check (invisible RGB garbage ignored when alpha=0).
    std::vector<uint8_t> icon_transparent_a(32 * 32 * 4, 0);
    std::vector<uint8_t> icon_transparent_b(32 * 32 * 4, 0);
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            const size_t idx = (static_cast<size_t>(y) * 32 + x) * 4u;
            if (x >= 8 && x < 24 && y >= 8 && y < 24) {
                // Opaque foreground shape (gradient)
                const uint8_t v = static_cast<uint8_t>(60 + (x - 8) * 12);
                icon_transparent_a[idx + 0] = v;
                icon_transparent_a[idx + 1] = v;
                icon_transparent_a[idx + 2] = v;
                icon_transparent_a[idx + 3] = 255;
                icon_transparent_b[idx + 0] = v;
                icon_transparent_b[idx + 1] = v;
                icon_transparent_b[idx + 2] = v;
                icon_transparent_b[idx + 3] = 255;
            } else {
                // Alpha=0 background with completely different hidden RGB values
                icon_transparent_a[idx + 0] = 0;
                icon_transparent_a[idx + 1] = 0;
                icon_transparent_a[idx + 2] = 0;
                icon_transparent_a[idx + 3] = 0;
                icon_transparent_b[idx + 0] = 255;
                icon_transparent_b[idx + 1] = 255;
                icon_transparent_b[idx + 2] = 255;
                icon_transparent_b[idx + 3] = 0;
            }
        }
    }
    const uint64_t ht_a = rr::vision_util::ComputeDHashRgba(icon_transparent_a.data(), 32, 32);
    const uint64_t ht_b = rr::vision_util::ComputeDHashRgba(icon_transparent_b.data(), 32, 32);
    Expect(ht_a == ht_b && ht_a != 0,
           "Transparent PNG alpha-compositing produces identical dHash regardless of hidden alpha=0 RGB");
}

void TestWinRtOcrAndCaptureLifecycle() {
    rr::ScreenCapture cap;
    Expect(cap.Initialize(0), "ScreenCapture initializes cleanly (DXGI or BitBlt fallback)");
    cap.Shutdown();

    rr::OcrEngine ocr;
    const bool ocr_ready = ocr.Initialize();
    std::cout << "[INFO] WinRT OCR available=" << (ocr_ready ? "true" : "false")
              << " en=" << (ocr.HasEnglish() ? "true" : "false")
              << " tr=" << (ocr.HasTurkish() ? "true" : "false") << "\n";
    if (ocr_ready) {
        // Verify blank frame OCR executes safely from main thread without STA deadlock/crash.
        std::vector<uint8_t> blank(64 * 32 * 4, 20);
        auto res = ocr.RecognizeBgra(blank.data(), 64, 32, 64 * 4, 0, 0, "en", false);
        Expect(res.ok, "WinRT OcrEngine::RecognizeBgra executes cleanly on MTA worker");
    }
    ocr.Shutdown();
}

} // namespace

int main() {
    std::cout << "=== ROBRUN ASSISTANT: Vision Module Unit Tests ===\n";
    TestFuzzyMatchingEnTrAndOcrTypos();
    TestDHashSimilarityAndIconMatching();
    TestLootAdvisorPriorityAndDropKeepSummary();
    TestContainerHeaderPanelDetectionAndScannerPipeline();
    TestRealIconLibraryLoadingAndScaling();
    TestWinRtOcrAndCaptureLifecycle();

    if (g_failures > 0) {
        std::cerr << "\nFAILED: " << g_failures << " test assertion(s) failed.\n";
        return 1;
    }
    std::cout << "\nALL VISION UNIT TESTS PASSED (0 failures).\n";
    return 0;
}
