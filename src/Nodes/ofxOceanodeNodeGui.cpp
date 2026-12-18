//
//  ofxOceanodeNodeGui.cpp
//  example-basic
//
//  Created by Eduard Frigola Bagué on 22/02/2018.
//

#include "ofxOceanodeNodeGui.h"
#include "ofxOceanodeNode.h"
#include "ofxOceanodeNodeModel.h"
#include "ofxOceanodeContainer.h"
#include "imgui.h"
#include "ofxOceanodeParameter.h"
#include "ofxOceanodeShared.h"
#include "ofxOceanodeScope.h"
#include "ofxOceanodeTime.h"
#include "ofxOceanodeNodeMacro.h"
#include "ofxOceanodeColors.h"
#include "ofxOceanodeModulation.h"
#include "ofxOceanodeModulationGui.h"
#include <algorithm>
#include <cmath>
#include <type_traits>

namespace { // vector pin plots
// ImGui draws one histogram bar per pixel column, so a node with several
// large vector pins spends most of its GUI time on bars. While the node is
// not selected, a vector longer than this is drawn with this many bars; the
// selected node keeps the full plot.
constexpr int kReducedPlotBins = 64;

// Each bar takes the value of largest magnitude in its bucket, so the tallest
// bar of the full plot survives the reduction. The vector's own range comes
// out of the same pass, for pins without bounds.
template<typename T>
void reduceVectorPlot(const std::vector<T>& values, float (&bins)[kReducedPlotBins], float& minimum, float& maximum){
    const size_t count = values.size();
    minimum = maximum = float(values[0]);
    for(int bin = 0; bin < kReducedPlotBins; ++bin){
        const size_t begin = count * bin / kReducedPlotBins;
        const size_t end = count * (bin + 1) / kReducedPlotBins;
        float pick = float(values[begin]);
        for(size_t i = begin; i < end; ++i){
            const float value = float(values[i]);
            if(std::abs(value) > std::abs(pick)) pick = value;
            minimum = std::min(minimum, value);
            maximum = std::max(maximum, value);
        }
        bins[bin] = pick;
    }
}

// A multi-value vector pin. With fullDetail ImGui gets every value and
// samples one per pixel column; otherwise a large vector is reduced first.
template<typename T>
void plotVectorPin(const char* id, const std::vector<T>& values, bool unboundedRange,
                   T rangeMin, T rangeMax, bool fullDetail){
    if(!fullDetail && values.size() > size_t(kReducedPlotBins)){
        float bins[kReducedPlotBins], minimum, maximum;
        reduceVectorPlot(values, bins, minimum, maximum);
        ImGui::PlotHistogram(id, bins, kReducedPlotBins, 0, NULL,
                             unboundedRange ? minimum : float(rangeMin),
                             unboundedRange ? maximum : float(rangeMax));
        // Drawing uses reduced bins, but inspection uses the original vector.
        // Match PlotHistogram's padded plot area, index mapping and formatting.
        if(ImGui::IsItemHovered()){
            const ImVec2 padding = ImGui::GetStyle().FramePadding;
            const ImVec2 frameMin = ImGui::GetItemRectMin();
            const ImVec2 frameMax = ImGui::GetItemRectMax();
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const float left = frameMin.x + padding.x, right = frameMax.x - padding.x;
            if(mouse.x >= left && mouse.x < right &&
               mouse.y >= frameMin.y + padding.y && mouse.y < frameMax.y - padding.y){
                const float t = std::clamp((mouse.x - left) / (right - left), 0.0f, 0.9999f);
                const int index = int(t * int(values.size()));
                ImGui::SetTooltip("%d: %8.4g", index, float(values[index]));
            }
        }
        return;
    }
    std::vector<float> converted;
    const float* data;
    if constexpr(std::is_same<T, float>::value){
        data = values.data();
    }else{
        converted.assign(values.begin(), values.end());
        data = converted.data();
    }
    float minimum = float(rangeMin), maximum = float(rangeMax);
    if(unboundedRange){
        minimum = float(*std::min_element(values.begin(), values.end()));
        maximum = float(*std::max_element(values.begin(), values.end()));
    }
    ImGui::PlotHistogram(id, data, int(values.size()), 0, NULL, minimum, maximum);
}
}

ofxOceanodeNodeGui::ofxOceanodeNodeGui(ofxOceanodeContainer& _container, ofxOceanodeNode& _node) : container(_container), node(_node){
    guiRect = ofRectangle(10, 10, 0, 0);
    guiToBeDestroyed = false;
    lastExpandedState = true;
    isGuiCreated = false;
    visible = true;
    
    expanded = true;
#ifdef OFXOCEANODE_USE_MIDI
    isListeningMidi = false;
#endif
}

ofxOceanodeNodeGui::~ofxOceanodeNodeGui(){
    if(selected){
        auto& guis = selectedGuis();
        guis.erase(std::remove(guis.begin(), guis.end(), this), guis.end());
    }
}

bool ofxOceanodeNodeGui::userInputPossibleThisFrame(){
    static int frame = -1;
    static bool possible = true;
    if(frame == ImGui::GetFrameCount()) return possible;
    frame = ImGui::GetFrameCount();
    const ImGuiIO& io = ImGui::GetIO();
    possible = ImGui::IsAnyItemActive() || ImGui::IsAnyMouseDown() || io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f ||
               io.WantTextInput || io.InputQueueCharacters.Size > 0;
    for(int button = 0; !possible && button < ImGuiMouseButton_COUNT; button++) possible = ImGui::IsMouseReleased(button);
    for(int key = ImGuiKey_NamedKey_BEGIN; !possible && key < ImGuiKey_NamedKey_END; key++) possible = ImGui::IsKeyDown(static_cast<ImGuiKey>(key));
    return possible;
}

ofColor ofxOceanodeNodeGui::getColor(){
    // Inspector edits and preset loads change the model color after GUI creation.
    return node.getColor();
}

