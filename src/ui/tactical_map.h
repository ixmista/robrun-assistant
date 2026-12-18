#pragma once

#include "data/database.h"
#include "data/models.h"
#include "ui/texture_cache.h"
#include "ui/theme.h"

#include <functional>
#include <string>
#include <vector>

struct ID3D11Device;

namespace rr::ui {

class TacticalMap {
public:
    TacticalMap() = default;
    ~TacticalMap() = default;

    TacticalMap(const TacticalMap&) = delete;
    TacticalMap& operator=(const TacticalMap&) = delete;

    // Bind shared D3D11 TextureCache (loads real `assets/maps/*.png` + item icons for tooltips).
    void SetTextureCache(TextureCache* cache);
    // Backward-compatible wrapper (initializes internal fallback cache if SetTextureCache wasn't called)
    void SetDevice(ID3D11Device* device, const std::string& assets_root = "assets");
    void Shutdown();

    // Cross-app navigation helpers
    void FocusOnHeist(const std::string& heist_slug, const std::vector<Heist>& heists, Database* db = nullptr);
    void FocusOnMarker(int marker_id, Database* db = nullptr);
    void FocusOnKeySlug(const std::string& item_slug, const std::vector<Heist>& heists, Database* db = nullptr);

    void SetActiveMap(const std::string& map_id);
    const std::string& ActiveMap() const { return active_map_id_; }
    void RefreshMarkers(Database& db);

    // Optional callback when user clicks "Inspect Heist" or toggles Pin from the map
    struct MapActions {
        std::function<void(const std::string& heist_slug)> on_inspect_heist;
        std::function<void(const std::string& heist_slug, bool pinned)> on_pin_changed;
    };

    // Embedded full workspace map panel
    void RenderEmbedded(Database& db,
                        std::vector<Heist>& heists,
                        const std::string& lang,
                        ImVec2 size = ImVec2(0.0f, 0.0f),
                        bool* popout_requested = nullptr,
                        const MapActions* actions = nullptr);

    // Interactive overlay modal triggered in-game by Alt+M
    void RenderOverlayModal(Database& db,
                            std::vector<Heist>& heists,
                            const std::string& lang,
                            bool* open,
                            const MapActions* actions = nullptr);

    // Optional 2nd-monitor standalone window render
    void RenderPopoutWindow(Database& db,
                            std::vector<Heist>& heists,
                            const std::string& lang,
                            bool* open);

    // Const-heists overload for read-only callers (e.g., HudOverlay)
    void RenderOverlayModal(Database& db,
                            const std::vector<Heist>& heists,
                            const std::string& lang,
                            bool* open);
    void RenderPopoutWindow(Database& db,
                            const std::vector<Heist>& heists,
                            const std::string& lang,
                            bool* open);

    // Corner translucent mini-map for the click-through HUD overlay
    void RenderMiniMap(ImDrawList* dl,
                       ImVec2 pos,
                       float size,
                       float alpha,
                       const std::vector<Heist>& heists,
                       const std::vector<MapMarker>& markers,
                       NetworkZone current_zone) const;

private:
    struct LayerFlags {
        bool heists   = true;
        bool key_door = true;
        bool safe     = true;
        bool atm      = true;
        bool buyer    = true;
        bool cargo    = true;
        bool custom   = true;
    };

    TextureCache* ActiveCache() const { return external_cache_ ? external_cache_ : &owned_cache_; }
    void DrawProceduralMap(ImDrawList* dl, const std::string& map_id, ImVec2 p0, ImVec2 p1, float alpha) const;
    ImVec2 ComputeHeistNormPos(const Heist& heist, const std::vector<Heist>& all_heists) const;
    void DrawMapCanvas(Database& db,
                       std::vector<Heist>& heists,
                       const std::string& lang,
                       ImVec2 canvas_size,
                       bool show_inspector,
                       const MapActions* actions);
    void DrawPinIcon(ImDrawList* dl, ImVec2 center, const std::string& category, bool selected, bool hovered, bool pinned = false, float scale = 1.0f) const;

    TextureCache* external_cache_ = nullptr;
    mutable TextureCache owned_cache_;

    std::string active_map_id_ = "looty_bay";
    float zoom_ = 1.05f;
    float target_zoom_ = 1.05f;
    ImVec2 pan_ = ImVec2(0.0f, 0.0f);
    ImVec2 target_pan_ = ImVec2(0.0f, 0.0f);
    LayerFlags layers_{};

    bool markers_loaded_ = false;
    std::vector<MapMarker> markers_;

    std::string selected_heist_slug_;
    int selected_marker_id_ = -1;
    float focus_pulse_timer_ = 0.0f;

    bool pending_pin_popup_ = false;
    ImVec2 pending_pin_norm_ = ImVec2(0.5f, 0.5f);
    char new_pin_label_[96] = "";
    char new_pin_notes_[192] = "";
    int new_pin_category_idx_ = 0;
};

} // namespace rr::ui
