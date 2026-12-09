//
//  ofxOceanodeModulationGui.h
//  ofxOceanode
//
//  How a modulated control shows its modulation: drawn over the slider itself,
//  a pale band for the range the modulation can reach and a bright line where
//  the value is now. The slider keeps showing the user's own value underneath
//  (docs/modulation-matrix.md, "In-place display").
//
//  drawSliderOverlay and drawSliderOverlay01 take plain numbers, so any editor
//  with its own modulation (the SuperCollider Boxes) draws the same display.
//

#ifndef ofxOceanodeModulationGui_h
#define ofxOceanodeModulationGui_h

#include "imgui.h"
#include "ofxOceanodeModulation.h"
#include <algorithm>
#include <cstdio>

namespace ofxOceanodeModulationGui {

// The same in slider travel, 0 at the slider's left end and 1 at its right:
// for sliders that are not linear (logarithmic, custom drawn). inset: how far
// inside the frame the travel starts and ends; negative: ImGui's own slider.
inline void drawSliderOverlay01(ImDrawList* drawList, const ImVec2& min, const ImVec2& max,
                                float rangeFrom, float rangeTo, const float* positions, int count,
                                float inset = -1.0f){
    if(drawList == nullptr || max.x - min.x < 4.0f) return;
    // ImGui's slider grab travels inside the frame by half its own width.
    if(inset < 0.0f) inset = 2.0f + ImGui::GetStyle().GrabMinSize * 0.5f;
    float x0 = min.x + inset, x1 = max.x - inset;
    if(x1 <= x0){ x0 = min.x; x1 = max.x; }
    const auto toX = [&](float t){ return x0 + (x1 - x0) * std::min(std::max(t, 0.0f), 1.0f); };
    float a = toX(rangeFrom), b = toX(rangeTo);
    if(b < a) std::swap(a, b);
    if(b - a >= 1.0f)
        drawList->AddRectFilled(ImVec2(a, min.y), ImVec2(b, max.y), ImGui::GetColorU32(ImGuiCol_Text, 0.18f));
    const int lines = std::min(count, 32);
    const ImU32 lineColor = ImGui::GetColorU32(ImGuiCol_Text, lines > 1 ? 0.55f : 0.9f);
    for(int i = 0; i < lines; ++i){
        const float x = toX(positions[i]);
        drawList->AddLine(ImVec2(x, min.y), ImVec2(x, max.y), lineColor, lines > 1 ? 1.0f : 2.0f);
    }
}

// min/max: the slider's frame on screen. low/high: the values at its ends.
// rangeFrom/rangeTo: the lowest and highest value the modulation can reach.
// positions: the modulated value now, one per voice (count of them).
inline void drawSliderOverlay(ImDrawList* drawList, const ImVec2& min, const ImVec2& max,
                              float low, float high, float rangeFrom, float rangeTo,
                              const float* positions, int count){
    if(!(high > low)) return;
    const auto to01 = [&](float value){ return (value - low) / (high - low); };
    float travel[32];
    const int lines = std::min(count, 32);
    for(int i = 0; i < lines; ++i) travel[i] = to01(positions[i]);
    drawSliderOverlay01(drawList, min, max, to01(rangeFrom), to01(rangeTo), travel, lines);
}

// A vector drawn as bars (one column per value, bottom to top): one pale
// ribbon from each value's lowest to its highest reach and a bright line
// tracing the modulated values. Everything in plot travel, 0 at the bottom of
// the plot and 1 at its top. padding: how far inside the frame the bars are.
inline void drawPlotOverlay01(ImDrawList* drawList, const ImVec2& min, const ImVec2& max,
                              const float* ribbonLow, const float* ribbonHigh, const float* line, int count,
                              const ImVec2& padding){
    if(drawList == nullptr || count <= 0) return;
    float x0 = min.x + padding.x, x1 = max.x - padding.x, y0 = min.y + padding.y, y1 = max.y - padding.y;
    if(x1 - x0 < 2.0f || y1 - y0 < 2.0f){ x0 = min.x; x1 = max.x; y0 = min.y; y1 = max.y; }
    const auto toY = [&](float t){ return y1 - (y1 - y0) * std::min(std::max(t, 0.0f), 1.0f); };
    // Never more columns than there is room for: a long vector is sampled.
    const int columns = std::max(1, std::min(count, std::min(256, int(x1 - x0))));
    const float width = (x1 - x0) / float(columns);
    const ImU32 ribbon = ImGui::GetColorU32(ImGuiCol_Text, 0.18f);
    ImVec2 points[512];
    for(int c = 0; c < columns; ++c){
        const int i = int((long long)c * count / columns);
        const float left = x0 + width * float(c), right = left + width;
        const float top = toY(ribbonHigh[i]), bottom = toY(ribbonLow[i]);
        if(bottom - top >= 1.0f) drawList->AddRectFilled(ImVec2(left, top), ImVec2(right, bottom), ribbon);
        const float y = toY(line[i]);
        points[c * 2] = ImVec2(left, y);
        points[c * 2 + 1] = ImVec2(right, y);
    }
    drawList->AddPolyline(points, columns * 2, ImGui::GetColorU32(ImGuiCol_Text, 0.9f), 0, 1.5f);
}

// The same for an ImGui plot, in values. min/max: the plot's frame; low/high:
// the values at its bottom and top. base: the user's values (the bars).
inline void drawPlotOverlay(ImDrawList* drawList, const ImVec2& min, const ImVec2& max,
                            float low, float high, const float* base, int count,
                            float reachLow, float reachHigh, const float* values, int valueCount){
    if(count <= 0 || valueCount <= 0 || !(high > low)) return;
    std::vector<float> ribbonLow(count), ribbonHigh(count), line(count);
    for(int i = 0; i < count; ++i){
        ribbonLow[i] = (base[i] + reachLow - low) / (high - low);
        ribbonHigh[i] = (base[i] + reachHigh - low) / (high - low);
        line[i] = (values[std::min(i, valueCount - 1)] - low) / (high - low);
    }
    // ImGui plots draw inside the frame padding.
    drawPlotOverlay01(drawList, min, max, ribbonLow.data(), ribbonHigh.data(), line.data(), count, ImGui::GetStyle().FramePadding);
}

// The overlay of a core modulation target over the widget just drawn.
inline void drawTargetOverlay(const ofxOceanodeModulationTarget& target, const ImVec2& min, const ImVec2& max){
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    float low = 0.0f, high = 0.0f;
    if(!target.getBounds(low, high)){
        // No range to place it in: a mark at the right edge says it is modulated.
        drawList->AddRectFilled(ImVec2(max.x - 3.0f, min.y), ImVec2(max.x, max.y), ImGui::GetColorU32(ImGuiCol_Text, 0.55f));
        return;
    }
    const auto& base = target.getBase();
    if(base.empty()) return;
    // Several values of its own: the node draws them as a bar plot.
    if(base.size() > 1){
        const std::vector<float> now = target.getValue();
        drawPlotOverlay(drawList, min, max, low, high, base.data(), int(base.size()),
                        target.getReachLow(), target.getReachHigh(), now.data(), int(now.size()));
        return;
    }
    float baseLow = base[0], baseHigh = base[0];
    for(float b : base){ baseLow = std::min(baseLow, b); baseHigh = std::max(baseHigh, b); }
    const std::vector<float> value = target.getValue();
    drawSliderOverlay(drawList, min, max, low, high,
                      std::max(low, baseLow + target.getReachLow()), std::min(high, baseHigh + target.getReachHigh()),
                      value.data(), int(value.size()));
}

// Hover text: the base, the value now and what moves it.
inline void drawTargetTooltip(const ofxOceanodeModulationTarget& target){
    const auto& base = target.getBase();
    const std::vector<float> value = target.getValue();
    if(base.empty() || value.empty()) return;
    ImGui::BeginTooltip();
    if(base.size() == 1 && value.size() == 1) ImGui::Text("Base %.4f   now %.4f", base[0], value[0]);
    else ImGui::Text("Base %.4f   now %.4f .. (%d values)", base[0], value[0], int(value.size()));
    ImGui::Text("Range %+.4f .. %+.4f", target.getReachLow(), target.getReachHigh());
    for(const auto& contribution : target.getContributions())
        if(!contribution.label.empty()) ImGui::TextUnformatted(contribution.label.c_str());
    ImGui::EndTooltip();
}

} // namespace ofxOceanodeModulationGui

#endif /* ofxOceanodeModulationGui_h */
