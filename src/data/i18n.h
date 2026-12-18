#pragma once

#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace rr {

class I18n {
public:
    I18n() = default;

    // Global singleton used by UI via I18n::T("key")
    static I18n& Instance();

    // Static convenience helpers for UI rendering
    static const char* T(const char* key);
    static const char* T(const std::string& key);
    static std::string Format(const std::string& key,
                              const std::unordered_map<std::string, std::string>& vars);

    // Loads en.json and tr.json (and any other *.json) from i18n_dir
    bool LoadDirectory(const std::filesystem::path& i18n_dir);
    bool LoadLanguageFile(const std::string& lang_code, const std::filesystem::path& json_path);

    bool SetLanguage(const std::string& lang_code);
    std::string GetLanguage() const;
    std::vector<std::string> AvailableLanguages() const;

    const char* Get(const char* key) const;
    const char* Get(const std::string& key) const;
    bool HasKey(const std::string& key, const std::string& lang_code = {}) const;
    std::vector<std::string> GetKeys(const std::string& lang_code = "en") const;

private:
    mutable std::mutex mutex_;
    std::string current_lang_ = "en";
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> tables_;
    // Cache of fallback keys returned as stable const char* pointers when a key is missing
    mutable std::unordered_map<std::string, std::string> missing_cache_;
};

} // namespace rr
