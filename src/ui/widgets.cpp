#include "widgets.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace rr::ui {

namespace {

struct ActiveCardState {
    ImVec4 semantic_bar;
};

static ActiveCardState g_card_stack[8];
static int g_card_depth = 0;

} // namespace

bool BeginCard(const char* id,
               const char* eyebrow,
               float width,
               float height,
               ImVec4 semantic_bar_col) {
    const Palette& p = Theme();
    if (g_card_depth < 8) {
        g_card_stack[g_card_depth].semantic_bar = semantic_bar_col;
    }
    ++g_card_depth;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Space::CardPadX, Space::CardPadY));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Radius::Card);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, p.surface);
    ImGui::PushStyleColor(ImGuiCol_Border, p.border);

    ImGuiChildFlags cflags = ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding;
    ImGuiWindowFlags wflags = ImGuiWindowFlags_None;
    if (height <= 0.0f) {
        cflags |= ImGuiChildFlags_AutoResizeY;
        wflags |= ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    }

    const bool open = ImGui::BeginChild(id, ImVec2(width, height), cflags, wflags);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);

    if (open && eyebrow && eyebrow[0] != '\0') {
        SectionEyebrow(eyebrow);
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
    }
    return open;
}

void EndCard() {
    ImVec4 bar_col(0.0f, 0.0f, 0.0f, 0.0f);
    if (g_card_depth > 0) {
        --g_card_depth;
        if (g_card_depth < 8) {
            bar_col = g_card_stack[g_card_depth].semantic_bar;
        }
    }
    if (bar_col.w > 0.01f) {
        ImGuiWindow* w = ImGui::GetCurrentWindow();
        if (w && w->DrawList) {
            const ImVec2 p0 = w->Pos;
            const ImVec2 p1 = w->Pos + w->Size;
            AccentBar(w->DrawList, p0, p1, Radius::Card, 2.5f, bar_col, bar_col.w);
        }
    }
    ImGui::EndChild();
}

void SectionEyebrow(const char* text, const char* icon) {
    if (!text) return;
    const Palette& p = Theme();
    ImFont* mf = Fonts().meta;
    if (mf) ImGui::PushFont(mf);

    ImGui::PushStyleColor(ImGuiCol_Text, p.text_sec);
    if (icon && icon[0] != '\0') {
        ImGui::Text("%s  %s", icon, text);
    } else {
        ImGui::TextUnformatted(text);
    }
    ImGui::PopStyleColor();

    if (mf) ImGui::PopFont();
}

void HairlineSeparator() {
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (!w || w->SkipItems) return;
    const Palette& p = Theme();
    const ImVec2 pos = w->DC.CursorPos;
    const float avail = ImGui::GetContentRegionAvail().x;
    const ImRect bb(pos, pos + ImVec2(avail, 9.0f));
    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, 0)) return;
    const float y = std::floor(pos.y + 4.5f) + 0.5f;
    w->DrawList->AddLine(ImVec2(pos.x, y), ImVec2(pos.x + avail, y), ColU32(p.border, 0.8f), 1.0f);
}

