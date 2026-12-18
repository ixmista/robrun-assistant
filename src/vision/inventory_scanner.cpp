#include "vision/inventory_scanner.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4100 4244 4505)
#endif
#include "stb/stb_image.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace rr {

namespace {

using SteadyClock = std::chrono::steady_clock;

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

bool IsSupportedIconExtension(const std::filesystem::path& p) {
    const std::string ext = ToLowerAscii(p.extension().string());
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp";
}

std::vector<std::string> SplitTokens(const std::string& normalized) {
    std::vector<std::string> tokens;
    std::string cur;
    for (char c : normalized) {
        if (c == ' ') {
            if (!cur.empty()) {
                tokens.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) {
        tokens.push_back(cur);
    }
    return tokens;
}

// Computes luminance (0..255) from a BGRA pixel.
inline uint8_t BgraLuma(const uint8_t* px) noexcept {
    // Rec. 709 approximation: 0.2126*R + 0.7152*G + 0.0722*B
    return static_cast<uint8_t>((px[2] * 54u + px[1] * 183u + px[0] * 19u) >> 8);
}

// Computes luminance (0..255) from an RGBA pixel, alpha-composited over ROB RUN dark slot (#16181D).
// For opaque pixels (a == 255), this is exact Rec. 709 luminance with zero drift.
inline uint8_t RgbaLumaDarkSlot(const uint8_t* px) noexcept {
    const uint32_t a = px[3];
    if (a == 255u) {
        return static_cast<uint8_t>((px[0] * 54u + px[1] * 183u + px[2] * 19u) >> 8);
    }
    const uint32_t inv_a = 255u - a;
    const uint32_t r = (px[0] * a + 22u * inv_a) / 255u;
    const uint32_t g = (px[1] * a + 24u * inv_a) / 255u;
    const uint32_t b = (px[2] * a + 29u * inv_a) / 255u;
    return static_cast<uint8_t>((r * 54u + g * 183u + b * 19u) >> 8);
}

inline int BgraSaturation(const uint8_t* px) noexcept {
    const int mx = std::max({px[0], px[1], px[2]});
    const int mn = std::min({px[0], px[1], px[2]});
    return mx - mn;
}

float RectIoU(float ax, float ay, float aw, float ah,
              float bx, float by, float bw, float bh) noexcept {
    const float x1 = std::max(ax, bx);
    const float y1 = std::max(ay, by);
    const float x2 = std::min(ax + aw, bx + bw);
    const float y2 = std::min(ay + ah, by + bh);
    if (x2 <= x1 || y2 <= y1) {
        return 0.0f;
    }
    const float inter = (x2 - x1) * (y2 - y1);
    const float area_a = std::max(1.0f, aw * ah);
    const float area_b = std::max(1.0f, bw * bh);
    return inter / (area_a + area_b - inter);
}

} // namespace

namespace vision_util {

std::string NormalizeLootText(const std::string& utf8_text) {
    std::string out;
    out.reserve(utf8_text.size());

    auto push_space = [&]() {
        if (!out.empty() && out.back() != ' ') {
            out.push_back(' ');
        }
    };

    const size_t n = utf8_text.size();
    for (size_t i = 0; i < n; ) {
        const uint8_t c = static_cast<uint8_t>(utf8_text[i]);
        if (c < 0x80) {
            if (c >= 'A' && c <= 'Z') {
                out.push_back(static_cast<char>(c - 'A' + 'a'));
            } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                out.push_back(static_cast<char>(c));
            } else if (c == '|' || c == '!' || c == '$') {
                out.push_back(static_cast<char>(c));
            } else {
                push_space();
            }
            ++i;
            continue;
        }

        // Decode 2-byte UTF-8 Turkish & Latin-1 diacritics cleanly.
        if ((c & 0xE0) == 0xC0 && i + 1 < n) {
            const uint8_t c2 = static_cast<uint8_t>(utf8_text[i + 1]);
            const uint32_t cp = ((c & 0x1Fu) << 6) | (c2 & 0x3Fu);
            switch (cp) {
                case 0x00C7: case 0x00E7: out.push_back('c'); break; // Ç, ç
                case 0x011E: case 0x011F: out.push_back('g'); break; // Ğ, ğ
                case 0x0130: case 0x0131: out.push_back('i'); break; // İ, ı
                case 0x00D6: case 0x00F6: out.push_back('o'); break; // Ö, ö
                case 0x015E: case 0x015F: out.push_back('s'); break; // Ş, ş
                case 0x00DC: case 0x00FC: out.push_back('u'); break; // Ü, ü
                case 0x00C0: case 0x00C1: case 0x00C2: case 0x00C3: case 0x00C4:
                case 0x00E0: case 0x00E1: case 0x00E2: case 0x00E3: case 0x00E4:
                    out.push_back('a'); break;
                case 0x00C8: case 0x00C9: case 0x00CA: case 0x00CB:
                case 0x00E8: case 0x00E9: case 0x00EA: case 0x00EB:
                    out.push_back('e'); break;
                case 0x00CC: case 0x00CD: case 0x00CE: case 0x00CF:
                case 0x00EC: case 0x00ED: case 0x00EE: case 0x00EF:
                    out.push_back('i'); break;
                case 0x00D2: case 0x00D3: case 0x00D4: case 0x00D5:
                case 0x00F2: case 0x00F3: case 0x00F4: case 0x00F5:
                    out.push_back('o'); break;
                case 0x00D9: case 0x00DA: case 0x00DB:
                case 0x00F9: case 0x00FA: case 0x00FB:
                    out.push_back('u'); break;
                default:
                    push_space();
                    break;
            }
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < n) {
            const uint32_t cp = ((c & 0x0Fu) << 12) |
                                ((static_cast<uint8_t>(utf8_text[i + 1]) & 0x3Fu) << 6) |
                                (static_cast<uint8_t>(utf8_text[i + 2]) & 0x3Fu);
            if (cp != 0x0307) {
                push_space();
            }
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < n) {
            push_space();
            i += 4;
        } else {
            ++i;
        }
    }

    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

std::string NormalizeOcrConfusables(const std::string& normalized_text) {
    std::string out;
    out.reserve(normalized_text.size());
    for (size_t i = 0; i < normalized_text.size(); ++i) {
        const char c = normalized_text[i];
        if (c == 'r' && i + 1 < normalized_text.size() && normalized_text[i + 1] == 'n') {
            out.push_back('m');
            ++i;
            continue;
        }
        switch (c) {
            case '0': out.push_back('o'); break;
            case '1':
            case 'l':
            case '|':
            case '!': out.push_back('i'); break;
            case '5':
            case '$': out.push_back('s'); break;
            default:  out.push_back(c); break;
        }
    }
    return out;
}

std::string StripHudNoise(const std::string& text) {
    std::istringstream iss(text);
    std::string tok;
    std::string result;
    while (iss >> tok) {
        if (!tok.empty() && (tok.front() == '$' || tok.back() == '$')) {
            int digits = 0;
            for (char ch : tok) {
                if (ch >= '0' && ch <= '9') ++digits;
            }
            if (digits >= 1) {
                continue;
            }
        }
        std::string lower;
        for (char ch : tok) {
            lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
        bool is_qty = false;
        if (lower.size() >= 2 && (lower.front() == 'x' || lower.back() == 'x')) {
            bool all_digits = true;
            const size_t start = (lower.front() == 'x') ? 1 : 0;
            const size_t end = (lower.back() == 'x') ? lower.size() - 1 : lower.size();
            if (end > start) {
                for (size_t i = start; i < end; ++i) {
                    if (lower[i] < '0' || lower[i] > '9') {
                        all_digits = false;
                        break;
                    }
                }
                is_qty = all_digits;
            }
        }
        if (is_qty) {
            continue;
        }
        bool pure_num_or_dim = true;
        int digit_count = 0;
        for (char ch : lower) {
            if (ch >= '0' && ch <= '9') {
                ++digit_count;
            } else if (ch != ',' && ch != '.' && ch != '/' && ch != 'x' && ch != '(' && ch != ')') {
                pure_num_or_dim = false;
                break;
            }
        }
        if (pure_num_or_dim && digit_count > 0 && lower.size() <= 8) {
            continue;
        }

        if (!result.empty()) {
            result.push_back(' ');
        }
        result += tok;
    }
    return result;
}

float LevenshteinSimilarity(const std::string& a, const std::string& b) {
    if (a.empty() && b.empty()) {
        return 1.0f;
    }
    if (a.empty() || b.empty()) {
        return 0.0f;
    }
    if (a == b) {
        return 1.0f;
    }

    const size_t m = a.size();
    const size_t n = b.size();
    std::vector<size_t> prev(n + 1);
    std::vector<size_t> curr(n + 1);
    for (size_t j = 0; j <= n; ++j) {
        prev[j] = j;
    }

    for (size_t i = 1; i <= m; ++i) {
        curr[0] = i;
        for (size_t j = 1; j <= n; ++j) {
            const size_t cost = (a[i - 1] == b[j - 1]) ? 0u : 1u;
            curr[j] = std::min({
                prev[j] + 1u,
                curr[j - 1] + 1u,
                prev[j - 1] + cost
            });
        }
        std::swap(prev, curr);
    }

    const size_t max_len = std::max(m, n);
    return 1.0f - (static_cast<float>(prev[n]) / static_cast<float>(max_len));
}

uint64_t ComputeDHashBgra(const uint8_t* bgra, int width, int height, int stride) {
    if (!bgra || width <= 0 || height <= 0 || stride < width * 4) {
        return 0;
    }
    constexpr int kGridW = 9;
    constexpr int kGridH = 8;
    std::array<uint32_t, kGridW * kGridH> gray{};

    for (int gy = 0; gy < kGridH; ++gy) {
        const int y0 = (gy * height) / kGridH;
        const int y1 = std::max(y0 + 1, ((gy + 1) * height) / kGridH);
        for (int gx = 0; gx < kGridW; ++gx) {
            const int x0 = (gx * width) / kGridW;
            const int x1 = std::max(x0 + 1, ((gx + 1) * width) / kGridW);
            uint32_t sum = 0;
            uint32_t count = 0;
            for (int y = y0; y < y1; ++y) {
                const uint8_t* row = bgra + static_cast<size_t>(y) * stride;
                for (int x = x0; x < x1; ++x) {
                    sum += BgraLuma(row + x * 4);
                    ++count;
                }
            }
            gray[static_cast<size_t>(gy * kGridW + gx)] = (count > 0) ? (sum / count) : 0u;
        }
    }

    uint64_t hash = 0;
    int bit = 0;
    for (int gy = 0; gy < kGridH; ++gy) {
        for (int gx = 0; gx < kGridW - 1; ++gx) {
            const uint32_t left = gray[static_cast<size_t>(gy * kGridW + gx)];
            const uint32_t right = gray[static_cast<size_t>(gy * kGridW + gx + 1)];
            if (left < right) {
                hash |= (uint64_t{1} << bit);
            }
            ++bit;
        }
    }
    return hash;
}

uint64_t ComputeDHashRgba(const uint8_t* rgba, int width, int height) {
    if (!rgba || width <= 0 || height <= 0) {
        return 0;
    }
    constexpr int kGridW = 9;
    constexpr int kGridH = 8;
    std::array<uint32_t, kGridW * kGridH> gray{};

    for (int gy = 0; gy < kGridH; ++gy) {
        const int y0 = (gy * height) / kGridH;
        const int y1 = std::max(y0 + 1, ((gy + 1) * height) / kGridH);
        for (int gx = 0; gx < kGridW; ++gx) {
            const int x0 = (gx * width) / kGridW;
            const int x1 = std::max(x0 + 1, ((gx + 1) * width) / kGridW);
            uint32_t sum = 0;
            uint32_t count = 0;
            for (int y = y0; y < y1; ++y) {
                const uint8_t* row = rgba + static_cast<size_t>(y) * width * 4u;
                for (int x = x0; x < x1; ++x) {
                    sum += RgbaLumaDarkSlot(row + x * 4);
                    ++count;
                }
            }
            gray[static_cast<size_t>(gy * kGridW + gx)] = (count > 0) ? (sum / count) : 0u;
        }
    }

    uint64_t hash = 0;
    int bit = 0;
    for (int gy = 0; gy < kGridH; ++gy) {
        for (int gx = 0; gx < kGridW - 1; ++gx) {
            const uint32_t left = gray[static_cast<size_t>(gy * kGridW + gx)];
            const uint32_t right = gray[static_cast<size_t>(gy * kGridW + gx + 1)];
            if (left < right) {
                hash |= (uint64_t{1} << bit);
            }
            ++bit;
        }
    }
    return hash;
}

int HammingDistance64(uint64_t a, uint64_t b) noexcept {
    return std::popcount(a ^ b);
}

float DHashSimilarity(uint64_t a, uint64_t b) noexcept {
    const int dist = HammingDistance64(a, b);
    return 1.0f - (static_cast<float>(dist) / 64.0f);
}

bool HasContainerHeader(const std::vector<OcrLine>& lines) {
    static const std::array<const char*, 24> kKeywords = {
        "bag", "backpack", "inventory", "trunk", "storage", "stash",
        "loot", "safe", "crate", "container", "locker", "chest", "cargo", "vault",
        "canta", "envanter", "bagaj", "depo", "kasa", "sandik",
        "ganimet", "dolap", "kargo", "zula"
    };

    for (const auto& line : lines) {
        const std::string norm = NormalizeLootText(line.text);
        if (norm.empty()) {
            continue;
        }
        const std::string conf = NormalizeOcrConfusables(norm);
        const auto tokens = SplitTokens(norm);
        const auto conf_tokens = SplitTokens(conf);

        for (const char* kw : kKeywords) {
            const std::string keyword(kw);
            const std::string kw_conf = NormalizeOcrConfusables(keyword);
            for (const auto& tok : tokens) {
                if (tok == keyword ||
                    (keyword.size() >= 6 && LevenshteinSimilarity(tok, keyword) >= 0.85f)) {
                    return true;
                }
            }
            for (const auto& tok : conf_tokens) {
                if (tok == kw_conf) {
                    return true;
                }
            }
        }
    }
    return false;
}

} // namespace vision_util

void ItemMatcher::RebuildIconBindings() {
    fast_icon_index_.clear();
    fast_icon_index_.reserve(entries_.size());

    for (uint32_t i = 0; i < static_cast<uint32_t>(entries_.size()); ++i) {
        auto& entry = entries_[i];
        bool bound = entry.has_icon_hash;

        if (!icon_hash_cache_.empty()) {
            const std::string icon_key = ToLowerAscii(entry.item.icon_slug);
            const std::string slug_key = ToLowerAscii(entry.item.slug);
            auto it = !icon_key.empty() ? icon_hash_cache_.find(icon_key) : icon_hash_cache_.end();
            if (it == icon_hash_cache_.end() && !slug_key.empty()) {
                it = icon_hash_cache_.find(slug_key);
            }
            if (it != icon_hash_cache_.end()) {
                entry.icon_dhash = it->second;
                entry.has_icon_hash = true;
                bound = true;
            }
        }

        if (bound) {
            fast_icon_index_.push_back(FastIconEntry{entry.icon_dhash, i, 0u});
        }
    }
}

void ItemMatcher::SetCatalog(const std::vector<Item>& items) {
    entries_.clear();
    entries_.reserve(items.size());
    for (const auto& item : items) {
        IndexedItem idx{};
        idx.item = item;
        idx.norm_en = vision_util::NormalizeLootText(item.name_en);
        idx.conf_en = vision_util::NormalizeOcrConfusables(idx.norm_en);
        idx.tokens_en = SplitTokens(idx.norm_en);

        if (!item.name_tr.empty()) {
            idx.norm_tr = vision_util::NormalizeLootText(item.name_tr);
            idx.conf_tr = vision_util::NormalizeOcrConfusables(idx.norm_tr);
            idx.tokens_tr = SplitTokens(idx.norm_tr);
        }
        entries_.push_back(std::move(idx));
    }
    RebuildIconBindings();
}

std::vector<std::pair<std::string, uint64_t>> ItemMatcher::HashDirectoryParallel(
    const std::filesystem::path& icons_dir,
    const std::unordered_map<std::string, uint64_t>* skip_existing) {
    std::vector<std::pair<std::string, uint64_t>> results;
    if (icons_dir.empty()) {
        return results;
    }
    std::error_code ec;
    if (!std::filesystem::exists(icons_dir, ec) || !std::filesystem::is_directory(icons_dir, ec)) {
        return results;
    }

    struct WorkItem {
        std::filesystem::path path;
        std::string stem_lower;
    };

    std::vector<WorkItem> files;
    files.reserve(512);
    uint64_t dir_total_bytes = 0;
    int64_t dir_max_mtime = 0;
    size_t total_icon_files = 0;

    for (const auto& dir_entry : std::filesystem::directory_iterator(icons_dir, ec)) {
        if (ec || !dir_entry.is_regular_file(ec)) {
            continue;
        }
        const auto& p = dir_entry.path();
        if (!IsSupportedIconExtension(p)) {
            continue;
        }
        std::string stem = ToLowerAscii(p.stem().string());
        if (stem.empty()) {
            continue;
        }
        ++total_icon_files;
        const auto fsize = dir_entry.file_size(ec);
        if (!ec) {
            dir_total_bytes += static_cast<uint64_t>(fsize);
        }
        const auto mtime = dir_entry.last_write_time(ec);
        if (!ec) {
            dir_max_mtime = std::max(dir_max_mtime, static_cast<int64_t>(mtime.time_since_epoch().count()));
        }
        if (skip_existing && skip_existing->find(stem) != skip_existing->end()) {
            continue;
        }
        files.push_back(WorkItem{p, std::move(stem)});
    }

    if (files.empty()) {
        return results;
    }

    // Fast validated dHash cache in %TEMP%\RobRunAssistant\icon_dhash_v1.cache
    // (never writes into assets/; automatically invalidated if file count, bytes, or mtime changes).
    constexpr uint32_t kCacheMagic = 0x52524448u; // "RRDH"
    constexpr uint32_t kCacheVersion = 1u;
    std::filesystem::path cache_file;
    const bool use_cache = (skip_existing == nullptr && total_icon_files >= 32);
    if (use_cache) {
        const auto temp_dir = std::filesystem::temp_directory_path(ec);
        if (!ec && !temp_dir.empty()) {
            cache_file = temp_dir / "RobRunAssistant" / "icon_dhash_v1.cache";
            std::ifstream in(cache_file, std::ios::binary);
            if (in.is_open()) {
                uint32_t magic = 0, version = 0, count = 0;
                uint64_t cached_bytes = 0;
                int64_t cached_mtime = 0;
                in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
                in.read(reinterpret_cast<char*>(&version), sizeof(version));
                in.read(reinterpret_cast<char*>(&count), sizeof(count));
                in.read(reinterpret_cast<char*>(&cached_bytes), sizeof(cached_bytes));
                in.read(reinterpret_cast<char*>(&cached_mtime), sizeof(cached_mtime));
                if (in.good() &&
                    magic == kCacheMagic &&
                    version == kCacheVersion &&
                    count == static_cast<uint32_t>(total_icon_files) &&
                    cached_bytes == dir_total_bytes &&
                    cached_mtime == dir_max_mtime) {
                    results.reserve(count);
                    bool read_ok = true;
                    for (uint32_t i = 0; i < count; ++i) {
                        uint16_t len = 0;
                        uint64_t dhash = 0;
                        in.read(reinterpret_cast<char*>(&len), sizeof(len));
                        in.read(reinterpret_cast<char*>(&dhash), sizeof(dhash));
                        if (!in.good() || len == 0 || len > 512) {
                            read_ok = false;
                            break;
                        }
                        std::string stem(len, '\0');
                        in.read(stem.data(), len);
                        if (!in.good()) {
                            read_ok = false;
                            break;
                        }
                        results.emplace_back(std::move(stem), dhash);
                    }
                    if (read_ok && results.size() == count) {
                        return results;
                    }
                    results.clear();
                }
            }
        }
    }

    const unsigned hw = std::thread::hardware_concurrency();
    const size_t thread_count = std::clamp<size_t>(
        hw > 0 ? static_cast<size_t>(hw) : 4u,
        1u,
        std::min<size_t>(16u, files.size()));

    if (thread_count <= 1 || files.size() < 8) {
        results.reserve(files.size());
        for (const auto& f : files) {
            int w = 0, h = 0, channels = 0;
            const std::string path_str = f.path.string();
            unsigned char* pixels = stbi_load(path_str.c_str(), &w, &h, &channels, 4);
            if (pixels && w > 0 && h > 0) {
                const uint64_t dhash = vision_util::ComputeDHashRgba(pixels, w, h);
                results.emplace_back(f.stem_lower, dhash);
            }
            if (pixels) {
                stbi_image_free(pixels);
            }
        }
        return results;
    }

    std::vector<std::vector<std::pair<std::string, uint64_t>>> buckets(thread_count);
    std::atomic<size_t> next_idx{0};
    std::vector<std::thread> workers;
    workers.reserve(thread_count);

    for (size_t t = 0; t < thread_count; ++t) {
        workers.emplace_back([&, t]() {
            auto& out = buckets[t];
            out.reserve((files.size() / thread_count) + 8);
            while (true) {
                const size_t idx = next_idx.fetch_add(1, std::memory_order_relaxed);
                if (idx >= files.size()) {
                    break;
                }
                const auto& f = files[idx];
                int w = 0, h = 0, channels = 0;
                const std::string path_str = f.path.string();
                unsigned char* pixels = stbi_load(path_str.c_str(), &w, &h, &channels, 4);
                if (pixels && w > 0 && h > 0) {
                    const uint64_t dhash = vision_util::ComputeDHashRgba(pixels, w, h);
                    out.emplace_back(f.stem_lower, dhash);
                }
                if (pixels) {
                    stbi_image_free(pixels);
                }
            }
        });
    }

    for (auto& w : workers) {
        if (w.joinable()) {
            w.join();
        }
    }

    size_t total = 0;
    for (const auto& b : buckets) {
        total += b.size();
    }
    results.reserve(total);
    for (auto& b : buckets) {
        for (auto& kv : b) {
            results.push_back(std::move(kv));
        }
    }

    if (use_cache && !cache_file.empty() && results.size() == total_icon_files) {
        std::filesystem::create_directories(cache_file.parent_path(), ec);
        std::ofstream out(cache_file, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
            const uint32_t count = static_cast<uint32_t>(results.size());
            out.write(reinterpret_cast<const char*>(&kCacheMagic), sizeof(kCacheMagic));
            out.write(reinterpret_cast<const char*>(&kCacheVersion), sizeof(kCacheVersion));
            out.write(reinterpret_cast<const char*>(&count), sizeof(count));
            out.write(reinterpret_cast<const char*>(&dir_total_bytes), sizeof(dir_total_bytes));
            out.write(reinterpret_cast<const char*>(&dir_max_mtime), sizeof(dir_max_mtime));
            for (const auto& [stem, dhash] : results) {
                const uint16_t len = static_cast<uint16_t>(std::min<size_t>(stem.size(), 512u));
                out.write(reinterpret_cast<const char*>(&len), sizeof(len));
                out.write(reinterpret_cast<const char*>(&dhash), sizeof(dhash));
                out.write(stem.data(), len);
            }
        }
    }

    return results;
}

int ItemMatcher::MergeIconHashes(const std::vector<std::pair<std::string, uint64_t>>& hashed_icons) {
    if (!hashed_icons.empty()) {
        icon_hash_cache_.reserve(icon_hash_cache_.size() + hashed_icons.size());
        for (const auto& [stem, dhash] : hashed_icons) {
            icon_hash_cache_[stem] = dhash;
        }
        RebuildIconBindings();
    }
    return static_cast<int>(icon_hash_cache_.size());
}

int ItemMatcher::LoadIconHashes(const std::filesystem::path& icons_dir) {
    auto newly_hashed = HashDirectoryParallel(icons_dir, &icon_hash_cache_);
    return MergeIconHashes(newly_hashed);
}

void ItemMatcher::RegisterIconHash(const std::string& item_slug, uint64_t dhash) {
    const std::string key = ToLowerAscii(item_slug);
    if (!key.empty()) {
        icon_hash_cache_[key] = dhash;
    }
    RebuildIconBindings();
}

std::optional<uint64_t> ItemMatcher::FindCachedIconHash(const std::string& stem_or_slug) const {
    const auto it = icon_hash_cache_.find(ToLowerAscii(stem_or_slug));
    if (it != icon_hash_cache_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<ItemMatch> ItemMatcher::MatchText(const std::string& ocr_text, float min_confidence) const {
    if (entries_.empty() || ocr_text.empty()) {
        return std::nullopt;
    }

    const std::string cleaned = vision_util::StripHudNoise(ocr_text);
    const std::string query_norm = vision_util::NormalizeLootText(cleaned.empty() ? ocr_text : cleaned);
    if (query_norm.size() < 2) {
        return std::nullopt;
    }
    const std::string query_conf = vision_util::NormalizeOcrConfusables(query_norm);
    const auto query_tokens = SplitTokens(query_norm);

    auto score_pair = [&](const std::string& target_norm,
                          const std::string& target_conf,
                          const std::vector<std::string>& target_tokens) -> float {
        if (target_norm.empty()) {
            return 0.0f;
        }
        if (query_norm == target_norm) {
            return 1.0f;
        }
        if (query_conf == target_conf) {
            return 0.98f;
        }

        float best = vision_util::LevenshteinSimilarity(query_norm, target_norm);
        const float conf_sim = vision_util::LevenshteinSimilarity(query_conf, target_conf) - 0.015f;
        best = std::max(best, conf_sim);

        if (!target_tokens.empty() && query_tokens.size() > target_tokens.size()) {
            const size_t win = target_tokens.size();
            for (size_t start = 0; start + win <= query_tokens.size(); ++start) {
                std::string window_str;
                for (size_t k = 0; k < win; ++k) {
                    if (k > 0) window_str.push_back(' ');
                    window_str += query_tokens[start + k];
                }
                const float w_sim = vision_util::LevenshteinSimilarity(window_str, target_norm);
                const float w_conf = vision_util::LevenshteinSimilarity(
                    vision_util::NormalizeOcrConfusables(window_str), target_conf) - 0.015f;
                best = std::max(best, std::max(w_sim, w_conf) - 0.02f);
            }
        }

        if (target_norm.size() <= 4 && best < 0.88f) {
            return 0.0f;
        }
        return best;
    };

    ItemMatch best_match{};
    float best_score = 0.0f;

    for (const auto& entry : entries_) {
        const float s_en = score_pair(entry.norm_en, entry.conf_en, entry.tokens_en);
        const float s_tr = score_pair(entry.norm_tr, entry.conf_tr, entry.tokens_tr);
        const bool is_tr = (s_tr > s_en);
        const float s = std::max(s_en, s_tr);

        if (s > best_score) {
            best_score = s;
            best_match.item = &entry.item;
            best_match.confidence = std::clamp(s, 0.0f, 1.0f);
            best_match.matched_turkish = is_tr;
            best_match.matched_by_icon = false;
        }
    }

    if (best_match.item != nullptr && best_score >= min_confidence) {
        return best_match;
    }
    return std::nullopt;
}

std::optional<ItemMatch> ItemMatcher::MatchIconHash(uint64_t dhash, float min_similarity) const {
    if (fast_icon_index_.empty()) {
        return std::nullopt;
    }

    int best_dist = 65;
    uint32_t best_idx = 0;

    // L1-cache-resident scan over contiguous 16-byte entries using hardware POPCNT.
    for (const auto& fe : fast_icon_index_) {
        const int dist = vision_util::HammingDistance64(dhash, fe.dhash);
        if (dist < best_dist) {
            best_dist = dist;
            best_idx = fe.entry_index;
            if (dist == 0) {
                break;
            }
        }
    }

    if (best_dist > 64) {
        return std::nullopt;
    }
    const float best_sim = 1.0f - (static_cast<float>(best_dist) / 64.0f);
    if (best_sim >= min_similarity && best_idx < entries_.size()) {
        ItemMatch m{};
        m.item = &entries_[best_idx].item;
        m.confidence = best_sim;
        m.matched_by_icon = true;
        m.matched_turkish = false;
        return m;
    }
    return std::nullopt;
}

InventoryScanner::InventoryScanner() = default;

InventoryScanner::~InventoryScanner() {
    Shutdown();
}

void InventoryScanner::JoinIconLoader() {
    icon_cancel_.store(true, std::memory_order_release);
    if (icon_loader_thread_.joinable()) {
        icon_loader_thread_.join();
    }
    icon_loading_.store(false, std::memory_order_release);
    icon_cancel_.store(false, std::memory_order_release);
}

bool InventoryScanner::Initialize(const std::filesystem::path& icons_dir) {
    icons_dir_ = icons_dir;
    capture_.Initialize(0);
    const bool ocr_ok = ocr_.Initialize();
    if (!icons_dir_.empty()) {
        // Non-blocking background load guarantees zero UI startup frame hitch.
        LoadIconLibraryAsync(icons_dir_);
    }
    return ocr_ok;
}

void InventoryScanner::Shutdown() {
    JoinIconLoader();
    ocr_.Shutdown();
    capture_.Shutdown();
}

int InventoryScanner::LoadIconLibrary(const std::filesystem::path& icons_dir) {
    JoinIconLoader();
    const auto start = SteadyClock::now();
    icons_dir_ = icons_dir;

    // Decode & hash icons in parallel without holding data_mutex_.
    auto hashed = ItemMatcher::HashDirectoryParallel(icons_dir, nullptr);

    int total = 0;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        total = matcher_.MergeIconHashes(hashed);
    }
    const double ms = std::chrono::duration<double, std::milli>(SteadyClock::now() - start).count();
    last_icon_load_ms_.store(ms, std::memory_order_release);
    return total;
}

void InventoryScanner::LoadIconLibraryAsync(const std::filesystem::path& icons_dir) {
    JoinIconLoader();
    if (icons_dir.empty()) {
        return;
    }
    icons_dir_ = icons_dir;
    icon_cancel_.store(false, std::memory_order_release);
    icon_loading_.store(true, std::memory_order_release);

    icon_loader_thread_ = std::thread([this, dir = icons_dir]() {
        const auto start = SteadyClock::now();
        auto hashed = ItemMatcher::HashDirectoryParallel(dir, nullptr);
        if (!icon_cancel_.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lock(data_mutex_);
            matcher_.MergeIconHashes(hashed);
        }
        const double ms = std::chrono::duration<double, std::milli>(SteadyClock::now() - start).count();
        last_icon_load_ms_.store(ms, std::memory_order_release);
        icon_loading_.store(false, std::memory_order_release);
    });
}

size_t InventoryScanner::LoadedIconCount() const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    return matcher_.IconHashCount();
}

size_t InventoryScanner::BoundIconCount() const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    return matcher_.BoundIconCount();
}

void InventoryScanner::UpdateCatalog(const std::vector<Item>& items) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    matcher_.SetCatalog(items);
    advisor_.CalibrateFromCatalog(items);
}

void InventoryScanner::UpdateContext(const std::vector<CollectionSet>& collections,
                                     const std::vector<Heist>& heists) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    collections_ = collections;
    heists_ = heists;
}