bool ofxOceanodeNodeGui::constructGui(float nodeWidthText, float nodeWidthWidget, float zoomLevel){
    oceanodeProfiling::Scope timing(node.getNodeModel().getProfilingRecord(), oceanodeProfiling::Phase::Gui);
    headerControlHovered = false;
    string moduleName = getParameters().getName();
    const bool renderGui = (zoomLevel > ofxOceanodeShared::MIN_DETAIL_ZOOM) ||
        (node.getNodeModel().getFlags() & ofxOceanodeNodeModelFlags_KeepGuiVisibleAtLowZoom);
	
	bool isTransparent = (node.getNodeModel().getFlags() & ofxOceanodeNodeModelFlags_TransparentNode);

    ImGui::BeginGroup(); // Lock horizontal position
    
    bool deleteModule = false;
    if(inputPositions.size() != getParameters().size()){
        inputPositions.resize(getParameters().size());
        outputPositions.resize(getParameters().size());
    }
    if(foldedRows.size() != getParameters().size()) foldedRows.assign(getParameters().size(), 0);
    auto isHeaderToggle = [&](ofxOceanodeAbstractParameter& parameter){
        return !isTransparent && (parameter.getFlags() & ofxOceanodeParameterFlags_HeaderToggle) &&
               parameter.valueType() == typeid(bool).name();
    };
    
	if (!isTransparent) {
        const float headerStartX = ImGui::GetCursorScreenPos().x;
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, OceanodeColors::TransparentButton);
		
		if(ImGui::ArrowButton("expand", expanded ? ImGuiDir_Down : ImGuiDir_Right)){
			expanded = !expanded;
		}
        headerControlHovered |= ImGui::IsItemHovered() || ImGui::IsItemActive();
		ImGui::PopStyleColor();
		
		ImGui::SameLine();
        for(int i = 0; i < getParameters().size(); ++i){
            auto& parameter = static_cast<ofxOceanodeAbstractParameter&>(getParameters().get(i));
            if(!isHeaderToggle(parameter)) continue;
            if(!node.isParameterShownInGui(parameter)){
                const float pinY = ImGui::GetItemRectMin().y + ImGui::GetItemRectSize().y * 0.5f;
                inputPositions[i] = outputPositions[i] = glm::vec2(0, pinY);
                continue;
            }
            ImGui::PushID(i);
            ofJson before;
            const bool trackEdit = !parameter.hasInConnection() && userInputPossibleThisFrame() &&
                !(parameter.getFlags() & (ofxOceanodeParameterFlags_DisableSavePreset | ofxOceanodeParameterFlags_ReadOnly));
            if(trackEdit) node.saveParameterToJson(before, parameter);
            auto value = parameter.cast<bool>().getParameter();
            bool checked = value.get();
            if(parameter.getFlags() & ofxOceanodeParameterFlags_ReadOnly) ImGui::BeginDisabled();
            if(ImGui::Checkbox("##headerToggle", &checked)) value = checked;
            const float pinY = ImGui::GetItemRectMin().y + ImGui::GetItemRectSize().y * 0.5f;
            inputPositions[i] = outputPositions[i] = glm::vec2(0, pinY);
            headerControlHovered |= ImGui::IsItemHovered() || ImGui::IsItemActive();
            if(ImGui::IsItemClicked(1)) ImGui::OpenPopup("Param Popup");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s: %s", parameter.getName().c_str(), checked ? "On" : "Off");
            renderParameterPopup(parameter);
            if(parameter.getFlags() & ofxOceanodeParameterFlags_ReadOnly) ImGui::EndDisabled();
            if(trackEdit){
                ofJson after;
                node.saveParameterToJson(after, parameter);
                container.recordUserEditedValues(node, before, after);
            }
            ImGui::PopID();
            ImGui::SameLine();
        }

		const float defaultContentWidth = nodeWidthText + nodeWidthWidget;
		// Don't draw node name text at 45% zoom or below
		if(zoomLevel > ofxOceanodeShared::MIN_DETAIL_ZOOM){
			ImFont* boldFont = ofxOceanodeShared::getCurrentBoldFont();
			if(boldFont) ImGui::PushFont(boldFont);
            const ImVec2 titlePosition = ImGui::GetCursorScreenPos();
            const float titleWidth = std::max(0.0f, headerStartX + defaultContentWidth -
                ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x - titlePosition.x);
            const ImVec2 titleSize = ImGui::CalcTextSize(moduleName.c_str());
            const ImVec4 titleClip(titlePosition.x, titlePosition.y,
                titlePosition.x + titleWidth, titlePosition.y + titleSize.y);
            ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), titlePosition,
                ImGui::GetColorU32(ImGuiCol_Text), moduleName.c_str(), nullptr, 0.0f, &titleClip);
            ImGui::Dummy(ImVec2(std::min(titleSize.x, titleWidth), titleSize.y));
            if(titleSize.x > titleWidth && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", moduleName.c_str());
			if(boldFont) ImGui::PopFont();
			const string titleSuffix = node.getNodeModel().getNodeTitleSuffix();
			if(!titleSuffix.empty()){
				const float textY = ImGui::GetItemRectMin().y;
				ImGui::SameLine();
				ImVec2 position = ImGui::GetCursorScreenPos();
				position.y = textY;
					const float availableWidth = headerStartX + defaultContentWidth - ImGui::GetFrameHeight() -
						ImGui::GetStyle().ItemSpacing.x - position.x;
				if(availableWidth > 0.0f){
					const ImVec2 textSize = ImGui::CalcTextSize(titleSuffix.c_str(), nullptr, false);
					const ImVec4 clip(position.x, position.y, position.x + availableWidth,
						position.y + textSize.y);
					ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
						position, ImGui::GetColorU32(ImGuiCol_Text), titleSuffix.c_str(), nullptr, 0.0f, &clip);
					ImGui::Dummy(ImVec2(std::min(textSize.x, availableWidth), textSize.y));
					if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", node.getNodeModel().getNodeTitleTooltip().c_str());
				}
			}
		}
		
		// Keep the header width derived from the current frame's nominal layout instead
		// of the previous cached guiRect width. A stale oversized guiRect can otherwise
		// feed back into the header and make nodes animate back from a huge width after
		// dock/preset layout changes.
		ImGui::SameLine(defaultContentWidth - ImGui::GetFrameHeight(), 0.0f);
		ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_Text));
		ImGui::PushStyleColor(ImGuiCol_Button, OceanodeColors::TransparentButton);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, OceanodeColors::TransparentButton);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, OceanodeColors::TransparentButton);
		
		if (ImGui::Button("x"))
		{
			ImGui::OpenPopup("Delete?");
		}
        headerControlHovered |= ImGui::IsItemHovered() || ImGui::IsItemActive();
		ImGui::PopStyleColor(4);
		
		ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		if (ImGui::BeginPopupModal("Delete?", NULL, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::Text("%s", (moduleName + "\n").c_str());
			ImGui::Separator();
			
			if (ImGui::Button("OK", ImVec2(120,0)) || ImGui::IsKeyDown((ImGuiKey_Enter))) {
				ImGui::CloseCurrentPopup();
				deleteModule = true;
			}
			ImGui::SetItemDefaultFocus();
			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(120,0))) { ImGui::CloseCurrentPopup(); }
			ImGui::EndPopup();
		}
	}
    
    
    if(expanded){
        
        ImGui::Spacing();
        
        auto startPos = ImGui::GetCursorScreenPos();
        float cursorYBefore = ImGui::GetCursorPosY();
        
        if(renderGui){

        // A labelled separator starts a group running to the next separator.
        // Its rows are skipped while the group is folded, and their pins sit
        // on the separator row so their cables stay visible.
        bool groupFolded = false;
        float groupHeaderY = 0.0f;
        for(int i=0 ; i<getParameters().size(); i++){
            ofxOceanodeAbstractParameter &absParam = static_cast<ofxOceanodeAbstractParameter&>(getParameters().get(i));
            foldedRows[i] = 0;
            if(isHeaderToggle(absParam)) continue;
            if(absParam.valueType() == typeid(std::function<void()>).name() && absParam.getName().rfind("SEPARATOR:|", 0) == 0){
                groupFolded = false; // Set again when the separator row is drawn.
            }else if(groupFolded){
                foldedRows[i] = 1;
                inputPositions[i] = outputPositions[i] = glm::vec2(0, groupHeaderY);
                continue;
            }
            if(!node.isParameterShownInGui(absParam)){
                // Hidden in the Inspector: no row, and no pin (it has no cables).
                inputPositions[i] = outputPositions[i] = glm::vec2(0, ImGui::GetCursorScreenPos().y);
                continue;
            }
            // A modulated parameter shows and edits its base value in this row;
            // the modulation is drawn over the widget.
            ofxOceanodeModulation::EditScope modulation(absParam);
            ofJson valueBefore;
            const bool trackUserValue = !(absParam.getFlags() & (ofxOceanodeParameterFlags_DisableSavePreset |
                                                                 ofxOceanodeParameterFlags_ReadOnly)) &&
                                        !absParam.hasInConnection() && userInputPossibleThisFrame();
            if(trackUserValue) node.saveParameterToJson(valueBefore, absParam);
            string uniqueId = absParam.getName();
            const bool publishedInCustomGui = container.customGuiContainsParameterAnywhere(absParam);
            ofColor timelineTrackColor;
            const bool publishedInTimeline = container.getAutomationExtension() && container.getAutomationExtension()->getParameterTrackColor(absParam, timelineTrackColor);
            if(absParam.getFlags() & ofxOceanodeParameterFlags_ReadOnly) ImGui::BeginDisabled();
            ImGui::PushID(uniqueId.c_str());
            if(absParam.getFlags() & ofxOceanodeParameterFlags_NoGuiWidget){
                ImGui::Dummy(ImVec2(0, 0));
                inputPositions[i] = glm::vec2(0, ImGui::GetItemRectMin().y);
                outputPositions[i] = glm::vec2(0, ImGui::GetItemRectMin().y);
                ImGui::PopID();
                if(absParam.getFlags() & ofxOceanodeParameterFlags_ReadOnly) ImGui::EndDisabled();
                continue;
            }
            if(node.getNodeModel().drawNodeParameter(absParam, nodeWidthText, nodeWidthWidget)){
                // Custom rows retain the standard parameter context menu, pins and edit tracking.
                if(ImGui::IsItemClicked(1)) ImGui::OpenPopup("Param Popup");
                renderParameterPopup(absParam);
            }else if(absParam.valueType() == typeid(std::function<void()>).name()){
                // Check if this is a separator by looking at the parameter name
                if(uniqueId.find("SEPARATOR:|") == 0){
                    // Parse separator data: "SEPARATOR:|label|r,g,b,a"
                    vector<string> parts = ofSplitString(uniqueId, "|");
                    string label = parts.size() > 1 ? parts[1] : "";
                    ofColor color(200, 200, 200, 255); // default
                    
                    if(parts.size() > 2){
                        vector<string> colorParts = ofSplitString(parts[2], ",");
                        if(colorParts.size() >= 4){
                            color.r = ofToInt(colorParts[0]);
                            color.g = ofToInt(colorParts[1]);
                            color.b = ofToInt(colorParts[2]);
                            color.a = ofToInt(colorParts[3]);
                        }
                    }
                    
                    // Render separator with label and background highlight
                    if(!label.empty()){
                        ImVec2 p = ImGui::GetCursorScreenPos();
                        // Use the already zoom-scaled screen-space widths passed by the canvas,
                        // not guiRect.width which is in world-space coordinates.
                        float w = nodeWidthText + nodeWidthWidget;
                        float scale = zoomLevel;
                        const float h = ImGui::GetTextLineHeight();

                        // The whole bar toggles the group's fold.
                        bool folded = node.isGroupFolded(label);
                        if(ImGui::InvisibleButton("##groupFold", ImVec2(w, h))){
                            folded = !folded;
                            node.setGroupFolded(label, folded);
                        }
                        const bool hovered = ImGui::IsItemHovered();
                        groupFolded = folded;
                        groupHeaderY = p.y + h * 0.5f;

                        // Semi-transparent bar, a little stronger while hovered.
                        auto* drawList = ImGui::GetWindowDrawList();
                        drawList->AddRectFilled(ImVec2(p.x, p.y), ImVec2(p.x + w, p.y + h),
                                                IM_COL32(color.r, color.g, color.b, color.a * (hovered ? 0.3f : 0.15f)));

                        // Fold arrow: right when folded, down when open.
                        const ImU32 textCol = IM_COL32(color.r, color.g, color.b, color.a);
                        const float a = h * 0.25f;
                        const ImVec2 c(p.x + h * 0.5f, p.y + h * 0.5f);
                        if(folded) drawList->AddTriangleFilled(ImVec2(c.x - a * 0.75f, c.y - a), ImVec2(c.x - a * 0.75f, c.y + a), ImVec2(c.x + a, c.y), textCol);
                        else       drawList->AddTriangleFilled(ImVec2(c.x - a, c.y - a * 0.75f), ImVec2(c.x + a, c.y - a * 0.75f), ImVec2(c.x, c.y + a), textCol);
                        drawList->AddText(ImVec2(p.x + h, p.y), textCol, label.c_str());

                        ImGui::Dummy(ImVec2(0, 2.0f * scale));
                    }
                }else{
                    // Regular custom region function
                    absParam.cast<std::function<void()>>().getParameter().get()();
                }
            }else{
                
                ImGui::SetNextItemAllowOverlap();
                if(publishedInTimeline){
                    const ImVec2 labelMin = ImGui::GetCursorScreenPos();
                    const ImVec2 labelMax(labelMin.x + nodeWidthText, labelMin.y + ImGui::GetFrameHeight());
                    // Square block starting a few pixels before the label, so the
                    // first letter sits inside it rather than on its edge.
                    const ImVec2 badgeMin(labelMin.x - 4.0f, labelMin.y + 1.0f);
                    const ImVec2 badgeMax(labelMax.x - 5.0f, labelMax.y - 1.0f);
                    ImGui::GetWindowDrawList()->AddRectFilled(badgeMin, badgeMax, IM_COL32(timelineTrackColor.r, timelineTrackColor.g, timelineTrackColor.b, 105));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(
                        std::min(1.0f, timelineTrackColor.r / 255.0f + 0.35f),
                        std::min(1.0f, timelineTrackColor.g / 255.0f + 0.35f),
                        std::min(1.0f, timelineTrackColor.b / 255.0f + 0.35f), 1.0f));
                }
                // Bold: something is modulating it now.
                ImFont* modulatedFont = modulation.target ? ofxOceanodeShared::getCurrentBoldFont() : nullptr;
                if(modulatedFont) ImGui::PushFont(modulatedFont);
                if(publishedInCustomGui){
                    ImGui::Text("%s", uniqueId.c_str());

                    ImDrawList* drawList = ImGui::GetWindowDrawList();
                    ImVec2 labelMin = ImGui::GetItemRectMin();
                    ImVec2 labelMax = ImGui::GetItemRectMax();
                    float underlineY = labelMax.y - 1.0f;
                    drawList->AddLine(
                        ImVec2(labelMin.x, underlineY),
                        ImVec2(labelMax.x, underlineY),
                        ImGui::GetColorU32(ImGuiCol_Text),
                        1.0f
                    );
                }else{
                    ImGui::Text("%s", uniqueId.c_str());
                }
                if(modulatedFont) ImGui::PopFont();
                if(publishedInTimeline) ImGui::PopStyleColor();
                ImGui::SameLine(-1);
                ImGui::InvisibleButton(("##InvBut_" + uniqueId).c_str(), ImVec2(nodeWidthText, ImGui::GetFrameHeight())); //Used to check later behaviours
                if(modulation.target && ImGui::IsItemHovered()) ofxOceanodeModulationGui::drawTargetTooltip(*modulation.target);
                {
                int drag = 0;
                bool resetValue = false;
                if(ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)){
                    resetValue = true;
                    valueHasBeenReseted = true;
                }
                else if(ImGui::IsItemActive() && ImGui::IsMouseDragging(0, 0.1f) && !valueHasBeenReseted){
                    drag = ImGui::GetIO().MouseDelta.x;
                }
                else if(ImGui::IsItemClicked(1)){
                    ImGui::OpenPopup("Param Popup");
                }
                else if(valueHasBeenReseted && ImGui::IsMouseReleased(0)){
                    valueHasBeenReseted = false;
                }
                
				// [ node width ] : this was 90 pixels for the name and 150 for the "widget"
				ImGui::SameLine(nodeWidthText, 0.0f);
				ImGui::SetNextItemWidth(nodeWidthWidget);
                
                string hiddenUniqueId = "##" + uniqueId;
                ImGui::PushStyleColor(ImGuiCol_SliderGrab,ImVec4(node.getColor()*0.5f));
                ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,ImVec4(node.getColor()*0.5f));
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram,ImVec4(node.getColor()*0.5f));
                ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(node.getColor()*.25f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImVec4(node.getColor()*.50f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive,ImVec4(node.getColor()*.75f));
                
                bool isItemEditableByText = false; //Used for set focus via mouse or key
                
                // PARAM FLOAT
                ///////////////
                if(absParam.valueType() == typeid(float).name())
                {
                    auto tempCast = absParam.cast<float>().getParameter();
                    
                    if(absParam.cast<float>().getDropdownOptions().size() == 0)
                    {
                        if(drag != 0){
                            if(ImGui::GetIO().KeyShift) absParam.cast<float>().applyPrecisionDrag(drag);
                            else if(ImGui::GetIO().KeyAlt) absParam.cast<float>().applySpeedDrag(drag);
                            else absParam.cast<float>().applyNormalDrag(drag);
                        }
                        
                        if(resetValue){
                            tempCast = absParam.cast<float>().getDefaultValue();
                        }
                        
                        auto temp = tempCast.get();
                        if(tempCast.getMin() == std::numeric_limits<float>::lowest() || tempCast.getMax() == std::numeric_limits<float>::max()){
                            ImGui::DragFloat(hiddenUniqueId.c_str(), &temp, 0.001, tempCast.getMin(), tempCast.getMax());
                        }else{
                            ImGui::SliderFloat(hiddenUniqueId.c_str(), &temp, tempCast.getMin(), tempCast.getMax(), "%.4f");
                        }
                        
                        //TODO: Implement better this hack
                        // Maybe discard and reset value when not presed enter??
                        if(ImGui::IsItemDeactivated() || (ImGui::IsMouseDown(0) && ImGui::IsItemEdited()) ){
                            tempCast = ofClamp(temp, tempCast.getMin(), tempCast.getMax());
                        }
                        if(ImGui::IsItemHovered() && ImGui::IsKeyPressed(ImGuiKey_Space)){
                            tempCast = tempCast;
                        }
                        isItemEditableByText = true;
                    }
                    else{
                        auto vector_getter = [](void* vec, int idx, const char** out_text)
                        {
                            auto& vector = *static_cast<std::vector<std::string>*>(vec);
                            if (idx < 0 || idx >= static_cast<int>(vector.size())) { return false; }
                            *out_text = vector.at(idx).c_str();
                            return true;
                        };
                        
                        int temp = tempCast.get();
                        
                        vector<string> options = absParam.cast<float>().getDropdownOptions();
                        if(tempCast.get() != temp){
                            for(int op_idx = 0; op_idx < options.size()-1; op_idx++){
                                options[op_idx] += " ---> " + options[op_idx+1];
                            }
                        }
                        if(ImGui::Combo(hiddenUniqueId.c_str(), &temp, vector_getter, static_cast<void*>(&options), options.size()))
                            tempCast = ofClamp(temp, tempCast.getMin(), tempCast.getMax());
                            
                        
                        if(ImGui::IsItemHovered() && ImGui::IsKeyPressed(ImGuiKey_Space))
                            tempCast = tempCast;
                    }
                }
                // PARAM VECTOR < FLOAT >
                /////////////////////////
                else if(absParam.valueType() == typeid(vector<float>).name())
                {
                    auto tempCast = absParam.cast<vector<float>>().getParameter();
                    if(tempCast->empty()){
                        // Empty outputs are valid (for example, before loading an SVG).
                        // Keep the widget/pin row without dereferencing values or bounds.
                        ImGui::PlotHistogram(hiddenUniqueId.c_str(), static_cast<const float*>(nullptr), 0, 0, "Empty", 0.0f, 1.0f);
                    }
                    else if(tempCast->size() == 1)
                    {
                        if(absParam.cast<vector<float>>().getDropdownOptions().size() == 0)
                        {
                            if(drag != 0){
                                if(ImGui::GetIO().KeyShift) absParam.cast<vector<float>>().applyPrecisionDrag(drag);
                                else if(ImGui::GetIO().KeyAlt) absParam.cast<vector<float>>().applySpeedDrag(drag);
                                else absParam.cast<vector<float>>().applyNormalDrag(drag);
                            }
                            
                            if(resetValue){
                                tempCast = absParam.cast<vector<float>>().getDefaultValue();
                            }
                            
                            auto temp = tempCast.get()[0];
                            if(tempCast.getMin()[0] == std::numeric_limits<float>::lowest() || tempCast.getMax()[0] == std::numeric_limits<float>::max()){
                                ImGui::DragFloat(hiddenUniqueId.c_str(), &temp, 0.001, tempCast.getMin()[0], tempCast.getMax()[0]);
                            }else{
                                ImGui::SliderFloat(hiddenUniqueId.c_str(), &temp, tempCast.getMin()[0], tempCast.getMax()[0], "%.4f");
                            }
                            
                            if(ImGui::IsItemDeactivated() || (ImGui::IsMouseDown(0) && ImGui::IsItemEdited())){
                                tempCast = vector<float>(1, ofClamp(temp, tempCast.getMin()[0], tempCast.getMax()[0]));
                            }
                            isItemEditableByText = true;
                        }
                        else{
                            auto vector_getter = [](void* vec, int idx, const char** out_text)
                            {
                                auto& vector = *static_cast<std::vector<std::string>*>(vec);
                                if (idx < 0 || idx >= static_cast<int>(vector.size())) { return false; }
                                *out_text = vector.at(idx).c_str();
                                return true;
                            };
                            
                            int temp = tempCast.get()[0];
                            
                            vector<string> options = absParam.cast<vector<float>>().getDropdownOptions();
                            if(tempCast.get()[0] != temp){
                                for(int op_idx = 0; op_idx < options.size()-1; op_idx++){
                                    options[op_idx] += " ---> " + options[op_idx+1];
                                }
                            }
                            if(ImGui::Combo(hiddenUniqueId.c_str(), &temp, vector_getter, static_cast<void*>(&options), options.size()))
                                tempCast = vector<float>(1, ofClamp(temp, tempCast.getMin()[0], tempCast.getMax()[0]));
                                
                            
                            if(ImGui::IsItemHovered() && ImGui::IsKeyPressed(ImGuiKey_Space))
                                tempCast = tempCast;
                        }
                    }else{
                        const bool unbounded = tempCast.getMin()[0] == std::numeric_limits<float>::lowest() || tempCast.getMax()[0] == std::numeric_limits<float>::max();
                        plotVectorPin(hiddenUniqueId.c_str(), tempCast.get(), unbounded, tempCast.getMin()[0], tempCast.getMax()[0], selected);
                    }
                    if(ImGui::IsItemHovered() && ImGui::IsKeyPressed((ImGuiKey_Space))){
                        tempCast = tempCast;
                    }
                }
                // PARAM INT
                /////////////
                else if(absParam.valueType() == typeid(int).name())
                {
                    auto tempCast = absParam.cast<int>().getParameter();
                    if(absParam.cast<int>().getDropdownOptions().size() == 0)
                    {
                        if(drag != 0){
                            if(ImGui::GetIO().KeyShift) absParam.cast<int>().applyPrecisionDrag(drag);
                            else if(ImGui::GetIO().KeyAlt) absParam.cast<int>().applySpeedDrag(drag);
                            else absParam.cast<int>().applyNormalDrag(drag);
                        }
                        
                        if(resetValue){
                            tempCast = absParam.cast<int>().getDefaultValue();
                        }
                        
                        auto temp = tempCast.get();
                        if(tempCast.getMin() == std::numeric_limits<int>::lowest() || tempCast.getMax() == std::numeric_limits<int>::max()){
                            ImGui::DragInt(hiddenUniqueId.c_str(), &temp, 1, tempCast.getMin(), tempCast.getMax());
                        }else{
                            ImGui::SliderInt(hiddenUniqueId.c_str(), &temp, tempCast.getMin(),tempCast.getMax());
                        }
                        
                        if(ImGui::IsItemDeactivated() || (ImGui::IsMouseDown(0) && ImGui::IsItemEdited()))
                            tempCast = ofClamp(temp, tempCast.getMin(), tempCast.getMax());
                        if(ImGui::IsItemHovered() && ImGui::IsKeyPressed((ImGuiKey_Space)))
                            tempCast = tempCast;
                        
                        isItemEditableByText = true;
                    }else{
                        auto vector_getter = [](void* vec, int idx, const char** out_text)
                        {
                            auto& vector = *static_cast<std::vector<std::string>*>(vec);
                            if (idx < 0 || idx >= static_cast<int>(vector.size())) { return false; }
                            *out_text = vector.at(idx).c_str();
                            return true;
                        };
                        
                        vector<string> options = absParam.cast<int>().getDropdownOptions();
                        if(ImGui::Combo(hiddenUniqueId.c_str(), (int*)&tempCast.get(), vector_getter, static_cast<void*>(&options), options.size()))
                            tempCast = ofClamp(tempCast, tempCast.getMin(), tempCast.getMax());
                        
                        if(ImGui::IsItemHovered() && ImGui::IsKeyPressed((ImGuiKey_Space)))
                            tempCast = tempCast;
                        
                    }
                }
                // PARAM VECTOR < INT >
                /////////////////////////
                else if(absParam.valueType() == typeid(vector<int>).name())
                {
                    auto tempCast = absParam.cast<vector<int>>().getParameter();
                    if(tempCast->empty()){
                        ImGui::PlotHistogram(hiddenUniqueId.c_str(), static_cast<const float*>(nullptr), 0, 0, "Empty", 0.0f, 1.0f);
                    }
                    else if(tempCast->size() == 1)
                    {
                        if(absParam.cast<vector<int>>().getDropdownOptions().size() == 0)
                        {
                            if(drag != 0){
                                if(ImGui::GetIO().KeyShift) absParam.cast<vector<int>>().applyPrecisionDrag(drag);
                                else if(ImGui::GetIO().KeyAlt) absParam.cast<vector<int>>().applySpeedDrag(drag);
                                else absParam.cast<vector<int>>().applyNormalDrag(drag);
                            }
                            
                            if(resetValue){
                                tempCast = absParam.cast<vector<int>>().getDefaultValue();
                            }
                            
                            auto temp = tempCast.get()[0];
                            if(tempCast.getMin()[0] == std::numeric_limits<int>::lowest() || tempCast.getMax()[0] == std::numeric_limits<int>::max()){
                                ImGui::DragInt(hiddenUniqueId.c_str(), &temp, 1, tempCast.getMin()[0], tempCast.getMax()[0]);
                            }else{
                                ImGui::SliderInt(hiddenUniqueId.c_str(), &temp, tempCast.getMin()[0], tempCast.getMax()[0]);
                            }
                            
                            if(ImGui::IsItemDeactivated() || (ImGui::IsMouseDown(0) && ImGui::IsItemEdited())){
                                tempCast = vector<int>(1, ofClamp(temp, tempCast.getMin()[0], tempCast.getMax()[0]));
                            }
                            isItemEditableByText = true;
                        }
                        else{
                            auto vector_getter = [](void* vec, int idx, const char** out_text)
                            {
                                auto& vector = *static_cast<std::vector<std::string>*>(vec);
                                if (idx < 0 || idx >= static_cast<int>(vector.size())) { return false; }
                                *out_text = vector.at(idx).c_str();
                                return true;
                            };
                            
                            vector<string> options = absParam.cast<vector<int>>().getDropdownOptions();
                            if(ImGui::Combo(hiddenUniqueId.c_str(), (int*)&tempCast.get()[0], vector_getter, static_cast<void*>(&options), options.size()))
                                tempCast = vector<int>(1, ofClamp(tempCast.get()[0], tempCast.getMin()[0], tempCast.getMax()[0]));
                            
                            if(ImGui::IsItemHovered() && ImGui::IsKeyPressed(ImGuiKey_Space))
                                tempCast = tempCast;
                        }
                    }
                    else{
                        const bool unbounded = tempCast.getMin()[0] == std::numeric_limits<int>::lowest() || tempCast.getMax()[0] == std::numeric_limits<int>::max();
                        plotVectorPin(hiddenUniqueId.c_str(), tempCast.get(), unbounded, tempCast.getMin()[0], tempCast.getMax()[0], selected);
                    }
                    if(ImGui::IsItemHovered() && ImGui::IsKeyPressed((ImGuiKey_Space)))
                        tempCast = tempCast;
                }
                // PARAM BOOL
                /////////////
                else if(absParam.valueType() == typeid(bool).name()){
                    auto tempCast = absParam.cast<bool>().getParameter();
                    
                    if(drag != 0){
                        absParam.cast<bool>().applyNormalDrag(drag);
                    }
                    
                    if (ImGui::Checkbox(hiddenUniqueId.c_str(), (bool *)&tempCast.get()))
                    {
                        tempCast = tempCast;
                    }
					ImVec2 sizeCB = ImGui::GetItemRectSize();
                    if(ImGui::IsItemHovered() && ImGui::IsKeyPressed((ImGuiKey_Space))){
                        tempCast = !tempCast;
                    }
					ImGui::SameLine();
					ImGui::Dummy(ImVec2(nodeWidthWidget-sizeCB.x-ImGui::GetStyle().ItemSpacing.x,ImGui::GetFrameHeight()));
					
                    // PARAM VOID
                    /////////////
                }else if(absParam.valueType() == typeid(void).name()){
                    auto tempCast = absParam.cast<void>().getParameter();
                    if (ImGui::Button(hiddenUniqueId.c_str(), ImVec2(ImGui::GetFrameHeight(), 0)))
                    {
                        tempCast.trigger();
                    }
					ImVec2 sizeCB = ImGui::GetItemRectSize();
                    if(ImGui::IsItemHovered() && ImGui::IsKeyPressed((ImGuiKey_Space))){
                        tempCast.trigger();
                    }
					ImGui::SameLine();
					ImGui::Dummy(ImVec2(nodeWidthWidget-sizeCB.x-ImGui::GetStyle().ItemSpacing.x,ImGui::GetFrameHeight()));
				// PARAM STRING
				///////////////
                }else if(absParam.valueType() == typeid(string).name()){
					auto tempCast = absParam.cast<string>().getParameter();
					size_t bufferSize = max(static_cast<size_t>(1024), tempCast.get().length() + 256);
					char * cString = new char[bufferSize];
					strncpy(cString, tempCast.get().c_str(), bufferSize - 1);
					cString[bufferSize - 1] = '\0';
					auto result = false;
					if (ImGui::InputText(hiddenUniqueId.c_str(), cString, bufferSize, ImGuiInputTextFlags_EnterReturnsTrue))
					{
                        tempCast = cString;
                    }
                    delete[] cString;

                    isItemEditableByText = true;
                    // PARAM CHAR
                    /////////////
                }else if(absParam.valueType() == typeid(char).name()){
                    ImGui::Dummy(ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));
                    // PARAM COLOR
                    //////////////
                }else if(absParam.valueType() == typeid(ofColor).name()){
                    auto tempCast = absParam.cast<ofColor>().getParameter();
                    if(drag != 0){
                        if(ImGui::GetIO().KeyShift) absParam.cast<ofColor>().applyPrecisionDrag(drag);
                        else if(ImGui::GetIO().KeyAlt) absParam.cast<ofColor>().applySpeedDrag(drag);
                        else absParam.cast<ofColor>().applyNormalDrag(drag);
                    }
                    
                    ofFloatColor floatColor(tempCast.get());
                    
                    if (ImGui::ColorEdit3(hiddenUniqueId.c_str(), &floatColor.r))
                    {
                        tempCast = ofColor(floatColor);
                    }
                    if(ImGui::IsItemHovered() && ImGui::IsKeyPressed((ImGuiKey_Space))){
                        tempCast = tempCast;
                    }
                    //PARAM FLOAT COLOR
                    ///////////////////
                }else if(absParam.valueType() == typeid(ofFloatColor).name()){
                    auto tempCast = absParam.cast<ofFloatColor>().getParameter();
                    
                    if(drag != 0){
                        if(ImGui::GetIO().KeyShift) absParam.cast<ofFloatColor>().applyPrecisionDrag(drag);
                        else if(ImGui::GetIO().KeyAlt) absParam.cast<ofFloatColor>().applySpeedDrag(drag);
                        else absParam.cast<ofFloatColor>().applyNormalDrag(drag);
                    }
                    
                    if (ImGui::ColorEdit4(hiddenUniqueId.c_str(), (float*)&tempCast.get().r, ImGuiColorEditFlags_Float))
                    {
                        tempCast = tempCast;
                    }
                    if(ImGui::IsItemHovered() && ImGui::IsKeyPressed((ImGuiKey_Space))){
                        tempCast = tempCast;
                    }
                }else if(absParam.valueType() == typeid(time_t).name()){
					auto tm_ = *std::localtime(&absParam.cast<time_t>().getParameter().get());
					std::stringstream str;
					constexpr int bufsize = 256;
					char buf[bufsize];
				
					if (strftime(buf,bufsize, "%d/%m/%Y-%H:%M:%S", &tm_) != 0){
						str << buf;
					}
					ImGui::Text("%s", str.str().c_str());
                }
                // UNKNOWN PARAM
                ////////////////
                else
                {
                    ImGui::Dummy(ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));
                }
                
                if(modulation.target)
                    ofxOceanodeModulationGui::drawTargetOverlay(*modulation.target, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());

                if (isItemEditableByText){
                    if ((ImGui::IsItemHovered() && !ImGui::IsItemEdited() && ImGui::IsKeyPressed((ImGuiKey_Enter))) || ImGui::IsItemClicked(1)){
                        ImGui::SetKeyboardFocusHere(-1);
                    }
                }
                
                renderParameterPopup(absParam);

                ImGui::PopStyleColor(6);
                } // end widget rendering block
            }
            inputPositions[i] = glm::vec2(0, ImGui::GetItemRectMin().y + ImGui::GetItemRectSize().y/2);
            outputPositions[i] = glm::vec2(0, ImGui::GetItemRectMin().y + ImGui::GetItemRectSize().y/2);
            
            if(trackUserValue){
                ofJson valueAfter;
                node.saveParameterToJson(valueAfter, absParam);
                container.recordUserEditedValues(node, valueBefore, valueAfter);
            }
            ImGui::PopID();
            if(absParam.getFlags() & ofxOceanodeParameterFlags_ReadOnly) ImGui::EndDisabled();
        } //endFor
        
        float cursorYAfter = ImGui::GetCursorPosY();
        if(cursorYAfter > cursorYBefore){
            cachedContentHeight = (cursorYAfter - cursorYBefore) / zoomLevel;
        }
        
        } else {
            // A node loaded at low zoom has no measured content yet. Reserve an
            // estimated row height until the detailed GUI can measure it, so its
            // pins are initialized in screen space on the very first frame.
            int visibleRows = 0;
            for(int i = 0; i < (int)getParameters().size(); ++i){
                auto& parameter = static_cast<ofxOceanodeAbstractParameter&>(getParameters().get(i));
                if(!isHeaderToggle(parameter) && node.isParameterShownInGui(parameter) &&
                   !(parameter.getFlags() & ofxOceanodeParameterFlags_NoGuiWidget)) ++visibleRows;
            }
            const float contentHeight = cachedContentHeight > 0.0f ? cachedContentHeight : visibleRows * 20.0f;
            if(contentHeight > 0.0f){
                ImGui::Dummy(ImVec2(nodeWidthText + nodeWidthWidget, contentHeight * zoomLevel));
                // Distribute pin Y positions evenly across the dummy area so connections
                // remain anchored at sensible positions even when widgets are not rendered.
                auto numParams = getParameters().size();
                for(int i = 0; i < (int)numParams; i++){
                    if(isHeaderToggle(static_cast<ofxOceanodeAbstractParameter&>(getParameters().get(i)))) continue;
                    float yPos = numParams == 1 ? (contentHeight * zoomLevel) / 2.0f
                                                : (contentHeight * zoomLevel) * ((float)i / (numParams - 1));
                    inputPositions[i]  = glm::vec2(0, ImGui::GetItemRectMin().y + yPos);
                    outputPositions[i] = glm::vec2(0, ImGui::GetItemRectMin().y + yPos);
                }
            }else{
                // Nodes with only hidden or widgetless parameters still need
                // valid endpoints, even though they have no body rows.
                const float pinY = ImGui::GetCursorScreenPos().y;
                for(int i = 0; i < (int)getParameters().size(); ++i){
                    if(isHeaderToggle(static_cast<ofxOceanodeAbstractParameter&>(getParameters().get(i)))) continue;
                    inputPositions[i] = outputPositions[i] = glm::vec2(0, pinY);
                }
            }
        } // end if(renderGui)
    }
	else
	{
		ImGui::Spacing();
		
		// First pass: calculate total height needed for all minimized parameters
		float totalHeight = 0;
		float spacing = 2.0f * zoomLevel; // Spacing between parameters
		std::vector<ImVec2> paramSizes;
		
		for(int i=0 ; i<getParameters().size(); i++)
		{
			ofxOceanodeAbstractParameter &absParam = static_cast<ofxOceanodeAbstractParameter&>(getParameters().get(i));
			if(node.isParameterScopedWhenFolded(absParam))
			{
				ImVec2 size;
				if(absParam.valueType() == typeid(ofTexture*).name())
				{
					bool keepAspectRatio = (absParam.getFlags() & ofxOceanodeParameterFlags_ScopeKeepAspectRatio);
					if(keepAspectRatio)
					{
						auto tempCast = absParam.cast<ofTexture*>().getParameter();
						float ar = tempCast.get()->getWidth() / tempCast.get()->getHeight();
						size = ImVec2(nodeWidthText+nodeWidthWidget,nodeWidthText+nodeWidthWidget/ar);
					}
					else
					{
						size = ImVec2(nodeWidthText+nodeWidthWidget, nodeWidthText+nodeWidthWidget);
					}
				}
				else size = ImVec2(nodeWidthText+nodeWidthWidget, 30.0f * zoomLevel);
				
				paramSizes.push_back(size);
				totalHeight += size.y + spacing;
			}
		}
		
		// Remove last spacing if we added any parameters
		if(totalHeight > 0) totalHeight -= spacing;
		
		// Second pass: render parameters with proper positioning
		float currentY = 0;
		int minimizedParamIndex = 0;
		
		for(int i=0 ; i<getParameters().size(); i++)
		{
			ofxOceanodeAbstractParameter &absParam2 = static_cast<ofxOceanodeAbstractParameter&>(getParameters().get(i));
			if(node.isParameterScopedWhenFolded(absParam2))
			{
				// Style setup for minimized parameters
				ImGui::PushStyleColor(ImGuiCol_SliderGrab,ImVec4(node.getColor()*0.5f));
				ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,ImVec4(node.getColor()*0.5f));
				ImGui::PushStyleColor(ImGuiCol_PlotHistogram,ImVec4(node.getColor()*0.5f));
				ImGui::PushStyleColor(ImGuiCol_PlotHistogram,ImVec4(node.getColor()*0.5f));
				ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(node.getColor()*.25f));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImVec4(node.getColor()*.50f));
				ImGui::PushStyleColor(ImGuiCol_ButtonActive,ImVec4(node.getColor()*.75f));
				
				ImVec2 size = paramSizes[minimizedParamIndex];
				
				// Set cursor position for this parameter
				if(currentY > 0) {
					ImGui::SetCursorPosY(ImGui::GetCursorPosY() + currentY);
				}
				
				// Get the position where we'll draw
				ImVec2 pos = ImGui::GetCursorScreenPos();
				ImDrawList* draw_list = ImGui::GetWindowDrawList();
				
				// Draw background manually
				ImU32 bg_color = ImGui::GetColorU32(ImGuiCol_ChildBg);
				ImU32 border_color = ImGui::GetColorU32(ImGuiCol_Border);
				draw_list->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg_color);
				draw_list->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), border_color);
				
				// Create a clipping rectangle to constrain drawing
				ImGui::PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
				
				// Save current cursor position
				ImVec2 savedCursorPos = ImGui::GetCursorPos();
				
				// Position cursor inside the "fake child" area for rendering
				ImGui::SetCursorScreenPos(pos);
				
				// Render through the typed scope registry.
								
				ofxOceanodeScope::getInstance()->drawParameter(&absParam2, size);
								
				// Restore clipping
				ImGui::PopClipRect();
				
				// Restore cursor position and advance it by the size we used
				ImGui::SetCursorPos(savedCursorPos);
				ImGui::SetCursorPosY(savedCursorPos.y + size.y);
				
				ImGui::PopStyleColor(7);
				
				// Update Y position for next parameter
				currentY = spacing;
				minimizedParamIndex++;
			}
		}
		
		// Always add an invisible item to enforce the node's full width when collapsed.
		// This prevents the node from shrinking when there are no DisplayMinimized params,
		// and eliminates the animated resize effect by keeping the width stable every frame.
		ImGui::InvisibleButton("##nodesize", ImVec2(nodeWidthText+nodeWidthWidget, 0.1f));
	}
				
				ImGui::EndGroup();
    if(expanded){
        for(auto &inPos : inputPositions){
            inPos.x = ImGui::GetItemRectMin().x;
        }
        for(auto &outPos : outputPositions){
            outPos.x = ImGui::GetItemRectMax().x;
        }
    }else{
		auto numParams = getParameters().size();
		for(int i=0 ; i < numParams; i++){
            auto& absParam = static_cast<ofxOceanodeAbstractParameter&>(getParameters().get(i));
            if(isHeaderToggle(absParam)){
                inputPositions[i].x = ImGui::GetItemRectMin().x;
                outputPositions[i].x = ImGui::GetItemRectMax().x;
                continue;
            }
            string uniqueId = absParam.getName();
            float yPos = numParams == 1 ? ImGui::GetItemRectSize().y / 2 : ImGui::GetItemRectSize().y * ((float)i/(numParams-1));
			inputPositions[i] = glm::vec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y + yPos);
			outputPositions[i] = glm::vec2(ImGui::GetItemRectMax().x, ImGui::GetItemRectMin().y + yPos);
		}
    }
    if(deleteModule){
        node.deleteSelf();
        return false;
    }
    return true;
}

