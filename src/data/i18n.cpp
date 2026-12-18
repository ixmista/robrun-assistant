#include "data/i18n.h"

#include <algorithm>
#include <fstream>

#if __has_include(<nlohmann/json.hpp>)
#include <nlohmann/json.hpp>
#else
#include "nlohmann/json.hpp"
#endif

namespace rr {

I18n& I18n::Instance() {
    static I18n instance;
    return instance;
}

const char* I18n::T(const char* key) {
    return Instance().Get(key);
}

const char* I18n::T(const std::string& key) {
    return Instance().Get(key);
}

std::string I18n::Format(const std::string& key,
                         const std::unordered_map<std::string, std::string>& vars) {
    std::string out = Instance().Get(key);
    for (const auto& [k, v] : vars) {
        const std::string token = "{" + k + "}";
        size_t pos = 0;
        while ((pos = out.find(token, pos)) != std::string::npos) {
            out.replace(pos, token.size(), v);
            pos += v.size();
        }
    }
    return out;
}

bool I18n::LoadDirectory(const std::filesystem::path& i18n_dir) {
    if (!std::filesystem::exists(i18n_dir) || !std::filesystem::is_directory(i18n_dir)) {
        return false;
    }

    bool any_loaded = false;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(i18n_dir, ec)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const auto ext = entry.path().extension().string();
        if (ext == ".json" || ext == ".JSON") {
            const std::string lang = entry.path().stem().string();
            if (LoadLanguageFile(lang, entry.path())) {
                any_loaded = true;
            }
        }
    }
    return any_loaded;
}

bool I18n::LoadLanguageFile(const std::string& lang_code, const std::filesystem::path& json_path) {
    std::ifstream ifs(json_path, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }

    nlohmann::json parsed;
    try {
        ifs >> parsed;
    } catch (...) {
        return false;
    }

    if (!parsed.is_object()) {
        return false;
    }

    std::unordered_map<std::string, std::string> map;
    map.reserve(parsed.size());
    for (auto it = parsed.begin(); it != parsed.end(); ++it) {
        if (it.value().is_string()) {
            map.emplace(it.key(), it.value().get<std::string>());
        }
    }

    std::lock_guard<std::mutex> lock(mutex_);
    tables_[lang_code] = std::move(map);
    return true;
}

bool I18n::SetLanguage(const std::string& lang_code) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (tables_.find(lang_code) != tables_.end()) {
        current_lang_ = lang_code;
        return true;
    }
    // Allow setting "en" or "tr" even before files load so preference persists cleanly
    if (lang_code == "en" || lang_code == "tr") {
        current_lang_ = lang_code;
        return true;
    }
    return false;
}

std::string I18n::GetLanguage() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return current_lang_;
}

std::vector<std::string> I18n::AvailableLanguages() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> langs;
    langs.reserve(tables_.size());
    for (const auto& [k, _] : tables_) {
        langs.push_back(k);
    }
    std::sort(langs.begin(), langs.end());
    return langs;
}

const char* I18n::Get(const char* key) const {
    if (!key) {
        return "";
    }
    return Get(std::string(key));
}

const char* I18n::Get(const std::string& key) const {
    std::lock_guard<std::mutex> lock(mutex_);

    auto lang_it = tables_.find(current_lang_);
    if (lang_it != tables_.end()) {
        auto val_it = lang_it->second.find(key);
        if (val_it != lang_it->second.end()) {
            return val_it->second.c_str();
        }
    }

    // Fallback to English if active language is missing the key
    if (current_lang_ != "en") {
        auto en_it = tables_.find("en");
        if (en_it != tables_.end()) {
            auto val_it = en_it->second.find(key);
            if (val_it != en_it->second.end()) {
                return val_it->second.c_str();
            }
        }
    }

    // Fallback to the key string itself (stable address in node-based unordered_map)
    auto [it, _] = missing_cache_.emplace(key, key);
    return it->second.c_str();
}

bool I18n::HasKey(const std::string& key, const std::string& lang_code) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string& target = lang_code.empty() ? current_lang_ : lang_code;
    auto lang_it = tables_.find(target);
    if (lang_it == tables_.end()) {
        return false;
    }
    return lang_it->second.find(key) != lang_it->second.end();
}

std::vector<std::string> I18n::GetKeys(const std::string& lang_code) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> keys;
    auto lang_it = tables_.find(lang_code);
    if (lang_it == tables_.end()) {
        return keys;
    }
    keys.reserve(lang_it->second.size());
    for (const auto& [k, _] : lang_it->second) {
        keys.push_back(k);
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

} // namespace rr
