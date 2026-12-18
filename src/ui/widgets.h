#pragma once

#include "theme.h"

#include <string>

namespace rr::ui {

// Content-sized quiet-luxury matte card (`#15171C` surface, subtle `#282C35` border).
// Pass height == 0.0f for automatic content height (never uniform symmetric grids!).
// Pass semantic_bar_col with alpha > 0 ONLY when the card represents a live state.
bool BeginCard(const char* id,
               const char* eyebrow = nullptr,
               float width = 0.0f,
               float height = 0.0f,
               ImVec4 semantic_bar_col = ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
void EndCard();

// Quiet uppercase tracked eyebrow header (used on ONE typographic tier only)
void SectionEyebrow(const char* text, const char* icon = nullptr);

// Matte hairline divider inside cards
void HairlineSeparator();

// Custom pill toggle with sliding knob (80-140ms ease, instant under ReduceMotion)
bool PillToggle(const char* label, bool* v, const char* sublabel = nullptr, bool disabled = false);

// Smooth horizontal slider with recessed inset track and right-aligned tabular readout
bool StudioSlider(const char* label, float* v, float v_min, float v_max,
                  const char* fmt = "%.0f", float bar_w = 150.0f);
bool StudioSliderInt(const char* label, int* v, int v_min, int v_max,
                     const char* fmt = "%.0f", float bar_w = 150.0f);

// Segmented tab bar with sliding brass pill (150-200ms ease)
bool SegmentedTabs(const char* id, const char* const* labels, int count, int* current);

// Compact top-bar navigation tabs with icon + label and smooth brass underline
struct TopTabDef {
    const char* icon;
    const char* label;
};
bool CompactTopTabs(const char* id, const TopTabDef* tabs, int count, int* current);

// Compact pill filter button (categories, rarities, map layers)
bool FilterPill(const char* label, bool active, ImVec4 active_tone = ImVec4(0.0f, 0.0f, 0.0f, 0.0f));

// Studio button: raised matte secondary or heist-brass primary
bool StudioButton(const char* label, ImVec2 size = ImVec2(0.0f, 0.0f), bool primary = false, bool disabled = false);

// Compact rounded semantic status badge (always pairs tone with text/icon)
void StatusBadge(const char* text, ImVec4 tone, const char* icon = nullptr);

// Recessed keycap hotkey badge (e.g. "Alt+F")
void HotkeyBadge(const char* keys);

// Inset search box with FontAwesome magnifying glass icon and clear button
bool SearchInput(const char* id, const char* hint, char* buf, size_t buf_size, float width = -1.0f);

// Horizontal metric comparison bar (weapons TTK/DPS, collection progress)
void StatBar(const char* label, float value, float max_value, const char* value_text,
             ImVec4 fill_col, float label_w = 115.0f, float bar_h = 8.0f);

// High-contrast KPI metric block (eyebrow + large tabular number + optional muted subtext)
void KpiMetric(const char* eyebrow, const char* value, const char* subtext = nullptr,
               ImVec4 value_col = ImVec4(0.0f, 0.0f, 0.0f, 0.0f));

// Subtle attribution footer (e.g., "Data powered by metaforge.app")
void AttributionFooter(const char* text);

// Formatting utilities (tabular-friendly currency & durations)
std::string FormatMoney(int amount);
std::string FormatMoneyPerSlot(double val);
std::string FormatDuration(int total_seconds);

} // namespace rr::ui