ofParameterGroup &ofxOceanodeNodeGui::getParameters(){
    return node.getParameters();
}

void ofxOceanodeNodeGui::setPosition(glm::vec2 position){
    guiRect.setPosition(glm::vec3(position, 1));
}

void ofxOceanodeNodeGui::setSize(glm::vec2 size){
    guiRect.setSize(size.x, size.y);
}

glm::vec2 ofxOceanodeNodeGui::getPosition(){
    return guiRect.getPosition();
}

ofRectangle ofxOceanodeNodeGui::getRectangle(){
    return guiRect;
}

void ofxOceanodeNodeGui::enable(){
    //    gui->setVisible(true);
}

void ofxOceanodeNodeGui::disable(){
    //    gui->setVisible(false);
}

glm::vec2 ofxOceanodeNodeGui::getSourceConnectionPositionFromParameter(ofxOceanodeAbstractParameter& parameter){
    // A node made during this frame has no positions until it is drawn
    const int index = getParameters().getPosition(parameter.getName());
    return index >= 0 && index < (int)outputPositions.size() ? outputPositions[index] : glm::vec2();
}

glm::vec2 ofxOceanodeNodeGui::getSinkConnectionPositionFromParameter(ofxOceanodeAbstractParameter& parameter){
    const int index = getParameters().getPosition(parameter.getName());
    return index >= 0 && index < (int)inputPositions.size() ? inputPositions[index] : glm::vec2();
}

