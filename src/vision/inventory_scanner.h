#pragma once

#include "data/models.h"
#include "vision/loot_advisor.h"
#include "vision/ocr_engine.h"
#include "vision/screen_capture.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace rr {

struct DetectedPanel {
    ScreenRect bounds;             // Frame-relative rectangle
    std::vector<ScreenRect> cells; // Detected inner grid cells (frame-relative)
};

struct ItemMatch {
    const Item* item = nullptr;
    float confidence = 0.0f;       // 0.0 .. 1.0
    bool matched_turkish = false;
    bool matched_by_icon = false;
};

namespace vision_util {

// UTF-8 aware Turkish/ASCII lowercase & diacritic folding (Ç->c, Ğ->g, İ/I/ı->i, Ö->o, Ş->s, Ü->u).
std::string NormalizeLootText(const std::string& utf8_text);

// OCR-confusable canonical form (0->o, 1/l/|->i, 5/$->s, rn->m) for OCR typo resilience.
std::string NormalizeOcrConfusables(const std::string& normalized_text);

// Strips common HUD quantity/price/tag suffixes ("x2", "$4,500", "(3)") from OCR lines.
std::string StripHudNoise(const std::string& text);

// Normalized Levenshtein similarity in [0.0, 1.0].
float LevenshteinSimilarity(const std::string& a, const std::string& b);

// Computes 64-bit difference hash (dHash) from a BGRA8 image region.
uint64_t ComputeDHashBgra(const uint8_t* bgra, int width, int height, int stride);

// Computes 64-bit difference hash (dHash) from tightly packed RGBA8 image pixels.
// Alpha-composites transparent icons cleanly onto dark inventory slot background (#16181D).
uint64_t ComputeDHashRgba(const uint8_t* rgba, int width, int height);

// Hamming distance between two 64-bit perceptual hashes (0..64).
int HammingDistance64(uint64_t a, uint64_t b) noexcept;

// Perceptual hash similarity in [0.0, 1.0] (1.0 = identical).
float DHashSimilarity(uint64_t a, uint64_t b) noexcept;

// Returns true if any OCR line matches known EN/TR ROB RUN inventory/container headers
// ("BAG", "TRUNK", "STORAGE", "STASH", "ÇANTA", "BAGAJ", "DEPO", etc.).
bool HasContainerHeader(const std::vector<OcrLine>& lines);

} // namespace vision_util

class ItemMatcher {
public:
    void SetCatalog(const std::vector<Item>& items);
    bool Empty() const noexcept { return entries_.empty(); }
    size_t Size() const noexcept { return entries_.size(); }

    // Decodes and hashes all icon PNG/JPG/BMP files in `icons_dir` in parallel across CPU cores.
    // Works regardless of whether SetCatalog() was called before or after; returns total cached hashes.
    int LoadIconHashes(const std::filesystem::path& icons_dir);

    // Merges precomputed (lowercase_stem -> dHash) pairs and rebinds catalog entries in O(N).
    int MergeIconHashes(const std::vector<std::pair<std::string, uint64_t>>& hashed_icons);

    // Registers a precomputed dHash for an item slug (also used by unit tests).
    void RegisterIconHash(const std::string& item_slug, uint64_t dhash);

    size_t IconHashCount() const noexcept { return icon_hash_cache_.size(); }
    size_t BoundIconCount() const noexcept { return fast_icon_index_.size(); }
    std::optional<uint64_t> FindCachedIconHash(const std::string& stem_or_slug) const;

    // Fuzzy EN/TR item name matcher resilient to OCR typos (0/O, 1/l/I, Turkish diacritics).
    std::optional<ItemMatch> MatchText(const std::string& ocr_text, float min_confidence = 0.72f) const;

    // L1-cache-resident 64-bit dHash matcher against bound item icons.
    std::optional<ItemMatch> MatchIconHash(uint64_t dhash, float min_similarity = 0.84f) const;

    // Helper that decodes & hashes all supported icon files in a directory without locking.
    static std::vector<std::pair<std::string, uint64_t>> HashDirectoryParallel(
        const std::filesystem::path& icons_dir,
        const std::unordered_map<std::string, uint64_t>* skip_existing = nullptr);

private:
    struct IndexedItem {
        Item item;
        std::string norm_en;
        std::string conf_en;
        std::string norm_tr;
        std::string conf_tr;
        std::vector<std::string> tokens_en;
        std::vector<std::string> tokens_tr;
        bool has_icon_hash = false;
        uint64_t icon_dhash = 0;
    };