void InventoryScanner::SetLanguage(const std::string& lang) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    language_ = (lang == "tr") ? "tr" : "en";
}

std::vector<uint8_t> InventoryScanner::ComputeFrameFingerprint(const CapturedFrame& frame) {
    constexpr int kW = 32;
    constexpr int kH = 18;
    std::vector<uint8_t> fp(kW * kH, 0);
    if (!frame.IsValid()) {
        return fp;
    }
    for (int y = 0; y < kH; ++y) {
        const int sy = (y * frame.height + frame.height / 2) / kH;
        const int clamped_y = std::clamp(sy, 0, frame.height - 1);
        const uint8_t* row = frame.bgra.data() + static_cast<size_t>(clamped_y) * frame.stride;
        for (int x = 0; x < kW; ++x) {
            const int sx = (x * frame.width + frame.width / 2) / kW;
            const int clamped_x = std::clamp(sx, 0, frame.width - 1);
            fp[static_cast<size_t>(y * kW + x)] = BgraLuma(row + clamped_x * 4);
        }
    }
    return fp;
}

float InventoryScanner::ComputeFingerprintDiff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    if (a.empty() || a.size() != b.size()) {
        return 1.0f;
    }
    uint64_t total_diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        total_diff += static_cast<uint64_t>(std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
    }
    return static_cast<float>(total_diff) / (static_cast<float>(a.size()) * 255.0f);
}