bool PillToggle(const char* label, bool* v, const char* sublabel, bool disabled) {
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (!w || w->SkipItems) return false;

    const Palette& p = Theme();
    const ImGuiID id = w->GetID(label);
    const char* end = ImGui::FindRenderedTextEnd(label);

    const float line_h = ImGui::GetTextLineHeight();
    const float sub_h  = (sublabel && sublabel[0]) ? (ImGui::GetTextLineHeight() * 0.88f + 2.0f) : 0.0f;
    const float row_h  = ImMax(28.0f, line_h + sub_h + 4.0f);
    const float avail  = ImGui::GetContentRegionAvail().x;
    const ImVec2 pos   = w->DC.CursorPos;
    const ImRect bb(pos, pos + ImVec2(avail, row_h));

    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, id)) return false;

    bool hovered = false;
    bool held = false;
    bool pressed = false;
    if (!disabled) {
        pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);
        if (pressed) {
            *v = !*v;
            ImGui::MarkItemEdited(id);
        }
    }

    const float t_on  = Anim(SubId(id, "on"), *v, 18.0f);
    const float t_hov = Anim(SubId(id, "hov"), hovered && !disabled, 16.0f);

    ImDrawList* dl = w->DrawList;
    const float track_w = 36.0f;
    const float track_h = 19.0f;
    const ImVec2 tmin(bb.Max.x - track_w, bb.Min.y + (row_h - track_h) * 0.5f);
    const ImVec2 tmax = tmin + ImVec2(track_w, track_h);

    const ImVec4 label_col = disabled
        ? p.text_dim
        : ImLerp(p.text_sec, p.text, ImMax(t_hov * 0.85f, t_on * 0.9f));

    const float text_y = sub_h > 0.0f ? (bb.Min.y + 2.0f) : (bb.Min.y + (row_h - line_h) * 0.5f);
    dl->AddText(ImVec2(bb.Min.x, text_y), ColU32(label_col), label, end);

    if (sublabel && sublabel[0]) {
        ImFont* mf = Fonts().meta;
        if (mf) ImGui::PushFont(mf);
        dl->AddText(ImVec2(bb.Min.x, text_y + line_h + 1.0f), ColU32(p.text_dim), sublabel);
        if (mf) ImGui::PopFont();
    }

    // Track: recessed inset when off, warm heist-brass when on
    ImVec4 track_col = ImLerp(p.inset, p.accent, t_on);
    if (disabled) track_col = WithAlpha(track_col, 0.45f);
    dl->AddRectFilled(tmin, tmax, ColU32(track_col), track_h * 0.5f);

    const ImVec4 border_col = ImLerp(ImLerp(p.border, p.border_strong, t_hov), p.accent, t_on * 0.5f);
    dl->AddRect(tmin, tmax, ColU32(border_col, disabled ? 0.4f : 1.0f), track_h * 0.5f, 0, 1.0f);

    const float knob_r = track_h * 0.5f - 3.0f;
    const float cx = ImLerp(tmin.x + 3.0f + knob_r, tmax.x - 3.0f - knob_r, t_on);
    const float cy = tmin.y + track_h * 0.5f;
    const ImVec4 knob_col = disabled ? p.text_dim : ImLerp(p.text_sec, p.on_accent, t_on);
    dl->AddCircleFilled(ImVec2(cx, cy), knob_r, ColU32(knob_col), 20);

    return pressed;
}

