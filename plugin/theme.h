// how the menu looks: a panel at one side of the screen that the game shines through a bit.
// even positions and sizes are whole pixels at 1080p
#pragma once
#include "font_data.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <string.h>
#include <string>

static constexpr float PanelWidth = 496, PanelMargin = 20, PanelPadding = 18, Gap = 10;
static constexpr float Width = PanelWidth - 2 * PanelPadding; // of what is in it
static constexpr float BarHeight = 58, BarGap = 6, PanelRadius = 22; // the title is in a bar of its own, above the panel
static constexpr float ControlHeight = 36, TabsHeight = 34, CardGap = 6, CardPadding = 14, CardRadius = 12;
static constexpr float TitleText = 26, HeadText = 19, NormalText = 17, SmallText = 14;
static constexpr float SwitchWidth = 44, SwitchHeight = 24;

static constexpr ImU32 PanelColor = IM_COL32(15, 18, 27, 226); // see-through
static constexpr ImU32 EdgeColor = IM_COL32(255, 255, 255, 60);
static constexpr ImU32 CardColor = IM_COL32(255, 255, 255, 18);
static constexpr ImU32 ChosenColor = IM_COL32(58, 122, 246, 105);
static constexpr ImU32 HeldColor = IM_COL32(58, 122, 246, 150);
static constexpr ImU32 AccentColor = IM_COL32(96, 158, 255, 255);
static constexpr ImU32 MainColor = IM_COL32(46, 108, 230, 255);
static constexpr ImU32 FieldColor = IM_COL32(0, 0, 0, 90);
static constexpr ImU32 ErrorColor = IM_COL32(255, 138, 120, 255);
static constexpr ImU32 GoodColor = IM_COL32(98, 220, 140, 255);
static constexpr ImU32 BusyColor = IM_COL32(248, 200, 104, 255);
static constexpr ImU32 DimColor = IM_COL32(200, 208, 224, 205);
static constexpr ImU32 LineColor = IM_COL32(255, 255, 255, 30);

static inline float GetPixelSize() { return 1 / ImGui::GetIO().DisplayFramebufferScale.y; }

// imgui's own font looks like pixels. what ours don't have comes from the console's fonts, which are there when the menu opens
static ImFont* g_TextFont, * g_BoldFont;
static inline void AddFonts()
{
    if (g_TextFont != nullptr)
        return;
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    // only what they point to. the sources themselves move in memory with each font that is added
    struct SystemData { void* Data; int Size; };
    ImVector<SystemData> system;
    for (int i = 1; i < atlas->Fonts[0]->Sources.Size; i++) // the first one is imgui's
        if (const ImFontConfig* source = atlas->Fonts[0]->Sources[i]; system.empty() || system.back().Data != source->FontData)
            system.push_back({ source->FontData, source->FontDataSize });
    const auto add = [&](const unsigned char* data, int size)
    {
        ImFontConfig config;
        config.FontDataOwnedByAtlas = false;
        config.PixelSnapH = true;
        ImFont* font = atlas->AddFontFromMemoryTTF((void*)data, size, NormalText, &config);
        config.MergeMode = true;
        config.DstFont = font;
        for (const SystemData& source : system)
            atlas->AddFontFromMemoryTTF(source.Data, source.Size, 0, &config);
        return font;
    };
    g_TextFont = add(TextFont, sizeof(TextFont));
    g_BoldFont = add(BoldFont, sizeof(BoldFont));
}