std::vector<DetectedPanel> InventoryScanner::DetectInventoryPanels(const CapturedFrame& frame) {
    std::vector<DetectedPanel> panels;
    if (!frame.IsValid() || frame.width < 320 || frame.height < 200) {
        return panels;
    }

    constexpr int kGridW = 64;
    constexpr int kGridH = 36;
    std::array<uint8_t, kGridW * kGridH> dark_mask{};

    for (int gy = 0; gy < kGridH; ++gy) {
        const int sy = std::clamp((gy * frame.height + frame.height / 2) / kGridH, 0, frame.height - 1);
        const uint8_t* row = frame.bgra.data() + static_cast<size_t>(sy) * frame.stride;
        for (int gx = 0; gx < kGridW; ++gx) {
            const int sx = std::clamp((gx * frame.width + frame.width / 2) / kGridW, 0, frame.width - 1);
            const uint8_t* px = row + sx * 4;
            const uint8_t luma = BgraLuma(px);
            const int sat = BgraSaturation(px);
            if (luma >= 8 && luma <= 62 && sat <= 34) {
                dark_mask[static_cast<size_t>(gy * kGridW + gx)] = 1;
            }
        }
    }

    std::array<uint8_t, kGridW * kGridH> visited{};
    std::vector<std::pair<int, int>> stack;
    stack.reserve(256);

    for (int gy = 0; gy < kGridH; ++gy) {
        for (int gx = 0; gx < kGridW; ++gx) {
            const size_t idx = static_cast<size_t>(gy * kGridW + gx);
            if (!dark_mask[idx] || visited[idx]) {
                continue;
            }
            visited[idx] = 1;
            stack.clear();
            stack.emplace_back(gx, gy);

            int min_x = gx, max_x = gx, min_y = gy, max_y = gy;
            int area = 0;

            while (!stack.empty()) {
                auto [cx, cy] = stack.back();
                stack.pop_back();
                ++area;
                min_x = std::min(min_x, cx);
                max_x = std::max(max_x, cx);
                min_y = std::min(min_y, cy);
                max_y = std::max(max_y, cy);

                constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (const auto& d : kDirs) {
                    const int nx = cx + d[0];
                    const int ny = cy + d[1];
                    if (nx >= 0 && nx < kGridW && ny >= 0 && ny < kGridH) {
                        const size_t nidx = static_cast<size_t>(ny * kGridW + nx);
                        if (dark_mask[nidx] && !visited[nidx]) {
                            visited[nidx] = 1;
                            stack.emplace_back(nx, ny);
                        }
                    }
                }
            }

            const int bw = max_x - min_x + 1;
            const int bh = max_y - min_y + 1;
            const float fill_ratio = static_cast<float>(area) / static_cast<float>(bw * bh);
            const float rel_w = static_cast<float>(bw) / static_cast<float>(kGridW);
            const float rel_h = static_cast<float>(bh) / static_cast<float>(kGridH);

            if (rel_w >= 0.08f && rel_w <= 0.65f &&
                rel_h >= 0.12f && rel_h <= 0.85f &&
                fill_ratio >= 0.55f) {
                DetectedPanel panel{};
                panel.bounds.x = (min_x * frame.width) / kGridW;
                panel.bounds.y = (min_y * frame.height) / kGridH;
                panel.bounds.width = ((max_x + 1) * frame.width) / kGridW - panel.bounds.x;
                panel.bounds.height = ((max_y + 1) * frame.height) / kGridH - panel.bounds.y;

                const int est_cell = std::max(32, static_cast<int>(std::lround(frame.height * 0.048f)));
                const int header_h = std::min(panel.bounds.height / 4, static_cast<int>(std::lround(est_cell * 0.9f)));
                const int cols = std::min(12, std::max(1, panel.bounds.width / est_cell));
                const int rows = std::min(12, std::max(1, (panel.bounds.height - header_h) / est_cell));
                if (cols >= 2 && rows >= 2) {
                    const int cell_w = panel.bounds.width / cols;
                    const int cell_h = (panel.bounds.height - header_h) / rows;
                    for (int r = 0; r < rows; ++r) {
                        for (int c = 0; c < cols; ++c) {
                            ScreenRect cell{};
                            cell.x = panel.bounds.x + c * cell_w;
                            cell.y = panel.bounds.y + header_h + r * cell_h;
                            cell.width = cell_w;
                            cell.height = cell_h;
                            panel.cells.push_back(cell);
                        }
                    }
                }
                panels.push_back(std::move(panel));
            }
        }
    }

    return panels;
}