bool StudioSlider(const char* label, float* v, float v_min, float v_max,
                  const char* fmt, float bar_w) {
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (!w || w->SkipItems) return false;

    const Palette& p = Theme();
    const ImGuiID id = w->GetID(label);
    const char* end = ImGui::FindRenderedTextEnd(label);

    const float row_h = 28.0f;
    const float avail = ImGui::GetContentRegionAvail().x;
    const ImVec2 pos  = w->DC.CursorPos;
    const ImRect bb(pos, pos + ImVec2(avail, row_h));

    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, id)) return false;

    char val_buf[48];
    std::snprintf(val_buf, sizeof(val_buf), fmt, *v);
    ImFont* mono = Fonts().mono;
    if (mono) ImGui::PushFont(mono);
    const ImVec2 val_sz = ImGui::CalcTextSize(val_buf);
    if (mono) ImGui::PopFont();

    const float val_col_w = ImMax(52.0f, val_sz.x + 6.0f);
    const float actual_bar_w = ImMin(bar_w, ImMax(60.0f, avail * 0.48f));
    const float track_h = 7.0f;
    const float bar_x1 = bb.Max.x - val_col_w - 8.0f;
    const float bar_x0 = bar_x1 - actual_bar_w;
    const ImRect hit(ImVec2(bar_x0 - 4.0f, bb.Min.y), ImVec2(bar_x1 + 4.0f, bb.Max.y));

    bool hovered = false;
    bool held = false;
    ImGui::ButtonBehavior(hit, id, &hovered, &held, ImGuiButtonFlags_PressedOnClick);

    bool changed = false;
    if (held && actual_bar_w > 1.0f) {
        const float frac = ImSaturate((ImGui::GetIO().MousePos.x - bar_x0) / actual_bar_w);
        const float nv = v_min + frac * (v_max - v_min);
        if (nv != *v) {
            *v = nv;
            changed = true;
            ImGui::MarkItemEdited(id);
        }
    }

    const float frac = (v_max > v_min) ? ImSaturate((*v - v_min) / (v_max - v_min)) : 0.0f;
    const float shown = AnimTo(SubId(id, "fill"), frac, 22.0f);
    const float hl = Anim(SubId(id, "hov"), hovered || held, 16.0f);

    ImDrawList* dl = w->DrawList;
    const float line_h = ImGui::GetTextLineHeight();
    dl->AddText(ImVec2(bb.Min.x, bb.Min.y + (row_h - line_h) * 0.5f),
                ColU32(ImLerp(p.text_sec, p.text, hl)), label, end);

    const float ty = bb.Min.y + (row_h - track_h) * 0.5f;
    const float tr = track_h * 0.5f;
    dl->AddRectFilled(ImVec2(bar_x0, ty), ImVec2(bar_x1, ty + track_h), ColU32(p.inset), tr);
    dl->AddRect(ImVec2(bar_x0, ty), ImVec2(bar_x1, ty + track_h), ColU32(p.border), tr, 0, 1.0f);

    const float fill_x = bar_x0 + actual_bar_w * shown;
    if (shown > 0.005f) {
        dl->AddRectFilled(ImVec2(bar_x0, ty), ImVec2(ImMax(bar_x0 + track_h, fill_x), ty + track_h),
                          ColU32(ImLerp(p.accent, p.accent_hover, hl)), tr);
    }

    // Tactile matte knob
    const float knob_r = 5.5f + hl * 0.8f;
    dl->AddCircleFilled(ImVec2(fill_x, ty + tr), knob_r, ColU32(p.text), 18);
    dl->AddCircle(ImVec2(fill_x, ty + tr), knob_r, ColU32(p.base), 18, 1.5f);

    // Right-aligned tabular readout
    if (mono) ImGui::PushFont(mono);
    dl->AddText(ImVec2(bb.Max.x - val_sz.x, bb.Min.y + (row_h - val_sz.y) * 0.5f),
                ColU32(ImLerp(p.text_sec, p.accent, held ? 1.0f : hl * 0.7f)), val_buf);
    if (mono) ImGui::PopFont();

    return changed;
}

bool StudioSliderInt(const char* label, int* v, int v_min, int v_max,
                     const char* fmt, float bar_w) {
    float f = static_cast<float>(*v);
    const bool changed = StudioSlider(label, &f, static_cast<float>(v_min), static_cast<float>(v_max), fmt, bar_w);
    if (changed) {
        *v = static_cast<int>(std::lround(f));
    }
    return changed;
}