static constexpr int ThemeVars = 14, ThemeColors = 26;
static inline void PushTheme()
{
    AddFonts();
    ImGui::PushFont(g_TextFont, NormalText);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(PanelPadding, PanelPadding));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12, (ControlHeight - NormalText) / 2));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Gap, 8));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(6, 4));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 22.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 16.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 3.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarPadding, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 3.0f);
    static constexpr struct { ImGuiCol Id; ImU32 Color; } colors[ThemeColors] =
    {
        { ImGuiCol_WindowBg, PanelColor }, { ImGuiCol_ChildBg, 0 }, { ImGuiCol_PopupBg, IM_COL32(22, 26, 38, 250) },
        { ImGuiCol_Border, EdgeColor }, { ImGuiCol_Text, IM_COL32_WHITE }, { ImGuiCol_TextDisabled, DimColor },
        { ImGuiCol_Separator, LineColor }, { ImGuiCol_NavCursor, AccentColor },
        { ImGuiCol_Button, IM_COL32(255, 255, 255, 30) }, { ImGuiCol_ButtonHovered, ChosenColor }, { ImGuiCol_ButtonActive, HeldColor },
        { ImGuiCol_FrameBg, FieldColor }, { ImGuiCol_FrameBgHovered, ChosenColor }, { ImGuiCol_FrameBgActive, FieldColor },
        { ImGuiCol_Header, MainColor }, { ImGuiCol_HeaderHovered, ChosenColor }, { ImGuiCol_HeaderActive, HeldColor },
        { ImGuiCol_ScrollbarBg, 0 }, { ImGuiCol_ScrollbarGrab, IM_COL32(255, 255, 255, 80) },
        { ImGuiCol_ScrollbarGrabHovered, IM_COL32(255, 255, 255, 120) }, { ImGuiCol_ScrollbarGrabActive, IM_COL32(255, 255, 255, 150) },
        { ImGuiCol_CheckMark, IM_COL32_WHITE }, { ImGuiCol_SliderGrab, AccentColor }, { ImGuiCol_SliderGrabActive, IM_COL32_WHITE },
        { ImGuiCol_PlotHistogram, MainColor }, { ImGuiCol_ModalWindowDimBg, IM_COL32(0, 0, 0, 90) },
    };
    for (const auto& color : colors)
        ImGui::PushStyleColor(color.Id, color.Color);
}

static inline void PopTheme()
{
    ImGui::PopStyleColor(ThemeColors);
    ImGui::PopStyleVar(ThemeVars);
    ImGui::PopFont();
}

// 0xRRGGBB, the bar is see-through too
static inline bool BeginPanel(const char* name, bool is_right, uint32_t bar_color)
{
    const ImVec2 screen = ImGui::GetIO().DisplaySize, pos(is_right ? screen.x - PanelMargin - PanelWidth : PanelMargin, PanelMargin);
    const ImVec2 end(pos.x + PanelWidth, screen.y - PanelMargin);
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(ImVec2(end.x - pos.x, end.y - pos.y));
    const bool is_shown = ImGui::Begin(name, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const auto draw = [&](float y0, float y1, ImU32 color)
    {
        list->AddRectFilled(ImVec2(pos.x, y0), ImVec2(end.x, y1), color, PanelRadius);
        list->AddRect(ImVec2(pos.x + 0.5f, y0 + 0.5f), ImVec2(end.x - 0.5f, y1 - 0.5f), EdgeColor, PanelRadius, 1);
    };
    draw(pos.y, pos.y + BarHeight, IM_COL32(bar_color >> 16, bar_color >> 8 & 255, bar_color & 255, 205));
    draw(pos.y + BarHeight + BarGap, end.y, PanelColor);
    return is_shown;
}

// ---- text and shapes

static inline ImVec2 GetTextSize(ImFont* font, float size, const char* text, float wrap = 0)
{
    ImGui::PushFont(font, size);
    const ImVec2 out = ImGui::CalcTextSize(text, nullptr, false, wrap > 0 ? wrap : -1);
    ImGui::PopFont();
    return out;
}

// ends with ... where there is no more space
static inline void DrawText(ImVec2 pos, float end, ImFont* font, float size, ImU32 color, const char* text)
{
    ImGui::PushFont(font, size);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), pos, ImVec2(end, pos.y + size + 6), end, text, text + strlen(text), nullptr);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

