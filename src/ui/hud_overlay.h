#pragma once

#include "data/database.h"
#include "data/models.h"
#include "ui/tactical_map.h"
#include "ui/texture_cache.h"
#include "ui/theme.h"

#include <vector>

namespace rr::ui {

struct HudContext {
    const GameLiveState& live_state;
    const ScanResult& last_scan;
    double seconds_since_scan = 999.0;
    const std::vector<TimerEntry>& timers;
    const std::vector<Heist>& heists;
    const std::vector<MapMarker>& markers;
    const AppSettings& settings;
    Database* db = nullptr;
    TacticalMap* tactical_map = nullptr;
    TextureCache* textures = nullptr;
    bool* map_overlay_open = nullptr;
    bool menu_open = false;
};

class HudOverlay {
public:
    HudOverlay() = default;

    // Renders the click-through in-game D3D11 HUD:
    // - Subtle top-edge status capsule with `INS · Menu` micro-hint, Zone, Life state, Ping/Region, Active Timers
    // - Pinned Heist HUD Checklist card (shows required Drills, USBs, Keys w/ real mini icons, open time, security)
    // - Smart Inventory Scan overlay boxes ($/slot pills + Drop/Keep recommendation strip)
    // - Toggleable corner translucent mini-map with real map texture
    // - Interactive Tactical Map modal when Alt+M is open
    void Render(const HudContext& ctx);

private:
    void RenderTopStatusCapsule(ImDrawList* dl, ImVec2 display_size, const HudContext& ctx, float alpha);
    void RenderPinnedHeistChecklist(ImDrawList* dl, ImVec2 display_size, const HudContext& ctx, float alpha);
    void RenderScanBoxes(ImDrawList* dl, ImVec2 display_size, const HudContext& ctx, float alpha);
    void RenderDropKeepStrip(ImDrawList* dl, ImVec2 display_size, const HudContext& ctx, float alpha);

    static ImVec4 PriorityColor(LootPriority p);
    static const char* PriorityBadgeKey(LootPriority p);
};

} // namespace rr::ui