bool SegmentedTabs(const char* id, const char* const* labels, int count, int* current) {
    if (!labels || count <= 0 || !current) return false;
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (!w || w->SkipItems) return false;

    const Palette& p = Theme();
    ImGui::PushID(id);
    const ImGuiID base_id = ImGui::GetID("##seg");

    ImFont* mf = Fonts().medium;
    if (mf) ImGui::PushFont(mf);

    const float pad_x = 14.0f;
    const float h = 30.0f;
    const float inner_pad = 3.0f;
    float widths[16];
    float total_w = inner_pad * 2.0f;
    const int n = ImMin(count, 16);
    for (int i = 0; i < n; ++i) {
        widths[i] = ImGui::CalcTextSize(labels[i]).x + pad_x * 2.0f;
        total_w += widths[i];
    }

    const ImVec2 pos = w->DC.CursorPos;
    const ImRect bb(pos, pos + ImVec2(total_w, h));
    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, base_id)) {
        if (mf) ImGui::PopFont();
        ImGui::PopID();
        return false;
    }

    ImDrawList* dl = w->DrawList;
    dl->AddRectFilled(bb.Min, bb.Max, ColU32(p.inset), Radius::Button + 2.0f);
    dl->AddRect(bb.Min, bb.Max, ColU32(p.border), Radius::Button + 2.0f, 0, 1.0f);

    float sel_rel_x = inner_pad;
    float sel_w = widths[0];
    float acc_x = inner_pad;
    for (int i = 0; i < n; ++i) {
        if (i == *current) {
            sel_rel_x = acc_x;
            sel_w = widths[i];
        }
        acc_x += widths[i];
    }

    const float anim_x = AnimTo(SubId(base_id, "px"), sel_rel_x, 14.0f);
    const float anim_w = AnimTo(SubId(base_id, "pw"), sel_w, 14.0f);
    dl->AddRectFilled(
        ImVec2(bb.Min.x + anim_x, bb.Min.y + inner_pad),
        ImVec2(bb.Min.x + anim_x + anim_w, bb.Max.y - inner_pad),
        ColU32(p.accent),
        Radius::Button);

    bool changed = false;
    float x = bb.Min.x + inner_pad;
    for (int i = 0; i < n; ++i) {
        ImGui::PushID(i);
        const ImRect btn_bb(ImVec2(x, bb.Min.y + inner_pad), ImVec2(x + widths[i], bb.Max.y - inner_pad));
        const ImGuiID item_id = w->GetID("##seg_item");
        bool hov = false, held = false;
        if (ImGui::ButtonBehavior(btn_bb, item_id, &hov, &held)) {
            if (*current != i) {
                *current = i;
                changed = true;
            }
        }
        const float ac = Anim(SubId(item_id, "ac"), *current == i, 15.0f);
        const float hv = Anim(SubId(item_id, "hv"), hov && (*current != i), 16.0f);
        if (hv > 0.01f) {
            dl->AddRectFilled(btn_bb.Min, btn_bb.Max, ColU32(p.elevated, hv * 0.7f), Radius::Button);
        }
        const ImVec2 ts = ImGui::CalcTextSize(labels[i]);
        const ImVec4 tc = ImLerp(ImLerp(p.text_sec, p.text, hv), p.on_accent, ac);
        dl->AddText(ImVec2(std::floor(btn_bb.Min.x + (widths[i] - ts.x) * 0.5f),
                           std::floor(btn_bb.Min.y + (btn_bb.GetHeight() - ts.y) * 0.5f)),
                    ColU32(tc), labels[i]);
        ImGui::PopID();
        x += widths[i];
    }

    if (mf) ImGui::PopFont();
    ImGui::PopID();
    return changed;
}