// the middle of capital letters is a bit above the one of their line
static inline void DrawCentered(ImVec2 center, ImFont* font, float size, ImU32 color, const char* text)
{
    const ImVec2 area = GetTextSize(font, size, text);
    ImGui::GetWindowDrawList()->AddText(font, size, ImVec2(ImFloor(center.x - area.x / 2), ImFloor(center.y - area.y / 2)), color, text);
}

static inline void DrawSwitch(ImVec2 pos, bool is_on)
{
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float radius = SwitchHeight / 2;
    const ImVec2 end(pos.x + SwitchWidth, pos.y + SwitchHeight);
    list->AddRectFilled(pos, end, is_on ? AccentColor : IM_COL32(255, 255, 255, 46), radius);
    list->AddCircleFilled(ImVec2(is_on ? end.x - radius : pos.x + radius, pos.y + radius), radius - 3, is_on ? IM_COL32_WHITE : IM_COL32(222, 226, 236, 255), 32);
}

// a button of the controller: round with one letter, and longer with more. returns its width
static inline float DrawKey(ImVec2 pos, float height, const char* text)
{
    const bool is_round = text[1] == 0;
    const float width = is_round ? height : ImFloor(GetTextSize(g_BoldFont, 13, text).x) + 14;
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), IM_COL32(236, 240, 248, 235), height / 2);
    const ImVec2 center(pos.x + width / 2, pos.y + height / 2);
    static constexpr ImU32 color = IM_COL32(22, 26, 38, 255);
    if (*text == '+')
    {
        list->AddRectFilled(ImVec2(center.x - 5, center.y - 1), ImVec2(center.x + 5, center.y + 1), color);
        list->AddRectFilled(ImVec2(center.x - 1, center.y - 5), ImVec2(center.x + 1, center.y + 5), color);
    }
    else
        DrawCentered(center, g_BoldFont, 13, color, text);
    return width;
}

// ---- lists

// call it after an item, then the list can be dragged by it. imgui itself only has the scrollbar
static inline void DragList()
{
    if (!ImGui::IsItemActive() || !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        return;
    ImGuiWindow* list = ImGui::GetCurrentWindow();
    ImGui::SetScrollY(list, ImClamp(list->Scroll.y - ImGui::GetIO().MouseDelta.y, 0.0f, list->ScrollMax.y));
}

// the finger that let go of an item just now dragged the list, and didn't tap
static inline bool WasDragged()
{
    const ImGuiIO& io = ImGui::GetIO();
    return ImGui::IsMouseReleased(ImGuiMouseButton_Left) && io.MouseDragMaxDistanceSqr[0] >= io.MouseDragThreshold * io.MouseDragThreshold;
}

// there is always space for the scrollbar, so that nothing moves when the list gets longer
static constexpr float ListWidth = Width - 12;
static inline void BeginList(const char* name, float height)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild(name, ImVec2(Width, height), ImGuiChildFlags_NavFlattened);
    ImGui::PopStyleVar();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Gap, CardGap));
}