bool ofxOceanodeNodeGui::isParameterFolded(ofxOceanodeAbstractParameter& parameter){
    if(!expanded || !getParameters().contains(parameter.getName())) return false;
    const size_t index = getParameters().getPosition(parameter.getName());
    return index < foldedRows.size() && foldedRows[index];
}

bool ofxOceanodeNodeGui::hasConnectionPosition(ofxOceanodeAbstractParameter& parameter){
    if(!getParameters().contains(parameter.getName())) return false;
    const size_t index = getParameters().getPosition(parameter.getName());
    return index < inputPositions.size() && index < outputPositions.size();
}

void ofxOceanodeNodeGui::renderParameterPopup(ofxOceanodeAbstractParameter& absParam){
    // Push custom style colors
    ImGui::PushStyleColor(ImGuiCol_Text,     OceanodeColors::PopupDimmedText);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 16));

    if(ImGui::BeginPopup("Param Popup")){
        // A disconnected vector parameter can keep a multi-value vector (for example a
        // macro router restored from a preset or snapshot). Offer to collapse it back to
        // a single value, keeping its first element.
        auto returnToScalar = [&](auto typeTag){
            using T = decltype(typeTag);
            if(absParam.valueType() != typeid(vector<T>).name()) return;
            if(absParam.hasInConnection()) return;
            if(absParam.getFlags() & ofxOceanodeParameterFlags_ReadOnly) return;
            auto param = absParam.cast<vector<T>>().getParameter();
            if(param->size() <= 1) return;
            if(ImGui::Selectable("Return to scalar")){
                T scalar = param->front();
                if(!param.getMin().empty() && !param.getMax().empty()){
                    scalar = static_cast<T>(ofClamp(scalar, param.getMin()[0], param.getMax()[0]));
                }
                param = vector<T>(1, scalar);
            }
            ImGui::Separator();
        };
        returnToScalar(float());
        returnToScalar(int());
        if(absParam.isScoped()){
            if(ImGui::Selectable("Remove from Scope")){
                ofxOceanodeScope::getInstance()->removeParameter(&absParam);
            }
        }else if(ofxOceanodeScope::getInstance()->canScope(&absParam)){
            if(ImGui::Selectable("Add to Scope")){
                // Extract full path information
                std::string canvasID = absParam.getNodeModel()->getParents();
                std::string nodeName = absParam.getGroupHierarchyNames().front();

                ofxOceanodeScope::getInstance()->addParameter(
                    &absParam,
                    node.getColor(),
                    canvasID,
                    nodeName
                );
            }
        }
        ImGui::Separator();
        if(auto* extension = container.getAutomationExtension()) extension->drawParameterMenu(absParam);
        ImGui::Separator();
        if(auto* extension = container.getCustomGuiExtension()) extension->drawParameterMenu(absParam);
        // Entries appear only while the patch has a Modulation Matrix node.
        ofxOceanodeModulation::drawParameterMenu(absParam);
#ifdef OFXOCEANODE_USE_MIDI
        ImGui::Separator();
        if(ImGui::Selectable("Bind MIDI")){
            container.createMidiBinding(absParam);
        }
        if(ImGui::Selectable("Unbind last MIDI")){
            container.removeLastMidiBinding(absParam);
        }
#endif
#ifdef OFXOCEANODE_USE_OSC
        ImGui::Separator();
        ImGui::PushStyleColor(ImGuiCol_Text,     OceanodeColors::PopupDimmedText);

        //ImGui::Text("OSC Address: %s/%s", getParameters().getEscapedName().c_str(), absParam.getEscapedName().c_str());
        ImGui::Text("OSC Address");
        if (ImGui::IsItemHovered())
        {
            string tt = getParameters().getEscapedName() + "/" +absParam.getEscapedName();
            ImGui::SetTooltip(tt.c_str());
        }
        ImGui::PopStyleColor();

#endif
        ImGui::Separator();
        ImGui::EndPopup();
    }
    // Always pop the same number you pushed
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();

}