ScanResult InventoryScanner::EvaluateOcrLines(const std::vector<OcrLine>& lines, double elapsed_ms) const {
    std::lock_guard<std::mutex> lock(data_mutex_);

    std::vector<MatchedLootCandidate> candidates;
    candidates.reserve(lines.size());

    for (const auto& line : lines) {
        auto match = matcher_.MatchText(line.text);
        if (!match || !match->item) {
            continue;
        }

        const float pad_x = std::max(4.0f, line.height * 0.25f);
        const float pad_y = std::max(3.0f, line.height * 0.20f);
        MatchedLootCandidate cand{};
        cand.x = std::max(0.0f, line.x - pad_x);
        cand.y = std::max(0.0f, line.y - pad_y);
        cand.w = std::max(24.0f, line.width + pad_x * 2.0f);
        cand.h = std::max(18.0f, line.height + pad_y * 2.0f);
        cand.item = *match->item;
        cand.confidence = match->confidence;

        bool duplicate = false;
        for (auto& existing : candidates) {
            if (existing.item.slug == cand.item.slug &&
                RectIoU(existing.x, existing.y, existing.w, existing.h,
                        cand.x, cand.y, cand.w, cand.h) > 0.35f) {
                if (cand.confidence > existing.confidence) {
                    existing = cand;
                }
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            candidates.push_back(std::move(cand));
        }
    }

    return advisor_.BuildScanResult(candidates, collections_, heists_, language_, elapsed_ms);
}

ScanResult InventoryScanner::ScanFrame(const CapturedFrame& frame) {
    const auto start = SteadyClock::now();
    if (!frame.IsValid()) {
        return {};
    }

    std::string lang_copy;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        lang_copy = language_;
    }

    // 1. Detect dark inventory panels & grid cell clusters.
    const auto panels = DetectInventoryPanels(frame);

    // 2. Run native WinRT OCR on detected panels (faster & higher signal), or full frame fallback.
    std::vector<OcrLine> all_lines;
    if (!panels.empty()) {
        for (const auto& panel : panels) {
            const auto ocr_res = ocr_.RecognizeRegion(frame, panel.bounds, lang_copy, false);
            if (ocr_res.ok) {
                all_lines.insert(all_lines.end(), ocr_res.lines.begin(), ocr_res.lines.end());
            }
        }
    }
    if (all_lines.empty()) {
        const auto ocr_res = ocr_.RecognizeFrame(frame, lang_copy);
        if (ocr_res.ok) {
            all_lines = std::move(ocr_res.lines);
        }
    }

    // 3. Match OCR lines + optional L1-cache dHash icon lookups under data_mutex_.
    ScanResult result{};
    {
        std::lock_guard<std::mutex> lock(data_mutex_);

        std::vector<MatchedLootCandidate> candidates;
        for (const auto& line : all_lines) {
            auto match = matcher_.MatchText(line.text);
            if (!match || !match->item) {
                continue;
            }
            const float pad_x = std::max(4.0f, line.height * 0.25f);
            const float pad_y = std::max(3.0f, line.height * 0.20f);
            MatchedLootCandidate cand{};
            cand.x = std::max(0.0f, line.x - pad_x);
            cand.y = std::max(0.0f, line.y - pad_y);
            cand.w = std::max(24.0f, line.width + pad_x * 2.0f);
            cand.h = std::max(18.0f, line.height + pad_y * 2.0f);
            cand.item = *match->item;
            cand.confidence = match->confidence;
            candidates.push_back(std::move(cand));
        }

        if (matcher_.BoundIconCount() > 0) {
            for (const auto& panel : panels) {
                for (const auto& cell : panel.cells) {
                    if (cell.x < 0 || cell.y < 0 ||
                        cell.x + cell.width > frame.width ||
                        cell.y + cell.height > frame.height) {
                        continue;
                    }
                    const float sx = static_cast<float>(frame.origin_x + cell.x);
                    const float sy = static_cast<float>(frame.origin_y + cell.y);
                    const float sw = static_cast<float>(cell.width);
                    const float sh = static_cast<float>(cell.height);

                    bool already_covered = false;
                    for (const auto& c : candidates) {
                        if (RectIoU(c.x, c.y, c.w, c.h, sx, sy, sw, sh) > 0.25f) {
                            already_covered = true;
                            break;
                        }
                    }
                    if (already_covered) {
                        continue;
                    }

                    const uint8_t* cell_ptr = frame.bgra.data() +
                                              static_cast<size_t>(cell.y) * frame.stride +
                                              static_cast<size_t>(cell.x) * 4u;
                    const uint64_t cell_hash = vision_util::ComputeDHashBgra(
                        cell_ptr, cell.width, cell.height, frame.stride);
                    auto icon_match = matcher_.MatchIconHash(cell_hash, 0.86f);
                    if (icon_match && icon_match->item) {
                        MatchedLootCandidate cand{};
                        cand.x = sx;
                        cand.y = sy;
                        cand.w = sw;
                        cand.h = sh;
                        cand.item = *icon_match->item;
                        cand.confidence = icon_match->confidence;
                        candidates.push_back(std::move(cand));
                    }
                }
            }
        }

        const double elapsed_ms = std::chrono::duration<double, std::milli>(SteadyClock::now() - start).count();
        result = advisor_.BuildScanResult(candidates, collections_, heists_, language_, elapsed_ms);
        last_result_ = result;
    }

    return result;
}