    // Contiguous 16-byte entry for L1-cache-resident popcount scanning across 482+ items.
    struct FastIconEntry {
        uint64_t dhash = 0;
        uint32_t entry_index = 0;
        uint32_t pad = 0;
    };

    void RebuildIconBindings();

    std::vector<IndexedItem> entries_;
    std::unordered_map<std::string, uint64_t> icon_hash_cache_;
    std::vector<FastIconEntry> fast_icon_index_;
};

// Mode C Hybrid Inventory Scanner:
// - Manual Trigger (Alt+F): instant full scan of ROB RUN window.
// - Optional Auto-Detect: ultra-low-CPU periodic check (750-1000ms) using lightweight
//   frame-diff + container header heuristic before running a full scan.
class InventoryScanner {
public:
    InventoryScanner();
    ~InventoryScanner();

    InventoryScanner(const InventoryScanner&) = delete;
    InventoryScanner& operator=(const InventoryScanner&) = delete;

    // Initializes screen capture & native WinRT OCR; starts non-blocking icon hash load if `icons_dir` is set.
    bool Initialize(const std::filesystem::path& icons_dir = {});
    void Shutdown();

    // Fast parallel loader for `assets/icons/*.png` (returns number of cached icon dHashes).
    int LoadIconLibrary(const std::filesystem::path& icons_dir);

    // Non-blocking background icon library loader (zero UI startup frame hitch).
    void LoadIconLibraryAsync(const std::filesystem::path& icons_dir);
    bool IsIconLibraryLoading() const noexcept { return icon_loading_.load(std::memory_order_acquire); }
    size_t LoadedIconCount() const;
    size_t BoundIconCount() const;
    double LastIconLoadMs() const noexcept { return last_icon_load_ms_.load(std::memory_order_acquire); }

    void UpdateCatalog(const std::vector<Item>& items);
    void UpdateContext(const std::vector<CollectionSet>& collections,
                       const std::vector<Heist>& heists);
    void SetLanguage(const std::string& lang);

    // Manual Trigger (Alt+F): captures target HWND (or primary monitor if nullptr) and scans.
    ScanResult ScanWindow(void* target_hwnd);

    // Runs hybrid panel detection + WinRT OCR + optional icon dHash matching on a frame.
    ScanResult ScanFrame(const CapturedFrame& frame);

    // Evaluates pre-extracted OCR lines directly (useful for headless testing and tooling).
    ScanResult EvaluateOcrLines(const std::vector<OcrLine>& lines, double elapsed_ms = 0.0) const;

    // Mode C optional auto-detect tick. Returns true only when a new full scan was triggered.
    bool TickAutoDetect(void* target_hwnd, const AppSettings& settings);

    // Resolution-independent dark inventory panel & grid cell detector (1080p/1440p/4K).
    static std::vector<DetectedPanel> DetectInventoryPanels(const CapturedFrame& frame);

    // Compact 32x18 luminance fingerprint for ultra-low-CPU frame-diff checks.
    static std::vector<uint8_t> ComputeFrameFingerprint(const CapturedFrame& frame);
    static float ComputeFingerprintDiff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b);

    // Thread-safe result accessors for HUD overlay and main Studio UI.
    ScanResult GetLastResult() const;
    void ClearLastResult();

    bool IsOcrAvailable() const noexcept { return ocr_.IsAvailable(); }
    bool IsUsingDxgiCapture() const noexcept { return capture_.IsUsingDxgi(); }
    const ItemMatcher& Matcher() const noexcept { return matcher_; }
    const LootAdvisor& Advisor() const noexcept { return advisor_; }

private:
    void JoinIconLoader();

    ScreenCapture capture_;
    OcrEngine ocr_;
    ItemMatcher matcher_;
    LootAdvisor advisor_;

    CapturedFrame frame_buffer_;
    std::filesystem::path icons_dir_;

    mutable std::mutex data_mutex_;
    std::vector<CollectionSet> collections_;
    std::vector<Heist> heists_;
    std::string language_ = "en";
    ScanResult last_result_{};

    // Non-blocking background icon hash loader
    std::thread icon_loader_thread_;
    std::atomic<bool> icon_loading_{false};
    std::atomic<bool> icon_cancel_{false};
    std::atomic<double> last_icon_load_ms_{0.0};

    // Lightweight auto-detect state
    std::chrono::steady_clock::time_point last_auto_check_{};
    std::vector<uint8_t> last_fingerprint_;
    bool auto_container_was_open_ = false;
};

} // namespace rr