bool CompactTopTabs(const char* id, const TopTabDef* tabs, int count, int* current) {
    if (!tabs || count <= 0 || !current) return false;
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (!w || w->SkipItems) return false;

    const Palette& p = Theme();
    ImGui::PushID(id);
    const ImGuiID base_id = ImGui::GetID("##ctabs");

    ImFont* mf = Fonts().medium;
    if (mf) ImGui::PushFont(mf);

    const float h = 34.0f;
    const float pad_x = 13.0f;
    const float icon_gap = 7.0f;
    const float gap = 4.0f;
    const int n = ImMin(count, 10);

    float widths[10];
    float total_w = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float iw = (tabs[i].icon && tabs[i].icon[0]) ? (ImGui::CalcTextSize(tabs[i].icon).x + icon_gap) : 0.0f;
        const float lw = ImGui::CalcTextSize(tabs[i].label ? tabs[i].label : "").x;
        widths[i] = pad_x * 2.0f + iw + lw;
        total_w += widths[i] + (i > 0 ? gap : 0.0f);
    }

    const ImVec2 pos = w->DC.CursorPos;
    const ImRect bb(pos, pos + ImVec2(total_w, h));
    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, base_id)) {
        if (mf) ImGui::PopFont();
        ImGui::PopID();
        return false;
    }

    ImDrawList* dl = w->DrawList;
    float sel_rel_x = 0.0f;
    float sel_w = widths[0];
    float acc_x = 0.0f;
    for (int i = 0; i < n; ++i) {
        if (i == *current) {
            sel_rel_x = acc_x;
            sel_w = widths[i];
        }
        acc_x += widths[i] + gap;
    }

    const float anim_x = AnimTo(SubId(base_id, "tx"), sel_rel_x, 15.0f);
    const float anim_w = AnimTo(SubId(base_id, "tw"), sel_w, 15.0f);

    // Subtle elevated active tab fill + crisp brass bottom indicator bar
    dl->AddRectFilled(
        ImVec2(bb.Min.x + anim_x, bb.Min.y + 2.0f),
        ImVec2(bb.Min.x + anim_x + anim_w, bb.Max.y - 2.0f),
        ColU32(p.elevated, 0.95f),
        Radius::Button);
    dl->AddRectFilled(
        ImVec2(bb.Min.x + anim_x + 10.0f, bb.Max.y - 3.0f),
        ImVec2(bb.Min.x + anim_x + anim_w - 10.0f, bb.Max.y - 1.0f),
        ColU32(p.accent),
        1.0f);

    bool changed = false;
    float x = bb.Min.x;
    const float lh = ImGui::GetTextLineHeight();
    for (int i = 0; i < n; ++i) {
        ImGui::PushID(i);
        const ImRect tbb(ImVec2(x, bb.Min.y), ImVec2(x + widths[i], bb.Max.y));
        const ImGuiID item_id = w->GetID("##ctab_item");
        bool hov = false, held = false;
        if (ImGui::ButtonBehavior(tbb, item_id, &hov, &held)) {
            if (*current != i) {
                *current = i;
                changed = true;
            }
        }
        const float ac = Anim(SubId(item_id, "ac"), *current == i, 16.0f);
        const float hv = Anim(SubId(item_id, "hv"), hov && (*current != i), 18.0f);
        if (hv > 0.01f) {
            dl->AddRectFilled(tbb.Min + ImVec2(0, 2), tbb.Max - ImVec2(0, 2), ColU32(p.elevated, hv * 0.55f), Radius::Button);
        }

        const ImVec4 ic = ImLerp(ImLerp(p.text_sec, p.text, hv), p.accent, ac);
        const ImVec4 tc = ImLerp(p.text_sec, p.text, ImMax(ac, hv * 0.85f));
        float tx = tbb.Min.x + pad_x;
        const float ty = std::floor(tbb.Min.y + (h - lh) * 0.5f);
        if (tabs[i].icon && tabs[i].icon[0]) {
            dl->AddText(ImVec2(tx, ty), ColU32(ic), tabs[i].icon);
            tx += ImGui::CalcTextSize(tabs[i].icon).x + icon_gap;
        }
        dl->AddText(ImVec2(tx, ty), ColU32(tc), tabs[i].label ? tabs[i].label : "");
        ImGui::PopID();
        x += widths[i] + gap;
    }

    if (mf) ImGui::PopFont();
    ImGui::PopID();
    return changed;
}

bool FilterPill(const char* label, bool active, ImVec4 active_tone) {
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (!w || w->SkipItems) return false;

    const Palette& p = Theme();
    const ImVec4 tone = (active_tone.w > 0.01f) ? active_tone : p.accent;

    ImFont* mf = Fonts().meta;
    if (mf) ImGui::PushFont(mf);

    const ImGuiID id = w->GetID(label);
    const char* end = ImGui::FindRenderedTextEnd(label);
    const ImVec2 ts = ImGui::CalcTextSize(label, end);
    const float h = 24.0f;
    const float width = ts.x + 20.0f;
    const ImVec2 pos = w->DC.CursorPos;
    const ImRect bb(pos, pos + ImVec2(width, h));

    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, id)) {
        if (mf) ImGui::PopFont();
        return false;
    }

    bool hov = false, held = false;
    const bool pressed = ImGui::ButtonBehavior(bb, id, &hov, &held);

    const float t_ac = Anim(SubId(id, "ac"), active, 16.0f);
    const float t_hv = Anim(SubId(id, "hv"), hov, 18.0f);

    const ImVec4 bg = ImLerp(ImLerp(p.inset, p.elevated, t_hv), WithAlpha(tone, 0.20f), t_ac);
    const ImVec4 bd = ImLerp(ImLerp(p.border, p.border_strong, t_hv), tone, t_ac);
    const ImVec4 tc = ImLerp(ImLerp(p.text_sec, p.text, t_hv), tone, t_ac);

    ImDrawList* dl = w->DrawList;
    dl->AddRectFilled(bb.Min, bb.Max, ColU32(bg), h * 0.5f);
    dl->AddRect(bb.Min, bb.Max, ColU32(bd), h * 0.5f, 0, 1.0f);
    dl->AddText(ImVec2(std::floor(bb.Min.x + (width - ts.x) * 0.5f),
                       std::floor(bb.Min.y + (h - ts.y) * 0.5f)),
                ColU32(tc), label, end);

    if (mf) ImGui::PopFont();
    return pressed;
}