static inline void EndList()
{
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

enum CardKind { Card_Switch, Card_Action };

// the card that has the highlight, for each page. another page gets it where it was, or at its first card
static constexpr int MaxTabs = 32, Page_Options = MaxTabs; // the others are tabs
static ImGuiID g_LastCards[MaxTabs + 1];
static int     g_CardPage;
static bool    g_WantsFocus, g_ShowsHighlight = true;
static inline void ShowPage(int page)
{
    g_CardPage = page;
    g_WantsFocus = true;
}
// after the cards of a page. the one that had the highlight can be gone
static inline void EndPage()
{
    if (g_WantsFocus)
        g_LastCards[g_CardPage] = 0;
}

static inline float GetNoteHeight(const char* note, float width) { return *note != 0 ? ImFloor(GetTextSize(g_TextFont, SmallText, note, width).y) + 3 : 0; }

// a name, a text below it if there is one, and a switch. more is the height of what the caller draws at its end.
// true if it was pressed
static inline bool Card(const char* id, const char* name, const char* note, ImU32 note_color, CardKind kind, bool is_on, float indent = 0, float more = 0)
{
    const ImVec2 cursor = ImGui::GetCursorScreenPos(), pos(cursor.x + indent, cursor.y);
    const float width = ListWidth - indent, text_width = width - 2 * CardPadding - (kind == Card_Switch ? SwitchWidth : 16) - Gap;
    const float note_height = GetNoteHeight(note, text_width), top = 26 + note_height + 20;
    const ImRect button(pos, ImVec2(pos.x + width, pos.y + top)), box(pos, ImVec2(pos.x + width, pos.y + top + more));
    const ImGuiID item = ImGui::GetID(id);
    ImGui::SetCursorScreenPos(pos);
    ImGui::ItemSize(button.GetSize(), 0);
    ImGui::SetCursorScreenPos(ImVec2(cursor.x, box.Min.y + top));
    const bool is_shown = ImGui::ItemAdd(button, item);
    if (g_WantsFocus && (g_LastCards[g_CardPage] == 0 || g_LastCards[g_CardPage] == item))
    {
        g_WantsFocus = false;
        ImGui::SetFocusID(item, ImGui::GetCurrentWindow());
        ImGui::SetNavCursorVisible(g_ShowsHighlight); // imgui hides it when the last thing was a tap
        g_ShowsHighlight = true;
        ImGui::ScrollToItem();
    }
    if (ImGui::GetCurrentContext()->NavId == item)
        g_LastCards[g_CardPage] = item;
    // with the values in it, imgui only scrolls to the button
    if (ImGui::GetCurrentContext()->NavJustMovedToId == item && more > 0)
        ImGui::ScrollToRect(ImGui::GetCurrentWindow(), box, ImGuiScrollFlags_KeepVisibleEdgeY);
    if (!is_shown && !ImGui::IsRectVisible(box.Min, box.Max))
        return false;
    bool hovered = false, held = false;
    const bool pressed = is_shown && ImGui::ButtonBehavior(button, item, &hovered, &held);
    if (is_shown)
        DragList();
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    const bool is_chosen = g.NavId == item && g.NavCursorVisible;
    const bool is_held = held && !ImGui::IsMouseDragging(ImGuiMouseButton_Left);
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(box.Min, box.Max, is_held ? HeldColor : is_chosen ? ChosenColor : CardColor, CardRadius);
    if (is_chosen)
        list->AddRect(ImVec2(box.Min.x + 1, box.Min.y + 1), ImVec2(box.Max.x - 1, box.Max.y - 1), AccentColor, CardRadius - 1, 2);
    const float end = pos.x + width - CardPadding, middle = pos.y + top / 2;
    DrawText(ImVec2(pos.x + CardPadding, pos.y + 12), pos.x + CardPadding + text_width, g_TextFont, NormalText, IM_COL32_WHITE, name);
    if (*note != 0)
        list->AddText(g_TextFont, SmallText, ImVec2(pos.x + CardPadding, pos.y + 34), note_color, note, nullptr, text_width);
    if (kind == Card_Switch)
        DrawSwitch(ImVec2(end - SwitchWidth, ImFloor(middle - SwitchHeight / 2)), is_on);
    else
    {
        const ImVec2 points[] = { ImVec2(end - 8, middle - 6), ImVec2(end - 2, middle), ImVec2(end - 8, middle + 6) };
        list->AddPolyline(points, 3, DimColor, 2);
    }
    return pressed && !WasDragged();
}

// for what one most likely wants to do
static inline bool MainButton(const char* label, ImVec2 size)
{
    ImGui::PushStyleColor(ImGuiCol_Button, MainColor);
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor();
    return pressed;
}

static inline void SmallHint(const char* text, ImU32 color = DimColor)
{
    ImGui::PushFont(g_TextFont, SmallText);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}