ScanResult InventoryScanner::ScanWindow(void* target_hwnd) {
    if (!capture_.CaptureWindow(target_hwnd, frame_buffer_)) {
        return {};
    }
    return ScanFrame(frame_buffer_);
}

bool InventoryScanner::TickAutoDetect(void* target_hwnd, const AppSettings& settings) {
    if (!settings.scan_mode_auto) {
        return false;
    }

    const int interval_ms = std::clamp(settings.scan_interval_ms, 500, 3000);
    const auto now = SteadyClock::now();
    if (last_auto_check_.time_since_epoch().count() != 0) {
        const auto since_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_auto_check_).count();
        if (since_ms < interval_ms) {
            return false;
        }
    }
    last_auto_check_ = now;

    if (!capture_.CaptureWindow(target_hwnd, frame_buffer_)) {
        return false;
    }

    auto fp = ComputeFrameFingerprint(frame_buffer_);
    const float diff = ComputeFingerprintDiff(last_fingerprint_, fp);
    last_fingerprint_ = std::move(fp);

    if (diff < 0.015f) {
        return false;
    }

    const auto panels = DetectInventoryPanels(frame_buffer_);
    if (panels.empty()) {
        if (auto_container_was_open_) {
            auto_container_was_open_ = false;
            ClearLastResult();
        }
        return false;
    }

    std::string lang_copy;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        lang_copy = language_;
    }

    bool header_detected = false;
    for (const auto& panel : panels) {
        ScreenRect header_strip = panel.bounds;
        header_strip.height = std::max(28, std::min(panel.bounds.height / 4, frame_buffer_.height / 10));
        const auto hdr_ocr = ocr_.RecognizeRegion(frame_buffer_, header_strip, lang_copy, true);
        if (hdr_ocr.ok && vision_util::HasContainerHeader(hdr_ocr.lines)) {
            header_detected = true;
            break;
        }
    }

    if (!header_detected) {
        if (auto_container_was_open_) {
            auto_container_was_open_ = false;
            ClearLastResult();
        }
        return false;
    }

    auto_container_was_open_ = true;
    ScanFrame(frame_buffer_);
    return true;
}

ScanResult InventoryScanner::GetLastResult() const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    return last_result_;
}

void InventoryScanner::ClearLastResult() {
    std::lock_guard<std::mutex> lock(data_mutex_);
    last_result_ = {};
}

} // namespace rr