bool StudioButton(const char* label, ImVec2 size, bool primary, bool disabled) {
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (!w || w->SkipItems) return false;

    const Palette& p = Theme();
    ImFont* mf = Fonts().medium;
    if (mf) ImGui::PushFont(mf);

    const ImGuiID id = w->GetID(label);
    const char* end = ImGui::FindRenderedTextEnd(label);
    const ImVec2 ts = ImGui::CalcTextSize(label, end);

    const float bw = (size.x > 0.0f) ? size.x : (size.x < 0.0f ? ImGui::GetContentRegionAvail().x : (ts.x + 24.0f));
    const float bh = (size.y > 0.0f) ? size.y : 30.0f;
    const ImVec2 pos = w->DC.CursorPos;
    const ImRect bb(pos, pos + ImVec2(bw, bh));

    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, id)) {
        if (mf) ImGui::PopFont();
        return false;
    }

    bool hov = false, held = false;
    const bool pressed = !disabled && ImGui::ButtonBehavior(bb, id, &hov, &held);

    const float t_hv = Anim(SubId(id, "hv"), hov && !disabled, 18.0f);
    const float t_ac = Anim(SubId(id, "ac"), held && !disabled, 22.0f);

    ImVec4 bg, bd, tc;
    if (primary) {
        bg = ImLerp(ImLerp(p.accent, p.accent_hover, t_hv), p.accent_dim, t_ac);
        bd = bg;
        tc = p.on_accent;
    } else {
        bg = ImLerp(ImLerp(p.elevated, p.elevated_hi, t_hv), WithAlpha(p.accent, 0.20f), t_ac);
        bd = ImLerp(p.border, p.border_strong, t_hv);
        tc = ImLerp(p.text_sec, p.text, ImMax(t_hv, 0.65f));
    }
    if (disabled) {
        bg = WithAlpha(bg, 0.45f);
        bd = WithAlpha(bd, 0.45f);
        tc = p.text_dim;
    }

    ImDrawList* dl = w->DrawList;
    dl->AddRectFilled(bb.Min, bb.Max, ColU32(bg), Radius::Button);
    dl->AddRect(bb.Min, bb.Max, ColU32(bd), Radius::Button, 0, 1.0f);
    dl->AddText(ImVec2(std::floor(bb.Min.x + (bw - ts.x) * 0.5f),
                       std::floor(bb.Min.y + (bh - ts.y) * 0.5f)),
                ColU32(tc), label, end);

    if (mf) ImGui::PopFont();
    return pressed;
}