unsigned int ofxOceanodeNodeGui::drawFrame(glm::vec2 minimum, glm::vec2 maximum, float zoomLevel, bool selected){
    auto* draw_list = ImGui::GetWindowDrawList();
    const ImVec2 node_rect_min(minimum.x, minimum.y);
    const ImVec2 node_rect_max(maximum.x, maximum.y);
    const ImVec2 node_rect_header(maximum.x, minimum.y + 29.0f * zoomLevel);
    ImU32 node_bg_color = OceanodeColors::U32(OceanodeColors::NodeBg);

    const int nodeHeaderAlpha = 64;
    ImU32 node_hd_color = (selected) ? IM_COL32(node.getColor().r,node.getColor().g,node.getColor().b,160) : IM_COL32(node.getColor().r,node.getColor().g,node.getColor().b,nodeHeaderAlpha);

    // Check if this node should be rendered transparently
    bool isTransparent = (node.getNodeModel().getFlags() & ofxOceanodeNodeModelFlags_TransparentNode);

    // Macro headers are made opaque by blending over the default node background.
    // Their port bullets use a darker version of the tinted body color.
    bool isMacro = dynamic_cast<ofxOceanodeNodeMacro*>(&node.getNodeModel()) != nullptr;
    ImU32 node_bullet_color = OceanodeColors::U32(OceanodeColors::ConnectionBullet);
    ImU32 node_body_color = node_bg_color;
    if(isMacro){
        ImVec4 bg = ImGui::ColorConvertU32ToFloat4(node_bg_color);
        auto headerOverBackground = [&](ImVec4 hd, float brightness){
            return ImGui::GetColorU32(ImVec4((bg.x + (hd.x - bg.x) * hd.w) * brightness,
                     (bg.y + (hd.y - bg.y) * hd.w) * brightness,
                     (bg.z + (hd.z - bg.z) * hd.w) * brightness, 1.0f));
        };
        node_hd_color = headerOverBackground(ImGui::ColorConvertU32ToFloat4(node_hd_color), 1.0f);
        // The body is the unselected header color, 25% darker.
        node_body_color = headerOverBackground(ImGui::ColorConvertU32ToFloat4(
            IM_COL32(node.getColor().r, node.getColor().g, node.getColor().b, nodeHeaderAlpha)), 0.75f);
        // Keep pins 50% darker than the body, preserving its hue and alpha.
        constexpr float macroPinBrightness = 0.5f;
        ImVec4 pinColor = ImGui::ColorConvertU32ToFloat4(node_body_color);
        pinColor.x *= macroPinBrightness;
        pinColor.y *= macroPinBrightness;
        pinColor.z *= macroPinBrightness;
        node_bullet_color = OceanodeColors::U32(pinColor);
    }

    if (!isTransparent) {
        draw_list->AddRectFilled(node_rect_min, node_rect_max, node_body_color, 4.0f);
        draw_list->AddRectFilled(node_rect_min, node_rect_header, node_hd_color, 4.0f);
    }

    return node_bullet_color;
}