void StatusBadge(const char* text, ImVec4 tone, const char* icon) {
    if (!text) return;
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (!w || w->SkipItems) return;

    ImFont* mf = Fonts().meta;
    if (mf) ImGui::PushFont(mf);

    char buf[128];
    if (icon && icon[0]) {
        std::snprintf(buf, sizeof(buf), "%s  %s", icon, text);
    } else {
        std::snprintf(buf, sizeof(buf), "%s", text);
    }

    const ImVec2 ts = ImGui::CalcTextSize(buf);
    const float h = 21.0f;
    const float bw = ts.x + 14.0f;
    const ImVec2 pos = w->DC.CursorPos;
    const ImRect bb(pos, pos + ImVec2(bw, h));

    ImGui::ItemSize(bb);
    if (ImGui::ItemAdd(bb, 0)) {
        ImDrawList* dl = w->DrawList;
        dl->AddRectFilled(bb.Min, bb.Max, ColU32(tone, 0.14f), Radius::Badge);
        dl->AddRect(bb.Min, bb.Max, ColU32(tone, 0.42f), Radius::Badge, 0, 1.0f);
        dl->AddText(ImVec2(std::floor(bb.Min.x + 7.0f),
                           std::floor(bb.Min.y + (h - ts.y) * 0.5f)),
                    ColU32(tone), buf);
    }

    if (mf) ImGui::PopFont();
}

void HotkeyBadge(const char* keys) {
    if (!keys) return;
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (!w || w->SkipItems) return;

    const Palette& p = Theme();
    ImFont* mf = Fonts().meta;
    if (mf) ImGui::PushFont(mf);

    const ImVec2 ts = ImGui::CalcTextSize(keys);
    const float h = 21.0f;
    const float bw = ts.x + 14.0f;
    const ImVec2 pos = w->DC.CursorPos;
    const ImRect bb(pos, pos + ImVec2(bw, h));

    ImGui::ItemSize(bb);
    if (ImGui::ItemAdd(bb, 0)) {
        ImDrawList* dl = w->DrawList;
        dl->AddRectFilled(bb.Min, bb.Max, ColU32(p.inset), Radius::Inset);
        dl->AddRect(bb.Min, bb.Max, ColU32(p.border_strong), Radius::Inset, 0, 1.0f);
        dl->AddText(ImVec2(std::floor(bb.Min.x + 7.0f),
                           std::floor(bb.Min.y + (h - ts.y) * 0.5f)),
                    ColU32(p.text), keys);
    }

    if (mf) ImGui::PopFont();
}

bool SearchInput(const char* id, const char* hint, char* buf, size_t buf_size, float width) {
    const Palette& p = Theme();
    ImGui::PushID(id);

    const float w = (width > 0.0f) ? width : ImGui::GetContentRegionAvail().x;
    const bool has_text = (buf && buf[0] != '\0');
    const float clear_w = has_text ? 28.0f : 0.0f;

    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, Radius::Inset);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(30.0f, 7.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, p.inset);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, p.elevated);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, p.elevated);
    ImGui::PushStyleColor(ImGuiCol_Border, p.border);

    const ImVec2 start_pos = ImGui::GetCursorScreenPos();
    ImGui::SetNextItemWidth(ImMax(80.0f, w - clear_w));
    bool changed = ImGui::InputTextWithHint("##search", hint ? hint : "", buf, buf_size);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float fh = ImGui::GetItemRectSize().y;
    const ImVec2 icon_sz = ImGui::CalcTextSize(ICON_FA_MAGNIFYING_GLASS);
    dl->AddText(ImVec2(start_pos.x + 10.0f, start_pos.y + (fh - icon_sz.y) * 0.5f),
                ColU32(p.text_sec), ICON_FA_MAGNIFYING_GLASS);

    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);

    if (has_text) {
        ImGui::SameLine(0.0f, 4.0f);
        if (StudioButton(ICON_FA_XMARK "##clr", ImVec2(24.0f, fh), false)) {
            buf[0] = '\0';
            changed = true;
        }
    }

    ImGui::PopID();
    return changed;
}

void StatBar(const char* label, float value, float max_value, const char* value_text,
             ImVec4 fill_col, float label_w, float bar_h) {
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (!w || w->SkipItems) return;

    const Palette& p = Theme();
    const float avail = ImGui::GetContentRegionAvail().x;
    const float row_h = 22.0f;
    const ImVec2 pos = w->DC.CursorPos;
    const ImRect bb(pos, pos + ImVec2(avail, row_h));

    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, 0)) return;

    ImDrawList* dl = w->DrawList;
    const float lh = ImGui::GetTextLineHeight();
    dl->AddText(ImVec2(bb.Min.x, bb.Min.y + (row_h - lh) * 0.5f), ColU32(p.text_sec), label);

    ImFont* mono = Fonts().mono;
    if (mono) ImGui::PushFont(mono);
    const ImVec2 vsz = ImGui::CalcTextSize(value_text ? value_text : "");
    if (mono) ImGui::PopFont();

    const float val_w = ImMax(58.0f, vsz.x + 8.0f);
    const float bx0 = bb.Min.x + label_w;
    const float bx1 = ImMax(bx0 + 24.0f, bb.Max.x - val_w);
    const float by0 = bb.Min.y + (row_h - bar_h) * 0.5f;
    const float br  = bar_h * 0.5f;

    const float frac = (max_value > 0.0f) ? ImSaturate(value / max_value) : 0.0f;
    dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, by0 + bar_h), ColU32(p.inset), br);
    if (frac > 0.005f) {
        const float fw = ImMax(bar_h, (bx1 - bx0) * frac);
        dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + fw, by0 + bar_h), ColU32(fill_col), br);
    }

    if (mono) ImGui::PushFont(mono);
    dl->AddText(ImVec2(bb.Max.x - vsz.x, bb.Min.y + (row_h - vsz.y) * 0.5f),
                ColU32(p.text), value_text ? value_text : "");
    if (mono) ImGui::PopFont();
}

void KpiMetric(const char* eyebrow, const char* value, const char* subtext, ImVec4 value_col) {
    const Palette& p = Theme();
    SectionEyebrow(eyebrow);

    ImFont* kf = Fonts().kpi;
    if (kf) ImGui::PushFont(kf);
    ImGui::PushStyleColor(ImGuiCol_Text, (value_col.w > 0.01f) ? value_col : p.text);
    ImGui::TextUnformatted(value ? value : "-");
    ImGui::PopStyleColor();
    if (kf) ImGui::PopFont();

    if (subtext && subtext[0] != '\0') {
        ImFont* mf = Fonts().meta;
        if (mf) ImGui::PushFont(mf);
        ImGui::PushStyleColor(ImGuiCol_Text, p.text_sec);
        ImGui::TextUnformatted(subtext);
        ImGui::PopStyleColor();
        if (mf) ImGui::PopFont();
    }
}

void AttributionFooter(const char* text) {
    if (!text) return;
    const Palette& p = Theme();
    ImFont* mf = Fonts().meta;
    if (mf) ImGui::PushFont(mf);
    ImGui::PushStyleColor(ImGuiCol_Text, p.text_dim);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    if (mf) ImGui::PopFont();
}

std::string FormatMoney(int amount) {
    const bool neg = amount < 0;
    unsigned long long v = neg ? static_cast<unsigned long long>(-static_cast<long long>(amount))
                               : static_cast<unsigned long long>(amount);
    std::string raw = std::to_string(v);
    std::string out;
    out.reserve(raw.size() + raw.size() / 3 + 2);
    if (neg) out.push_back('-');
    out.push_back('$');
    const size_t n = raw.size();
    for (size_t i = 0; i < n; ++i) {
        if (i > 0 && ((n - i) % 3 == 0)) out.push_back(',');
        out.push_back(raw[i]);
    }
    return out;
}

std::string FormatMoneyPerSlot(double val) {
    if (val >= 1000.0) {
        return FormatMoney(static_cast<int>(std::lround(val))) + "/slot";
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "$%.0f/slot", val);
    return buf;
}

std::string FormatDuration(int total_seconds) {
    if (total_seconds < 0) total_seconds = 0;
    const int hrs  = total_seconds / 3600;
    const int mins = (total_seconds % 3600) / 60;
    const int secs = total_seconds % 60;
    char buf[32];
    if (hrs > 0) {
        std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", hrs, mins, secs);
    } else {
        std::snprintf(buf, sizeof(buf), "%02d:%02d", mins, secs);
    }
    return buf;
}

} // namespace rr::ui
