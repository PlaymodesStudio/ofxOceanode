//
//  ofxOceanodePresetsController.cpp
//  example-basic
//
//  Created by Eduard Frigola Bagué on 12/03/2018.
//

#include "ofxOceanodePresetsController.h"
#include "ofxOceanodeClipboard.h"
#include "ofxOceanodeContainer.h"
#include "ofxOceanodeAutomationExtension.h"
#include "ofxOceanodeNodeMacro.h"
#include "ofxOceanodeShared.h"
#include "ofxOceanodeNode.h"
#include "ofxOceanodeNodeModel.h"
#include "ofxOceanodeNodeGui.h"
#include "ofxOceanode.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <set>
#include "imgui.h"
#include "ofxOceanodeMenu.h"

namespace {
ofJson capturePresetEditState(ofxOceanodeContainer& container, const ofJson& baseline = ofJson());
// Every difference between two captured states, for the Report tab.
const size_t maxReportedDifferences = 300;
void listEditStateDifferences(std::vector<ofxOceanodeUnsavedChange>& out, const std::string& canvas,
                              const ofJson& saved, const ofJson& current);

// Two captured or saved values that are the same. A NaN (a formula dividing
// by zero) is not equal to itself by ==, and is written to disk as null: here
// it equals another NaN or a null, so a node that outputs NaN is not an edit
// that can never be saved away.
bool sameSavedValue(const ofJson& a, const ofJson& b){
    if(a == b) return true;
    const auto notANumber = [](const ofJson& value){
        return value.is_null() || (value.is_number_float() && std::isnan(value.get<double>()));
    };
    if(notANumber(a) && notANumber(b)) return true;
    if(a.is_array() && b.is_array()){
        if(a.size() != b.size()) return false;
        for(size_t i = 0; i < a.size(); ++i) if(!sameSavedValue(a[i], b[i])) return false;
        return true;
    }
    if(a.is_object() && b.is_object()){
        if(a.size() != b.size()) return false;
        for(auto it = a.begin(); it != a.end(); ++it){
            const auto other = b.find(it.key());
            if(other == b.end() || !sameSavedValue(it.value(), *other)) return false;
        }
        return true;
    }
    return false;
}

const ImVec4 bankTextColor(1.0f, 1.0f, 1.0f, 1.0f);
const ImVec4 presetItemTextColor(150.0f / 255.0f, 150.0f / 255.0f, 150.0f / 255.0f, 1.0f);

void drawReviewText(const std::string& text, ImGuiCol color, bool bold = false){
    ImFont* font = bold ? ofxOceanodeShared::getDefaultBoldFont() : nullptr;
    if(font) ImGui::PushFont(font);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(color));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
    if(font) ImGui::PopFont();
}

void drawReviewLabelValue(const std::string& label, const std::string& value){
    drawReviewText(label, ImGuiCol_Text, true);
    ImGui::SameLine();
    drawReviewText(value, ImGuiCol_TextDisabled);
}

void drawReviewChangeTitle(const std::string& path, const std::string& parameter){
    const std::string prefix = path + " / ";
    const float availableWidth = ImGui::GetContentRegionAvail().x;
    const float prefixWidth = ImGui::CalcTextSize(prefix.c_str()).x;
    ImFont* boldFont = ofxOceanodeShared::getDefaultBoldFont();
    if(boldFont) ImGui::PushFont(boldFont);
    const float parameterWidth = ImGui::CalcTextSize(parameter.c_str()).x;
    if(boldFont) ImGui::PopFont();

    drawReviewText(prefix, ImGuiCol_TextDisabled);
    // Keep long paths wrapped; move the parameter to the next line if needed.
    if(prefixWidth + parameterWidth <= availableWidth) ImGui::SameLine(0.0f, 0.0f);
    drawReviewText(parameter, ImGuiCol_Text, true);
}

string sanitizePresetName(string name){
    ofStringReplace(name, " ", "_");
    return name;
}

bool presetNameExists(const vector<string>& existingPresets, const string& requestedName){
    return find(existingPresets.begin(), existingPresets.end(), sanitizePresetName(requestedName)) != existingPresets.end();
}

// Keyboard focus selects the whole field. Put the cursor after a prefilled
// name instead, so typing extends it rather than replacing it.
int moveCursorToEnd(ImGuiInputTextCallbackData* data){
    bool& pending = *static_cast<bool*>(data->UserData);
    if(pending){
        data->CursorPos = data->SelectionStart = data->SelectionEnd = data->BufTextLen;
        pending = false;
    }
    return 0;
}

bool sameChanges(const GlobalMacroSaveReview& a, const GlobalMacroSaveReview& b){
    if(a.changes.size() != b.changes.size()) return false;
    for(size_t i = 0; i < a.changes.size(); ++i){
        const auto& left = a.changes[i];
        const auto& right = b.changes[i];
        if(left.kind != right.kind || left.item != right.item || left.field != right.field ||
           left.saved != right.saved || left.current != right.current ||
           left.savedFull != right.savedFull || left.currentFull != right.currentFull) return false;
    }
    return true;
}

vector<GlobalMacroSaveReview> collapseEquivalentReviews(vector<GlobalMacroSaveReview> reviews){
    vector<GlobalMacroSaveReview> uniqueReviews;
    for(auto& review : reviews){
        auto duplicate = std::find_if(uniqueReviews.begin(), uniqueReviews.end(), [&](const auto& prior){
            return prior.globalPath == review.globalPath && sameChanges(prior, review);
        });
        if(duplicate != uniqueReviews.end()) duplicate->alsoUsedAt.push_back(review.instancePath);
        else uniqueReviews.push_back(std::move(review));
    }
    return uniqueReviews;
}

bool sameReviews(const vector<GlobalMacroSaveReview>& a, const vector<GlobalMacroSaveReview>& b){
    if(a.size() != b.size()) return false;
    for(size_t i = 0; i < a.size(); ++i){
        if(a[i].instance != b[i].instance || a[i].globalPath != b[i].globalPath ||
           a[i].instancePath != b[i].instancePath || a[i].alsoUsedAt != b[i].alsoUsedAt ||
           !sameChanges(a[i], b[i])) return false;
    }
    return true;
}

bool validMacroName(const string& name){
    return !name.empty() && name != "." && name != ".." && name.back() != '.' &&
           name.find_first_of("/\\:*?\"<>|") == string::npos &&
           std::none_of(name.begin(), name.end(), [](unsigned char c){ return c < 32; });
}

string macroLibraryPath(const std::deque<string>& folders, const string& name){
    string path = ofToDataPath("Macros", true);
    for(const auto& folder : folders) path += "/" + folder;
    return path + "/" + name;
}

string macroLibraryLabel(const string& path){
    const string root = ofToDataPath("Macros", true);
    return path.rfind(root, 0) == 0 ? "Macros" + path.substr(root.size()) : path;
}

bool macroLibraryPathExists(const string& path){
    std::error_code error;
    return std::filesystem::exists(path, error);
}

// The library folders that hold a global macro, relative to Macros/.
std::deque<string> macroLibraryFolders(const string& macroPath){
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path root = fs::weakly_canonical(ofToDataPath("Macros", true), error);
    const fs::path relative = fs::path(macroPath).parent_path().lexically_relative(root);
    std::deque<string> folders;
    if(relative.empty() || *relative.begin() == "..") return folders;
    for(const auto& part : relative){
        if(part != ".") folders.push_back(part.string());
    }
    return folders;
}

// Folders only: Save As always creates a new macro and never replaces one.
void drawMacroLibraryFolders(const shared_ptr<macroCategory>& category, const std::deque<string>& folders,
                             std::deque<string>& selected, bool reveal){
    if(!category) return;
    const bool isSelected = folders == selected;
    const bool isAncestor = folders.size() <= selected.size() &&
                            std::equal(folders.begin(), folders.end(), selected.begin());
    if(reveal && isAncestor) ImGui::SetNextItemOpen(true);
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
    if(isSelected) flags |= ImGuiTreeNodeFlags_Selected;
    if(category->categories.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
    const bool open = ImGui::TreeNodeEx(folders.empty() ? "Macros (root)" : category->name.c_str(), flags);
    if(ImGui::IsItemClicked() || ImGui::IsItemActivated()) selected = folders;
    if(isSelected && reveal) ImGui::SetScrollHereY(0.5f);
    if(!open) return;
    for(const auto& child : category->categories){
        auto nested = folders;
        nested.push_back(child->name);
        drawMacroLibraryFolders(child, nested, selected, reveal);
    }
    ImGui::TreePop();
}
}

void ofxOceanodePresetsController::reloadPresetList(){
    const string previousBank = currentBank >= 0 && currentBank < static_cast<int>(banks.size()) ? banks[currentBank] : "";
    const auto previousPresets = std::move(bankPresets);
    const auto previousSelection = std::move(currentPreset);
    bankPresets.clear();
    currentPreset.clear();
    banks.clear();
    //Preset Control
    ofDirectory dir;
    dir.open("Presets");
    if(!dir.exists()){
        dir.createDirectory("Presets");
    }
    // A folder the app is not allowed to list (macOS privacy permissions, a cloud-sync
    // provider) throws from std::filesystem: log it and carry on instead of terminating.
    size_t numEntries = 0;
    try{
        numEntries = dir.listDir();
    }catch(const std::exception& e){
        ofLogError("ofxOceanodePresetsController") << "Cannot list Presets: " << e.what();
    }
    for(size_t b = 0; b < numEntries; b++){
        try{
            if(dir.getFile(b).isDirectory()){
                ofDirectory bankFolder;
                string bankName = dir.getName(b);
                bankFolder.open("Presets/" + bankName);
                bankFolder.listDir();
                bankFolder.sort();
                vector<string> presets(bankFolder.size());

                for(size_t p = 0; p < bankFolder.size(); p++){
                    const string folderName = bankFolder.getName(p);
                    const size_t separator = folderName.find("--");
                    const int index = separator == string::npos ? -1 : ofToInt(folderName.substr(0, separator)) - 1;
                    if(index < 0){
                        ofLogWarning("ofxOceanodePresetsController") << "Skipping " << bankName << "/" << folderName << ": not named <number>--<name>";
                        continue;
                    }
                    // The name keeps any further "--" of its own.
                    const string name = folderName.substr(separator + 2);
                    if(index >= static_cast<int>(presets.size())) presets.resize(index + 1);
                    if(!presets[index].empty()){
                        ofLogWarning("ofxOceanodePresetsController") << "Bank " << bankName << " has two folders numbered " << index + 1
                                                                      << ": using " << folderName << " instead of " << index + 1 << "--" << presets[index];
                    }
                    presets[index] = name;
                }
                // Same-named presets are legal (they are told apart by number)
                // but easy to mix up, so say so once.
                map<string, int> firstIndexOfName;
                for(size_t p = 0; p < presets.size(); p++){
                    if(presets[p].empty()) continue;
                    auto inserted = firstIndexOfName.emplace(presets[p], static_cast<int>(p));
                    if(!inserted.second){
                        ofLogWarning("ofxOceanodePresetsController") << "Bank " << bankName << " has two presets named " << presets[p]
                                                                      << " (numbers " << inserted.first->second + 1 << " and " << p + 1 << ")";
                    }
                }
                // Skipped folders were counted in the size; a new preset
                // takes the number after the last listed one.
                while(!presets.empty() && presets.back().empty()) presets.pop_back();
                banks.push_back(bankName);
                bankPresets[bankName] = presets;
                const auto prior = previousPresets.find(bankName);
                const int index = previousSelection.count(bankName) ? previousSelection.at(bankName) : -1;
                // Keep the selection only if the same numbered folder remains.
                currentPreset[bankName] = prior != previousPresets.end() && index >= 0 &&
                    index < static_cast<int>(prior->second.size()) && index < static_cast<int>(presets.size()) &&
                    prior->second[index] == presets[index] ? index : -1;
            }
        }catch(const std::exception& e){
            ofLogError("ofxOceanodePresetsController") << "Cannot read bank " << dir.getName(b) << ": " << e.what();
        }
    }
    if(numEntries == 0){
        banks.push_back("Initial_Bank");
    }
    sort(banks.begin(), banks.end());
    const auto bank = std::find(banks.begin(), banks.end(), previousBank);
    currentBank = bank == banks.end() ? -1 : static_cast<int>(bank - banks.begin());

}

ofxOceanodePresetsController::ofxOceanodePresetsController(shared_ptr<ofxOceanodeContainer> _container) : container(_container), ofxOceanodeBaseController("Presets"){
    reloadPresetList();

    presetListener = container->loadPresetEvent.newListener([this](pair<string, string> presetInfo){
        string bankName = presetInfo.first;
        string presetName = presetInfo.second;
        auto bankPos = std::find(banks.begin(), banks.end(), bankName);
        if(bankPos != banks.end()){
            const auto& presets = bankPresets[bankName];
            auto presetIt = std::find(presets.begin(), presets.end(), presetName);
            if(presetIt != presets.end()){
                loadPreset(static_cast<int>(std::distance(presets.begin(), presetIt)), bankName);
            }
        }
    });
    
    presetNumListener = container->loadPresetNumEvent.newListener([this](pair<string, int> presetInfo){
        string bankName = presetInfo.first;
        int presetNum = presetInfo.second;
        
        auto bankPos = std::find(banks.begin(), banks.end(), bankName);
        if(bankPos != banks.end()){
            if(presetNum >= 1 && static_cast<int>(bankPresets[bankName].size()) >= presetNum){
                loadPreset(presetNum - 1, bankName);
            }
        }
    });

//    saveCurrentPresetListener = container->saveCurrentPresetEvent.newListener([this](){
//        if(currentPreset[banks[currentBank]].first == 0){
//            createPreset(string("Untitled"));
//        }else{
//            savePreset(currentPreset[banks[currentBank]].second, banks[currentBank]);
//        }
//    });
    
    newPresetCreated = false;

    loadPresetInNextUpdate = 0;
    rememberSavedState();
    presetLoadedListener = ofxOceanodeShared::getPresetHasLoadedEvent().newListener([this](){
        if(ofxOceanodeShared::getPresetLoadType() == ofxOceanodePresetLoadType_FullPreset)
            rememberSavedState();
    });
    presetSavedListener = ofxOceanodeShared::getPresetWasSavedEvent().newListener([this](){ rememberSavedState(); });
}

void ofxOceanodePresetsController::draw(){
    const bool hasBank = currentBank >= 0 && currentBank < static_cast<int>(banks.size());
    const string bankName = hasBank ? banks[currentBank] : "";
    const int presetIndex = hasBank ? currentPreset[bankName] : -1;
    const string presetName = presetNameAt(presetIndex, bankName);

    if(ImGui::MenuItem("New Preset")){
        // Tear down outside the ImGui draw pass, after the menu has closed.
        newPresetRequested = true;
    }
    if(ImGui::MenuItem("New Bank")){
        popupRequest = PopupRequest::NewBank;
    }
#ifdef TARGET_OSX
    const char* saveShortcut = "CMD+S";
#else
    const char* saveShortcut = "CTRL+S";
#endif
    if(ImGui::MenuItem("Save Preset", saveShortcut, false, !presetName.empty())){
        savePreset(presetIndex, bankName);
    }
    if(ImGui::MenuItem("Save Preset As")){
        popupRequest = PopupRequest::SaveAs;
    }
    if(ImGui::MenuItem("Delete Preset", nullptr, false, !presetName.empty())){
        deleteBankName = bankName;
        deletePresetName = presetName;
        deletePresetIndex = presetIndex;
        popupRequest = PopupRequest::Delete;
    }
    if(ImGui::MenuItem("Reload Presets and Macros")){
        reloadPresetList();
        ofxOceanodeShared::updateMacrosStructure();
    }
    drawPresetList();
}

void ofxOceanodePresetsController::drawPopups(){
    // Cmd+S (Ctrl+S elsewhere) saves the loaded preset, or opens Save As when none is loaded.
    {
        const auto& io = ImGui::GetIO();
#ifdef TARGET_OSX
        // ImGui swaps Cmd/Ctrl when macOS behaviors are enabled. KeyCtrl then
        // represents physical Command; KeySuper represents physical Control.
        const bool command = io.ConfigMacOSXBehaviors
            ? io.KeyCtrl && !io.KeySuper
            : io.KeySuper && !io.KeyCtrl;
#else
        const bool command = io.KeyCtrl && !io.KeySuper;
#endif
        if(command && !io.KeyShift && !io.KeyAlt &&
           popupRequest == PopupRequest::None && !pendingSave && !pendingAction &&
           !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
           ImGui::IsKeyPressed(ImGuiKey_S, false)){
            const bool hasBank = currentBank >= 0 && currentBank < static_cast<int>(banks.size());
            const string bankName = hasBank ? banks[currentBank] : "";
            const int presetIndex = hasBank ? currentPreset[bankName] : -1;
            if(!presetNameAt(presetIndex, bankName).empty()) savePreset(presetIndex, bankName);
            else popupRequest = PopupRequest::SaveAs;
        }
    }
    // Render dialogs outside the menu using the persistent DockSpace ID stack
    // supplied by ofxOceanodeControls, so they remain open independently.
    // (Asked once, as the dialog opens: the answer reads every node and every
    // global macro's files, far too much to ask on each frame it is shown.)
    if(popupRequest == PopupRequest::UnsavedChanges) readUnsavedChanges();
    if(popupRequest == PopupRequest::NewBank){
        bankNameBuffer[0] = '\0';
        ImGui::OpenPopup("Add New Bank");
    }else if(popupRequest == PopupRequest::SaveAs){
        // Start from the last preset name so a new version only needs a suffix.
        std::snprintf(presetNameBuffer, sizeof(presetNameBuffer), "%s", lastPresetName.c_str());
        saveAsBank = currentBank >= 0 ? currentBank : (banks.empty() ? -1 : 0);
        saveAsReplacementIndex = -1;
        ImGui::OpenPopup("Save Preset As");
    }else if(popupRequest == PopupRequest::Delete){
        ImGui::OpenPopup("Delete Preset?");
    }else if(popupRequest == PopupRequest::ReviewSave){
        ImGui::OpenPopup("Review Global Macros");
    }else if(popupRequest == PopupRequest::UnsavedChanges){
        ImGui::OpenPopup("Save changes?");
    }else if(popupRequest == PopupRequest::SaveResult){
        ImGui::OpenPopup("Preset Save Result");
    }
    popupRequest = PopupRequest::None;

    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    // Kept centered: the Report tab is much larger than the question.
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if(ImGui::BeginPopupModal("Save changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)){
        const string name = ofxOceanodeShared::getCurrentPresetName();
        auto* automation = container->getAutomationExtension();
        const auto external = automation != nullptr ? automation->unsavedExternalWork() : std::vector<std::string>();
        // The question, and beside it what the changes are. The buttons
        // below answer from either tab.
        const bool tabs = ImGui::BeginTabBar("##SaveChangesTabs");
        // (It opens on the question each time, not on the tab last looked at.)
        const bool questionTab = tabs && ImGui::BeginTabItem("Save changes", nullptr,
            ImGui::IsWindowAppearing() ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None);
        if(questionTab && !external.empty()){
            // Not part of the preset: saved to their own folders, here, or lost.
            ImGui::TextUnformatted("These sources have changes that are not saved to their folders:");
            for(const auto& item : external) ImGui::BulletText("%s", item.c_str());
            if(ImGui::Button("Save sources")){
                externalSaveError.clear();
                if(!automation->saveExternalWork(externalSaveError) && externalSaveError.empty())
                    externalSaveError = "The sources could not be saved.";
                // Nothing else to ask about: the action goes on.
                readUnsavedChanges();
                if(externalSaveError.empty() && !presetOrMacrosUnsaved && automation->unsavedExternalWork().empty()){
                    actionApproved = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Write them to their folders now. Saving the preset does not.");
            if(!externalSaveError.empty()) ImGui::TextColored(ImVec4(1.0f, 0.38f, 0.32f, 1.0f), "%s", externalSaveError.c_str());
            ImGui::Separator();
        }
        if(questionTab){
            if(presetOrMacrosUnsaved)
                ImGui::TextUnformatted("There are unsaved changes to the preset or its macros.");
            if(!name.empty()) ImGui::Text("Preset: %s", name.c_str());
            ImGui::TextUnformatted(external.empty() ? "Save your changes before continuing?"
                                                    : "Save the preset before continuing? (The sources above are saved with their own button.)");
            ImGui::EndTabItem();
        }
        if(tabs){
            if(ImGui::BeginTabItem("Report")){
                drawUnsavedReport();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        if(ImGui::Button("Save changes...")){
            savingBeforeAction = true;
            popupRequest = PopupRequest::SaveAs;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if(ImGui::Button("Don't Save")){
            actionApproved = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)){
            cancelPendingAction();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if(ImGui::BeginPopupModal("Add New Bank", nullptr, ImGuiWindowFlags_AlwaysAutoResize)){
        if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22.0f);
        const bool enter = ImGui::InputText("Bank Name", bankNameBuffer, sizeof(bankNameBuffer), ImGuiInputTextFlags_EnterReturnsTrue);
        const string requestedName = sanitizePresetName(bankNameBuffer);
        const bool duplicate = find(banks.begin(), banks.end(), requestedName) != banks.end();
        const bool canCreate = !requestedName.empty() && !duplicate;
        if(duplicate) ImGui::TextDisabled("A bank with this name already exists.");
        ImGui::BeginDisabled(!canCreate);
        const bool create = ImGui::Button("Create");
        ImGui::EndDisabled();
        if(canCreate && (enter || create)){
            banks.push_back(requestedName);
            sort(banks.begin(), banks.end());
            currentBank = distance(banks.begin(), find(banks.begin(), banks.end(), requestedName));
            currentPreset[requestedName] = -1;
            bankPresets[requestedName];
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    // Keep the form centered as replacement choices change its size or the
    // app window is resized, rather than only positioning it when opened.
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if(ImGui::BeginPopupModal("Save Preset As", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)){
        if(ImGui::IsWindowAppearing()){
            ImGui::SetKeyboardFocusHere();
            presetNameCursorPending = true;
        }
        ImGui::PushItemWidth(ImGui::GetFontSize() * 22.0f);
        const bool enter = ImGui::InputText("Preset Name", presetNameBuffer, sizeof(presetNameBuffer),
                                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackAlways,
                                            moveCursorToEnd, &presetNameCursorPending);
        auto vector_getter = [](void* vec, int idx, const char** out_text){
            auto& values = *static_cast<vector<string>*>(vec);
            if(idx < 0 || idx >= static_cast<int>(values.size())) return false;
            *out_text = values[idx].c_str();
            return true;
        };
        ImGui::Combo("Bank", &saveAsBank, vector_getter, &banks, banks.size());
        ImGui::PopItemWidth();
        const string requestedName = sanitizePresetName(presetNameBuffer);
        const bool hasBank = saveAsBank >= 0 && saveAsBank < static_cast<int>(banks.size());
        const auto targets = hasBank ? saveAsReplacementTargets(banks[saveAsBank], string(presetNameBuffer)) : vector<int>{};
        const bool replacing = !targets.empty();
        const bool canSave = hasBank && !requestedName.empty();
        if(!hasBank) ImGui::TextDisabled("Select a bank to save the preset.");
        if(replacing){
            if(std::find(targets.begin(), targets.end(), saveAsReplacementIndex) == targets.end()){
                saveAsReplacementIndex = targets.front();
                // Legacy banks can contain duplicate names: prefer the loaded
                // preset's number, and let the user choose explicitly below.
                const auto current = currentPreset.find(banks[saveAsBank]);
                if(current != currentPreset.end() &&
                   ofxOceanodeShared::getCurrentBankName() == banks[saveAsBank] &&
                   std::find(targets.begin(), targets.end(), current->second) != targets.end())
                    saveAsReplacementIndex = current->second;
            }
            ImGui::TextWrapped("A preset with this name already exists. Replace will overwrite it with your current changes.");
            auto labelFor = [&](int index){ return ofToString(index + 1) + " | " + presetNameAt(index, banks[saveAsBank]); };
            if(targets.size() > 1 && ImGui::BeginCombo("Replace preset", labelFor(saveAsReplacementIndex).c_str())){
                for(int index : targets){
                    if(ImGui::Selectable(labelFor(index).c_str(), index == saveAsReplacementIndex))
                        saveAsReplacementIndex = index;
                }
                ImGui::EndCombo();
            }
        }else saveAsReplacementIndex = -1;
        ImGui::BeginDisabled(!canSave);
        const bool save = ImGui::Button(replacing ? "Replace" : "Save");
        ImGui::EndDisabled();
        bool closeSaveAs = false;
        if(canSave && (enter || save)){
            if(replacing){
                // The selected destination and Replace action are already
                // explicit here. Continue through the normal macro review.
                beginSavePreset("", banks[saveAsBank], saveAsReplacementIndex);
            }else{
                beginSavePreset(requestedName, banks[saveAsBank], -1);
            }
            closeSaveAs = true;
        }
        ImGui::SameLine();
        if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)){
            cancelPendingAction();
            closeSaveAs = true;
        }
        if(closeSaveAs) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if(ImGui::BeginPopupModal("Delete Preset?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)){
        ImGui::Text("Bank: %s", deleteBankName.c_str());
        ImGui::Text("Preset: %s", deletePresetName.c_str());
        ImGui::Separator();
        const bool confirmWithEnter = !ImGui::IsWindowAppearing() && ImGui::IsKeyPressed(ImGuiKey_Enter, false);
        if(ImGui::Button("Delete", ImVec2(120, 0)) || confirmWithEnter){
            deletePreset(deletePresetIndex, deleteBankName);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if(ImGui::Button("Cancel", ImVec2(120, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    drawGlobalMacroSaveReview();
    drawPresetPicker();

    const float resultWidth = std::min(620.0f, ImGui::GetIO().DisplaySize.x * 0.85f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(resultWidth, 0.0f),
                                        ImVec2(resultWidth, ImGui::GetIO().DisplaySize.y * 0.85f));
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if(ImGui::BeginPopupModal("Preset Save Result", nullptr, ImGuiWindowFlags_AlwaysAutoResize)){
        ImGui::TextWrapped("%s", saveResultText.c_str());
        if(ImGui::Button("OK") || ImGui::IsKeyPressed(ImGuiKey_Enter)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void ofxOceanodePresetsController::drawPresetList(){
    ofxOceanodeMenu::section("Load Preset");
    const bool hasBank = currentBank >= 0 && currentBank < static_cast<int>(banks.size());
    const string bankName = hasBank ? banks[currentBank] : "";
    const string presetName = hasBank ? presetNameAt(currentPreset[bankName], bankName) : "";
    ImGui::TextUnformatted("Bank:");
    ImGui::SameLine();
    ImGui::TextColored(bankTextColor, "%s", hasBank ? bankName.c_str() : "-");
    ImGui::TextUnformatted("Preset:");
    ImGui::SameLine();
    ImGui::TextColored(presetItemTextColor, "%s", presetName.empty() ? "-" : presetName.c_str());
    ImGui::Spacing();
    // The menu grows with the expanded banks. ImGui limits oversized popup
    // menus to the viewport and gives the menu itself a scrollbar.
    ImGui::PushStyleColor(ImGuiCol_Text, presetItemTextColor);
    for(int b = 0; b < banks.size(); ++b){
        const string& bankName = banks[b];
        ImGui::SetNextItemOpen(b == currentBank, ImGuiCond_Once);
        ImGui::PushStyleColor(ImGuiCol_Text, bankTextColor);
        const bool bankOpen = ImGui::TreeNode(bankName.c_str());
        ImGui::PopStyleColor();
        if(bankOpen){
            const auto& presets = bankPresets[bankName];
            if(presets.empty()) ImGui::TextDisabled("No presets in this bank");
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(presets.size()));
            while(clipper.Step()){
                for(int n = clipper.DisplayStart; n < clipper.DisplayEnd; ++n){
                    const string label = ofToString(n + 1) + " | " + presets[n];
                    const bool selected = b == currentBank && n == currentPreset[bankName];
                    ImGui::PushID(n);
                    if(ImGui::Selectable(label.c_str(), selected, ImGuiSelectableFlags_NoAutoClosePopups)){
                        loadPreset(n, bankName);
                    }
                    if(ImGui::BeginPopupContextItem()){
#ifdef TARGET_OSX
                        const char* revealLabel = "Open in Finder";
#elif defined(TARGET_WIN32)
                        const char* revealLabel = "Show in Explorer";
#else
                        const char* revealLabel = "Open Folder";
#endif
                        if(ImGui::MenuItem(revealLabel)){
                            const string folder = presetFolderPath(n, bankName);
                            if(!folder.empty()) ofxOceanode::openWithDefaultApp(folder);
                        }
                        if(ImGui::MenuItem("Copy Path")){
                            const string folder = presetFolderPath(n, bankName);
                            if(!folder.empty()) ofxOceanodeClipboard::setText(folder);
                        }
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                }
            }
            ImGui::TreePop();
        }
    }
    ImGui::PopStyleColor();
}

// A listed preset's folder below Presets.
static string listedPresetFolder(const string& bank, int index, const string& name){
    return bank + "/" + ofToString(index + 1) + "--" + name;
}

bool ofxOceanodePresetsController::findPresetFolder(const string& folder, string& bank, int& index) const {
    for(const auto& listed : bankPresets){
        if(folder.rfind(listed.first + "/", 0) != 0) continue;
        for(int n = 0; n < static_cast<int>(listed.second.size()); ++n){
            if(listed.second[n].empty() || listedPresetFolder(listed.first, n, listed.second[n]) != folder) continue;
            bank = listed.first;
            index = n;
            return true;
        }
    }
    return false;
}

void ofxOceanodePresetsController::pickPreset(const string& selected, std::function<void(const string&)> chosen){
    pickerBank.clear();
    pickerIndex = -1;
    findPresetFolder(selected, pickerBank, pickerIndex);
    presetPicked = std::move(chosen);
    presetPickerRequested = true;
}

bool ofxOceanodePresetsController::loadPresetFolder(const string& folder){
    string bank;
    int index = -1;
    if(!findPresetFolder(folder, bank, index)) return false;
    loadPreset(index, bank);
    return true;
}

// The Load Preset tree of the Presets menu as a dialog: a click selects, and
// Select, Enter or a double click confirms. Drawn with the other dialogs.
void ofxOceanodePresetsController::drawPresetPicker(){
    if(presetPickerRequested){
        ImGui::OpenPopup("Select Preset");
        presetPickerRequested = false;
    }
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if(!ImGui::BeginPopupModal("Select Preset", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const bool appearing = ImGui::IsWindowAppearing();
    bool confirmed = !appearing && ImGui::IsKeyPressed(ImGuiKey_Enter, false);
    const float em = ImGui::GetFontSize();
    ImGui::BeginChild("##PresetTree", ImVec2(em * 26.0f, em * 24.0f), ImGuiChildFlags_Borders);
    ImGui::PushStyleColor(ImGuiCol_Text, presetItemTextColor);
    for(const string& bank : banks){
        // Each time it opens, only the selected preset's bank is unfolded.
        if(appearing) ImGui::SetNextItemOpen(bank == pickerBank, ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_Text, bankTextColor);
        const bool bankOpen = ImGui::TreeNode(bank.c_str());
        ImGui::PopStyleColor();
        if(!bankOpen) continue;
        const auto& presets = bankPresets[bank];
        if(presets.empty()) ImGui::TextDisabled("No presets in this bank");
        for(int n = 0; n < static_cast<int>(presets.size()); ++n){
            if(presets[n].empty()) continue; // A number no folder has.
            const bool selected = n == pickerIndex && bank == pickerBank;
            ImGui::PushID(n);
            if(ImGui::Selectable((ofToString(n + 1) + " | " + presets[n]).c_str(), selected,
                                 ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_NoAutoClosePopups)){
                pickerBank = bank;
                pickerIndex = n;
                if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) confirmed = true;
            }
            if(selected && appearing) ImGui::SetScrollHereY();
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    ImGui::PopStyleColor();
    ImGui::EndChild();

    const string name = presetNameAt(pickerIndex, pickerBank);
    ImGui::BeginDisabled(name.empty());
    const bool select = ImGui::Button("Select", ImVec2(120, 0));
    ImGui::EndDisabled();
    if(!name.empty() && (select || confirmed)){
        if(presetPicked) presetPicked(listedPresetFolder(pickerBank, pickerIndex, name));
        presetPicked = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if(ImGui::Button("Cancel", ImVec2(120, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)){
        presetPicked = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ofxOceanodePresetsController::rememberSavedState(){
    savedEditState = capturePresetEditState(*container);
}

// The preset differs from what was loaded or saved, or a global macro in it
// from its saved definition.
bool ofxOceanodePresetsController::presetOrMacrosChanged(){
    return !sameSavedValue(capturePresetEditState(*container, savedEditState), savedEditState) ||
           !collectGlobalMacroSaveReviews(*container).empty();
}

// The same answer as presetOrMacrosChanged(), kept for the unsaved-changes
// dialog with the list of what differs (its Report tab), from one capture.
void ofxOceanodePresetsController::readUnsavedChanges(){
    const ofJson current = capturePresetEditState(*container, savedEditState);
    const auto reviews = collectGlobalMacroSaveReviews(*container);
    presetOrMacrosUnsaved = !sameSavedValue(current, savedEditState) || !reviews.empty();
    unsavedReport.clear();
    listEditStateDifferences(unsavedReport, "Canvas", savedEditState, current);
    // A global macro in the preset that differs from its library definition.
    for(const auto& review : reviews){
        for(const auto& change : review.changes){
            if(unsavedReport.size() >= maxReportedDifferences) break;
            unsavedReport.push_back({"Global macro \"" + review.name + "\": " + change.location + " > " + change.item,
                                     change.field, change.saved, change.current});
        }
    }
    unsavedReportTruncated = unsavedReport.size() >= maxReportedDifferences;
}

void ofxOceanodePresetsController::drawUnsavedReport(){
    auto* automation = container->getAutomationExtension();
    const auto external = automation != nullptr ? automation->unsavedExternalWork() : std::vector<std::string>();
    if(unsavedReport.empty() && external.empty()){
        ImGui::TextUnformatted(presetOrMacrosUnsaved ? "A difference from the saved preset was found, but it could not be itemised."
                                                     : "Nothing differs from the saved preset.");
        return;
    }
    // "Saved" is the preset as it was loaded or last saved; "Now" is the patch.
    ImGui::Text("%d %s from the saved preset:", static_cast<int>(unsavedReport.size()),
                unsavedReport.size() == 1 ? "difference" : "differences");
    ImGui::SameLine();
    if(ImGui::SmallButton("Copy report")){
        std::string text;
        for(const auto& item : external) text += "Source not saved to its folder: " + item + "\n";
        for(const auto& change : unsavedReport)
            text += change.where + " / " + change.what + "\n    Saved: " + change.saved + "\n    Now: " + change.current + "\n";
        ofxOceanodeClipboard::setText(text);
    }
    const float width = std::min(920.0f, ImGui::GetIO().DisplaySize.x * 0.85f);
    const float height = std::min(ImGui::GetTextLineHeightWithSpacing() * 22.0f, ImGui::GetIO().DisplaySize.y * 0.5f);
    ImGui::BeginChild("UnsavedReport", ImVec2(width, height), ImGuiChildFlags_Borders);
    for(const auto& item : external) drawReviewChangeTitle("Outside the preset", item + ": not saved to its folder");
    for(size_t index = 0; index < unsavedReport.size(); ++index){
        const auto& change = unsavedReport[index];
        ImGui::PushID(static_cast<int>(index));
        if(index > 0 || !external.empty()) ImGui::Spacing();
        drawReviewChangeTitle(change.where, change.what);
        ImGui::Indent();
        drawReviewLabelValue("Saved:", change.saved);
        drawReviewLabelValue("Now:", change.current);
        ImGui::Unindent();
        ImGui::PopID();
    }
    if(unsavedReportTruncated)
        ImGui::TextDisabled("Only the first %d differences are listed.", static_cast<int>(maxReportedDifferences));
    ImGui::EndChild();
}

bool ofxOceanodePresetsController::hasUnsavedChanges(){
    // (Work an extension keeps outside the preset counts too: saving the
    // preset does not write it, so it is asked about before it is discarded.)
    auto* automation = container->getAutomationExtension();
    return presetOrMacrosChanged() ||
           (automation != nullptr && !automation->unsavedExternalWork().empty());
}

void ofxOceanodePresetsController::cancelPendingAction(){
    pendingAction = {};
    savingBeforeAction = false;
    actionApproved = false;
}

void ofxOceanodePresetsController::requestDestructiveAction(std::function<void()> action){
    // Keep the first destination while the user decides or reviews macros.
    if(pendingAction || pendingSave) return;
    pendingAction = std::move(action);
    actionApproved = !hasUnsavedChanges();
    if(!actionApproved) popupRequest = PopupRequest::UnsavedChanges;
}

void ofxOceanodePresetsController::requestLoadPreset(const string& path){
    if(!ofDirectory::doesDirectoryExist(path)) return;
    requestDestructiveAction([this, path](){
        ofxOceanodeShared::startedLoadingPreset();
        const auto oldPath = ofxOceanodeShared::getCurrentPresetPath();
        const auto oldBank = ofxOceanodeShared::getCurrentBankName();
        const auto oldName = ofxOceanodeShared::getCurrentPresetName();
        const auto oldState = savedEditState;
        const string name = ofFilePath::getFileName(ofFilePath::removeTrailingSlash(path));
        ofxOceanodeShared::setCurrentPresetPath(path);
        ofxOceanodeShared::setCurrentBankName("");
        ofxOceanodeShared::setCurrentPresetName(name);
        const bool loaded = container->loadPreset(path);
        if(!loaded){
            ofxOceanodeShared::setCurrentPresetPath(oldPath);
            ofxOceanodeShared::setCurrentBankName(oldBank);
            ofxOceanodeShared::setCurrentPresetName(oldName);
        }else{
            currentBank = -1;
            for(auto& preset : currentPreset) preset.second = -1;
            lastPresetName = name;
        }
        ofxOceanodeShared::finishedLoadingPreset();
        if(!loaded) savedEditState = oldState;
    });
}

void ofxOceanodePresetsController::update(){
    if(actionApproved && pendingAction){
        auto action = std::move(pendingAction);
        pendingAction = {};
        actionApproved = false;
        bypassSaveGuard = true;
        action();
        bypassSaveGuard = false;
        return;
    }
    if(newPresetRequested){
        newPresetRequested = false;
        newPreset();
        return;
    }
    //TODO: Test functionality
    if(loadPresetInNextUpdate != 0){
        int toLoad = loadPresetInNextUpdate;
        if(currentBank >= 0 && currentBank < static_cast<int>(banks.size()) &&
           toLoad >= 0 && toLoad < static_cast<int>(bankPresets[banks[currentBank]].size()))
        {
            loadPreset(toLoad, banks[currentBank]);
        }
        loadPresetInNextUpdate = 0;
    }
}

void ofxOceanodePresetsController::newPreset(){
    if(!bypassSaveGuard && (pendingAction || hasUnsavedChanges())){
        requestDestructiveAction([this](){ newPreset(); });
        return;
    }
    loadPresetInNextUpdate = 0;
    pendingSave.reset();
    popupRequest = PopupRequest::None;
    saveResultText.clear();
    deleteBankName.clear();
    deletePresetName.clear();
    deletePresetIndex = -1;
    newPresetCreated = false;

    ofxOceanodeShared::startedLoadingPreset();
    ofxOceanodeShared::nodeSelectedInCanvas(nullptr);
    container->clearContainer();
#ifdef OFXOCEANODE_USE_MIDI
    container->setMidiClockSyncEnabled(false);
#endif
    container->resetPhase();

    for(auto& preset : currentPreset) preset.second = -1;
    currentBank = -1;
    ofxOceanodeShared::setCurrentPresetPath("");
    ofxOceanodeShared::setCurrentBankName("");
    ofxOceanodeShared::setCurrentPresetName("");
    // An empty full preset also detaches layout saving and resets the root canvas.
    ofxOceanodeShared::finishedLoadingPreset();
}


void ofxOceanodePresetsController::loadPresetFromNumber(int num){
    loadPresetInNextUpdate = num;
}

void ofxOceanodePresetsController::loadPreset(int index, const string& bank){
    const string name = presetNameAt(index, bank);
    if(name.empty()){
        ofLogWarning("ofxOceanodePresetsController") << "Cannot load preset number " << index + 1
                                                     << " from bank '" << bank << "': not listed";
        return;
    }

    string myPath = "./Presets/" + bank + "/" + ofToString(index + 1) +  "--" + name;
    if(!ofDirectory::doesDirectoryExist(myPath)){
        ofLogWarning("ofxOceanodePresetsController") << "Preset folder does not exist: " << myPath;
        return;
    }

    if(!bypassSaveGuard && (pendingAction || hasUnsavedChanges())){
        requestDestructiveAction([this, index, bank](){ loadPreset(index, bank); });
        return;
    }

    auto bankPos = std::find(banks.begin(), banks.end(), bank);
    if(bankPos != banks.end()) currentBank = static_cast<int>(std::distance(banks.begin(), bankPos));
    currentPreset[bank] = index;

    ofxOceanodeShared::startedLoadingPreset();
	ofxOceanodeShared::setCurrentPresetPath(myPath);
	ofxOceanodeShared::setCurrentBankName(bank);
	ofxOceanodeShared::setCurrentPresetName(name);
    lastPresetName = name;

	container->loadPreset(myPath);

	ofxOceanodeShared::finishedLoadingPreset();
	
}

void ofxOceanodePresetsController::savePreset(int index, const string& bank)
{
    if(presetNameAt(index, bank).empty()){
        ofLogWarning("ofxOceanodePresetsController") << "Cannot save preset number " << index + 1
                                                     << " in bank '" << bank << "': not listed";
        return;
    }
    beginSavePreset("", bank, index);
}

vector<int> ofxOceanodePresetsController::saveAsReplacementTargets(const string& bank, const string& name) const{
    vector<int> targets;
    const auto found = bankPresets.find(bank);
    if(found == bankPresets.end() || name.empty()) return targets;
    const auto sanitized = sanitizePresetName(name);
    for(int index = 0; index < static_cast<int>(found->second.size()); ++index){
        // Preserve existing names containing spaces while still recognizing
        // the underscore spelling used when creating a new preset.
        if(found->second[index] == name || found->second[index] == sanitized) targets.push_back(index);
    }
    return targets;
}

void ofxOceanodePresetsController::beginSavePreset(string name, string bank, int index){
    if(bankPresets.find(bank) == bankPresets.end()) return;
    const bool createNew = index < 0;
    if(createNew){
        name = sanitizePresetName(name);
        if(name.empty() || presetNameExists(bankPresets[bank], name)) return;
    }else{
        // Keep the listed name as it is, even when it contains spaces.
        name = presetNameAt(index, bank);
        if(name.empty()) return;
    }

    auto request = std::make_unique<PendingSave>();
    request->name = std::move(name);
    request->bank = std::move(bank);
    request->createNew = createNew;
    request->index = index;
    request->reviews = collapseEquivalentReviews(collectGlobalMacroSaveReviews(*container));
    request->saveChoices.resize(request->reviews.size(), MacroSaveChoice::Skip);
    request->saveAsPaths.resize(request->reviews.size());
    pendingSave = std::move(request);
    if(pendingSave->reviews.empty()) finishSavePreset();
    else popupRequest = PopupRequest::ReviewSave;
}

void drawGlobalMacroSaveChanges(const GlobalMacroSaveReview& review, float width){
    // Size short reviews to their content and keep longer lists scrollable.
    const float maxHeight = std::min(ImGui::GetTextLineHeightWithSpacing() * 18.0f,
                                     ImGui::GetIO().DisplaySize.y * 0.45f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(width, maxHeight));
    ImGui::BeginChild("Changes", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY);
    for(size_t changeIndex = 0; changeIndex < review.changes.size(); ++changeIndex){
        const auto& change = review.changes[changeIndex];
        ImGui::PushID(static_cast<int>(changeIndex));
        if(changeIndex > 0) ImGui::Spacing();
        std::string changeTitle = review.name + " / ";
        if(change.location != review.instancePath){
            const std::string prefix = review.instancePath + " > ";
            changeTitle += (change.location.rfind(prefix, 0) == 0
                            ? change.location.substr(prefix.size()) : change.location) + " / ";
        }
        changeTitle += change.item;
        drawReviewChangeTitle(changeTitle, change.kind == GlobalMacroSaveChange::Kind::MacroReplacement
                                          ? "Macro replacement" : change.field);
        if(change.field == "Node added" || change.field == "Connection added"){
            ImGui::NewLine();
        }else{
            ImGui::Indent();
            drawReviewLabelValue("Old:", change.saved);
            drawReviewLabelValue("New:", change.current);
            ImGui::Unindent();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void ofxOceanodePresetsController::drawGlobalMacroSaveReview(){
    const float reviewWidth = std::min(920.0f, ImGui::GetIO().DisplaySize.x * 0.85f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(reviewWidth, 0.0f),
                                        ImVec2(reviewWidth, ImGui::GetIO().DisplaySize.y * 0.9f));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    const bool open = ImGui::BeginPopupModal("Review Global Macros", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleColor();
    if(!open) return;
    if(!pendingSave || pendingSave->reviewIndex >= pendingSave->reviews.size()){
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }

    auto& request = *pendingSave;
    auto& review = request.reviews[request.reviewIndex];
    drawReviewLabelValue("Preset:", request.bank + " / " + request.name + "  |  Review " +
                         ofToString(request.reviewIndex + 1) + " of " + ofToString(request.reviews.size()));
    drawReviewLabelValue("Macro:", review.name);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
    ImGui::TextWrapped("%s", review.instancePath.c_str());
    for(const auto& path : review.alsoUsedAt) ImGui::TextWrapped("Also used at: %s", path.c_str());
    ImGui::PopStyleColor();
    if(!request.warning.empty()) ImGui::TextWrapped("%s", request.warning.c_str());

    bool samePathAlreadySelected = false;
    bool conflictingInstances = false;
    for(size_t i = 0; i < request.reviews.size(); ++i){
        if(i == request.reviewIndex || request.reviews[i].globalPath != review.globalPath) continue;
        if(!sameChanges(request.reviews[i], review)) conflictingInstances = true;
        if(i < request.reviewIndex && request.saveChoices[i] == MacroSaveChoice::Save) samePathAlreadySelected = true;
    }
    if(conflictingInstances) ImGui::TextWrapped("Other instances of this macro have different edits. Choose only one instance to save as the global macro.");
    if(samePathAlreadySelected) ImGui::TextWrapped("Another instance has already been chosen to save this global macro.");

    if(savingBeforeAction)
        ImGui::TextWrapped("Skipping a macro discards its unsaved edits when you continue.");
    ImGui::Separator();
    drawGlobalMacroSaveChanges(review, reviewWidth);

    if(request.writing){
        if(ImGui::Button("Retry macro save")){
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            finishSavePreset();
            return;
        }
        ImGui::SameLine();
        if(ImGui::Button("Stop saving")){
            broadcastSavedMacros(request);
            const bool savingAs = request.saveChoices[request.reviewIndex] == MacroSaveChoice::SaveAs;
            saveResultText = "Preset was not saved. A global macro save failed and may have changed files in " +
                             (savingAs ? macroLibraryLabel(request.saveAsPaths[request.reviewIndex]) : review.globalPath) + ".";
            for(const auto& name : request.savedAsMacros) saveResultText += "\nSaved as new before failure: " + name;
            for(const auto& name : request.savedMacros) saveResultText += "\nSaved before failure: " + name;
            pendingSave.reset();
            cancelPendingAction();
            ImGui::CloseCurrentPopup();
            popupRequest = PopupRequest::SaveResult;
        }
        ImGui::EndPopup();
        return;
    }

    bool decided = false;
    if(request.editingSaveAs){
        decided = drawGlobalMacroSaveAsForm(request, review);
    }else{
        ImGui::BeginDisabled(samePathAlreadySelected);
        const bool saveMacro = ImGui::Button("Save this macro");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if(ImGui::Button("Save as new macro...")){
            ofxOceanodeShared::updateMacrosStructure();
            request.editingSaveAs = true;
            request.saveAsFocusPending = true;
            request.revealSaveAsFolder = true;
            request.saveAsError.clear();
            request.saveAsFolder = macroLibraryFolders(review.globalPath);
            // Suggest a free name next to the original macro.
            string suggestion;
            for(int n = 2; suggestion.empty() || macroLibraryPathExists(macroLibraryPath(request.saveAsFolder, suggestion)); ++n)
                suggestion = review.name + "_" + ofToString(n);
            std::snprintf(request.saveAsName, sizeof(request.saveAsName), "%s", suggestion.c_str());
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Save this instance as a new global macro and use it here.\n%s and its other instances stay unchanged.", review.name.c_str());
        ImGui::SameLine();
        const bool skipMacro = ImGui::Button("Skip this macro");
        // Skip this macro and every one still to review, without more dialogs.
        bool skipAll = false;
        if(request.reviewIndex + 1 < request.reviews.size()){
            ImGui::SameLine();
            skipAll = ImGui::Button("Skip all");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Skip this macro and the %d still to review.\nMacros already chosen to save are kept.",
                                                         static_cast<int>(request.reviews.size() - request.reviewIndex - 1));
        }
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel preset save") || ImGui::IsKeyPressed(ImGuiKey_Escape);
        if(cancel){
            // A re-review can follow macros already saved as new ones.
            if(!request.savedAsMacros.empty()){
                saveResultText = "Preset was not saved.";
                for(const auto& name : request.savedAsMacros) saveResultText += "\nAlready saved as new global macro: " + name;
                popupRequest = PopupRequest::SaveResult;
            }
            pendingSave.reset();
            cancelPendingAction();
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        if(saveMacro || skipMacro){
            request.saveChoices[request.reviewIndex] = saveMacro ? MacroSaveChoice::Save : MacroSaveChoice::Skip;
            decided = true;
        }
        if(skipAll){
            for(size_t i = request.reviewIndex; i < request.reviews.size(); ++i)
                request.saveChoices[i] = MacroSaveChoice::Skip;
            request.reviewIndex = request.reviews.size() - 1;
            decided = true;
        }
    }
    if(decided){
        request.reviewIndex++;
        request.warning.clear();
        if(request.reviewIndex == request.reviews.size()){
            ImGui::CloseCurrentPopup();
            finishSavePreset();
        }
    }
    ImGui::EndPopup();
}

bool ofxOceanodePresetsController::drawGlobalMacroSaveAsForm(PendingSave& request, const GlobalMacroSaveReview& review){
    ImGui::Separator();
    drawReviewText("Save as new macro", ImGuiCol_Text, true);
    drawReviewText("Writes this instance to a new global macro and uses it here instead of " + review.name +
                   ". " + review.name + " and its other instances stay unchanged.", ImGuiCol_TextDisabled);
    const float formWidth = 380.0f;
    ImGui::TextUnformatted("Name");
    ImGui::SetNextItemWidth(formWidth);
    if(request.saveAsFocusPending){
        ImGui::SetKeyboardFocusHere();
        request.saveAsFocusPending = false;
        request.saveAsCursorPending = true;
    }
    const bool enter = ImGui::InputText("##Save As Name", request.saveAsName, sizeof(request.saveAsName),
                                        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackAlways,
                                        moveCursorToEnd, &request.saveAsCursorPending);
    if(ImGui::IsItemEdited()) request.saveAsError.clear();
    ImGui::TextUnformatted("Folder");
    ImGui::BeginChild("Save As Folders", ImVec2(formWidth, ImGui::GetTextLineHeightWithSpacing() * 10.0f), ImGuiChildFlags_Borders);
    const auto previousFolder = request.saveAsFolder;
    drawMacroLibraryFolders(ofxOceanodeShared::getMacroDirectoryStructure(), {}, request.saveAsFolder, request.revealSaveAsFolder);
    if(request.saveAsFolder != previousFolder) request.saveAsError.clear();
    request.revealSaveAsFolder = false;
    ImGui::EndChild();

    string name = ofTrim(string(request.saveAsName));
    ofStringReplace(name, " ", "_");
    const string path = macroLibraryPath(request.saveAsFolder, name.empty() ? "..." : name);
    drawReviewLabelValue("New macro:", macroLibraryLabel(path));
    if(!request.saveAsError.empty()) ImGui::TextWrapped("%s", request.saveAsError.c_str());

    const bool confirm = ImGui::Button("Save as new macro") || enter;
    ImGui::SameLine();
    if(ImGui::Button("Back") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)){
        request.editingSaveAs = false;
        request.saveAsError.clear();
        return false;
    }
    if(!confirm) return false;

    if(!validMacroName(name)){
        request.saveAsError = "Enter a valid name. It can't contain / \\ : * ? \" < > | or end with a period.";
        return false;
    }
    if(macroLibraryPathExists(path)){
        request.saveAsError = "A macro or folder with this name already exists here. Choose another name.";
        return false;
    }
    for(size_t i = 0; i < request.reviews.size(); ++i){
        if(i != request.reviewIndex && request.saveChoices[i] == MacroSaveChoice::SaveAs && request.saveAsPaths[i] == path){
            request.saveAsError = "Another macro in this review is already being saved with this name.";
            return false;
        }
    }
    request.saveChoices[request.reviewIndex] = MacroSaveChoice::SaveAs;
    request.saveAsPaths[request.reviewIndex] = path;
    request.editingSaveAs = false;
    request.saveAsError.clear();
    return true;
}

void ofxOceanodePresetsController::broadcastSavedMacros(PendingSave& request){
    // Macros written so far: the loop stops at a failed index without advancing.
    // A reload may destroy a later review's instance; the saver pointer is
    // only compared by the listeners, never dereferenced here.
    for(size_t i = 0; i < request.nextWriteIndex && i < request.reviews.size(); ++i){
        if(request.saveChoices[i] != MacroSaveChoice::Save) continue;
        const string path = request.reviews[i].globalPath;
        if(!path.empty()) ofxOceanodeNodeMacro::broadcastDefinitionSaved(path, request.reviews[i].instance);
    }
    request.nextWriteIndex = request.reviews.size();
}

void ofxOceanodePresetsController::finishSavePreset(){
    if(!pendingSave) return;
    auto& request = *pendingSave;
    // Returns false when nothing is left to review, so saving can continue.
    auto restartReview = [&](vector<GlobalMacroSaveReview> reviews, const string& warning){
        request.reviews = std::move(reviews);
        request.saveChoices.assign(request.reviews.size(), MacroSaveChoice::Skip);
        request.saveAsPaths.assign(request.reviews.size(), "");
        request.reviewIndex = 0;
        request.nextWriteIndex = 0;
        request.writing = false;
        request.editingSaveAs = false;
        request.warning = warning;
        if(request.reviews.empty()) return false;
        popupRequest = PopupRequest::ReviewSave;
        return true;
    };
    if(!request.writing && !request.reviews.empty()){
        auto currentReviews = collapseEquivalentReviews(collectGlobalMacroSaveReviews(*container));
        if(!sameReviews(currentReviews, request.reviews) &&
           restartReview(std::move(currentReviews), "The macro changed during review. Please review the updated changes.")) return;
    }

    request.writing = true;

    // Save As runs first: the new reference belongs to an enclosing global
    // macro, which must then be saved with it.
    bool replacedMacro = false;
    for(size_t i = 0; i < request.reviews.size();){
        if(request.saveChoices[i] != MacroSaveChoice::SaveAs){
            ++i;
            continue;
        }
        const auto& review = request.reviews[i];
        const string& path = request.saveAsPaths[i];
        if(!review.instance->saveGlobalDefinitionAs(path, false)){
            request.warning = "Could not save this macro as a new global macro. Retry, or stop without saving the preset. The new macro folder may have been partly written.";
            request.reviewIndex = i;
            popupRequest = PopupRequest::ReviewSave;
            return;
        }
        request.savedAsMacros.push_back(review.name + " -> " + macroLibraryLabel(path));
        request.reviews.erase(request.reviews.begin() + i);
        request.saveChoices.erase(request.saveChoices.begin() + i);
        request.saveAsPaths.erase(request.saveAsPaths.begin() + i);
        replacedMacro = true;
    }
    if(replacedMacro){
        auto currentReviews = collapseEquivalentReviews(collectGlobalMacroSaveReviews(*container));
        if(!sameReviews(currentReviews, request.reviews) &&
           restartReview(std::move(currentReviews), "Saving as a new macro changed the global macro that contains it. Please review the updated changes.")) return;
        request.writing = true;
    }

    const size_t presetIndex = request.createNew
        ? bankPresets[request.bank].size()
        : static_cast<size_t>(request.index);
    const string presetPath = "./Presets/" + request.bank + "/" +
                              ofToString(presetIndex + 1) + "--" + request.name;

    for(size_t i = request.nextWriteIndex; i < request.reviews.size(); ++i){
        auto& review = request.reviews[i];
        if(request.saveChoices[i] != MacroSaveChoice::Save){
            request.skippedMacros.push_back(review.name);
            request.nextWriteIndex = i + 1;
            continue;
        }
        if(!review.instance->saveGlobalDefinition(false)){
            request.warning = "Could not finish saving this global macro. Retry, or stop without saving the preset. The macro folder may have been partly written.";
            request.reviewIndex = i;
            popupRequest = PopupRequest::ReviewSave;
            return;
        }
        request.savedMacros.push_back(review.name);
        request.nextWriteIndex = i + 1;
    }
    // Every write is done, so a reload can no longer destroy an instance still
    // waiting to be saved: now let the other instances pick up the new definitions.
    broadcastSavedMacros(request);

    // Embedded sample writers need the destination context during Save As.
    const auto previousPath = ofxOceanodeShared::getCurrentPresetPath();
    const auto previousBank = ofxOceanodeShared::getCurrentBankName();
    const auto previousName = ofxOceanodeShared::getCurrentPresetName();
    ofxOceanodeShared::setCurrentPresetPath(presetPath);
    ofxOceanodeShared::setCurrentBankName(request.bank);
    ofxOceanodeShared::setCurrentPresetName(request.name);
    if(!container->savePreset(presetPath)){
        ofxOceanodeShared::setCurrentPresetPath(previousPath);
        ofxOceanodeShared::setCurrentBankName(previousBank);
        ofxOceanodeShared::setCurrentPresetName(previousName);
        saveResultText = "Could not finish saving preset: " + request.bank + " / " + request.name +
                         "\nSome files may have been written. Obsolete node files were retained unless the graph save completed. See the log for details.";
        for(const auto& macro : request.savedAsMacros) saveResultText += "\nGlobal macro already saved as new: " + macro;
        for(const auto& macro : request.savedMacros) saveResultText += "\nGlobal macro already saved: " + macro;
        pendingSave.reset();
        cancelPendingAction();
        popupRequest = PopupRequest::SaveResult;
        return;
    }
    if(request.createNew){
        bankPresets[request.bank].push_back(request.name);
        newPresetCreated = true;
    }
    auto bankPosition = std::find(banks.begin(), banks.end(), request.bank);
    if(bankPosition != banks.end()) currentBank = std::distance(banks.begin(), bankPosition);
    currentPreset[request.bank] = static_cast<int>(presetIndex);
    lastPresetName = request.name;
    ofxOceanodeShared::presetWasSaved();

    if(!request.reviews.empty() || !request.savedAsMacros.empty()){
        saveResultText = "Preset saved: " + request.bank + " / " + request.name + "\n";
        saveResultText += "Global macros saved: " + ofToString(request.savedMacros.size());
        if(!request.savedAsMacros.empty())
            saveResultText += "\nGlobal macros saved as new: " + ofToString(request.savedAsMacros.size());
        saveResultText += "\nGlobal macros skipped: " + ofToString(request.skippedMacros.size());
        for(const auto& name : request.savedMacros) saveResultText += "\n  Saved: " + name;
        for(const auto& name : request.savedAsMacros) saveResultText += "\n  Saved as new: " + name;
        for(const auto& name : request.skippedMacros) saveResultText += "\n  Skipped: " + name;
        popupRequest = PopupRequest::SaveResult;
    }
    pendingSave.reset();
    if(savingBeforeAction){
        savingBeforeAction = false;
        actionApproved = true;
        popupRequest = PopupRequest::None;
    }
}
void ofxOceanodePresetsController::deletePreset(int index, const string& bankName)
{
    // The confirmation dialog holds its own target: external preset loads may
    // change the current bank while the dialog is open.
    auto bankIt = bankPresets.find(bankName);
    if(bankIt == bankPresets.end()) return;
    auto& presets = bankIt->second;
    const string presetPath = presetFolderPath(index, bankName);
    if(presetPath.empty()) return;

    const string bankPath = ofDirectory("./Presets/" + bankName).getAbsolutePath();
    if(std::filesystem::remove_all(presetPath)){
        presets.erase(presets.begin() + index);
        for(int i = index; i < presets.size(); ++i){
            const string oldName = ofToString(i + 2) + "--" + presets[i];
            const string newName = ofToString(i + 1) + "--" + presets[i];
            std::filesystem::rename(bankPath + "/" + oldName, bankPath + "/" + newName);
        }
        // The presets after it move down one number, the current one included.
        int& current = currentPreset[bankName];
        if(current == index){
            current = -1;
        }else if(current > index){
            --current;
            if(ofxOceanodeShared::getCurrentBankName() == bankName){
                ofxOceanodeShared::setCurrentPresetPath("./Presets/" + bankName + "/" + ofToString(current + 1) + "--" + presets[current]);
            }
        }
    }
}

string ofxOceanodePresetsController::presetFolderPath(int index, const string& bankName) const {
    const string presetName = presetNameAt(index, bankName);
    if(presetName.empty()) return "";
    return ofDirectory("./Presets/" + bankName).getAbsolutePath() + "/" + ofToString(index + 1) + "--" + presetName;
}

string ofxOceanodePresetsController::presetNameAt(int index, const string& bankName) const {
    auto bankIt = bankPresets.find(bankName);
    if(bankIt == bankPresets.end()) return "";
    const auto& presets = bankIt->second;
    if(index < 0 || index >= static_cast<int>(presets.size())) return "";
    return presets[index];
}

// Global macro review compares live saveable state with the macro folder.
namespace {

ofJson readJson(const std::string& path){
    if(!ofFile::doesFileExist(path)) return ofJson();
    try { return ofLoadJson(path); }
    catch(const std::exception& e){
        ofLogWarning("GlobalMacroSaveReview") << "Could not read " << path << ": " << e.what();
        return ofJson();
    }
}

std::string canonicalMacroPath(const std::string& path){
    try { return std::filesystem::weakly_canonical(ofToDataPath(path, true)).string(); }
    catch(...) { return ofToDataPath(path, true); }
}

ofJson field(const ofJson& object, const std::string& key){
    if(object.is_object()){
        auto it = object.find(key);
        if(it != object.end()) return *it;
    }
    return ofJson();
}

std::string preview(const ofJson& value){
    if(value.is_null()) return "(none)";
    std::string result;
    try { result = value.is_string() ? value.get<std::string>() : value.dump(); }
    catch(...) { return "(value preview unavailable)"; }
    if(result.size() > 160){
        const std::string prefix = value.is_array() ? "Array (" + ofToString(value.size()) + ") " :
                                   value.is_object() ? "Object (" + ofToString(value.size()) + " fields) " : "";
        result = prefix + result.substr(0, 157) + "...";
    }
    return result;
}

std::string fullValue(const ofJson& value){
    if(value.is_null()) return "(none)";
    try { return value.dump(2); }
    catch(...) { return "(value preview unavailable)"; }
}

void addChange(std::vector<GlobalMacroSaveChange>& changes, const std::string& location,
               const std::string& item, const std::string& name,
               const ofJson& saved, const ofJson& current){
    if(sameSavedValue(saved, current)) return;
    changes.push_back({location, item, name, preview(saved), preview(current),
                       fullValue(saved), fullValue(current)});
}

void compareJson(std::vector<GlobalMacroSaveChange>& changes, const std::string& location,
                 const std::string& item, const std::string& name,
                 const ofJson& saved, const ofJson& current, int depth = 0){
    if(sameSavedValue(saved, current)) return;
    if(depth < 4 && saved.is_object() && current.is_object()){
        std::set<std::string> keys;
        for(auto it = saved.begin(); it != saved.end(); ++it) keys.insert(it.key());
        for(auto it = current.begin(); it != current.end(); ++it) keys.insert(it.key());
        for(const auto& key : keys){
            compareJson(changes, location, item, name + " / " + key,
                        field(saved, key), field(current, key), depth + 1);
        }
        return;
    }
    addChange(changes, location, item, name, saved, current);
}

std::string nodeKey(ofxOceanodeNode& node){
    auto& model = node.getNodeModel();
    std::string name = model.nodeName();
    ofStringReplace(name, " ", "_");
    return name + "_" + ofToString(model.getNumIdentifier());
}

std::string nodeLabel(ofxOceanodeNode& node){
    auto& model = node.getNodeModel();
    std::string label = model.nodeName() + " [" + ofToString(model.getNumIdentifier()) + "]";
    if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&model)){
        label += " " + (macro->isLocal() ? macro->getLocalMacroName() : macro->getCurrentMacroName());
    }else if(auto* router = dynamic_cast<abstractRouter*>(&model)){
        // Routers of one type differ only by the name they publish on the Macro.
        label += " \"" + router->getNameParam().get() + "\"";
    }
    return label;
}

std::string savedNodeKey(const std::string& type, const std::string& id){
    std::string name = type;
    ofStringReplace(name, " ", "_");
    return name + "_" + ofToString(ofToInt(id));
}

// Matches nodeLabel() for nodes that exist only in the saved folder.
std::string savedNodeLabel(const std::string& savedFolder, const std::string& type, const std::string& id){
    std::string label = type + " [" + ofToString(ofToInt(id)) + "]";
    if(type.rfind("Router ", 0) == 0){
        const ofJson name = field(readJson(savedFolder + "/" + savedNodeKey(type, id) + ".json"), "Name");
        if(name.is_string()) label += " \"" + name.get<std::string>() + "\"";
    }
    return label;
}

ofJson nodePosition(ofxOceanodeNode& node){
    const auto position = node.getNodeGui().getPosition();
    return {position.x, position.y};
}

std::set<std::string> currentConnections(ofxOceanodeContainer& container){
    std::set<std::string> result;
    for(const auto& connection : container.getAllConnections()){
        if(connection->getIsPersistent()) continue;
        auto& source = connection->getSourceParameter();
        auto& sink = connection->getSinkParameter();
        result.insert(source.getNodeModel()->getParameterGroup().getEscapedName() + "/" +
                      source.getName() + " -> " +
                      sink.getNodeModel()->getParameterGroup().getEscapedName() + "/" + sink.getName());
    }
    return result;
}

std::set<std::string> savedConnections(const ofJson& json){
    std::set<std::string> result;
    if(!json.is_object()) return result;
    for(auto sourceNode = json.begin(); sourceNode != json.end(); ++sourceNode){
        if(!sourceNode.value().is_object()) continue;
        for(auto sourceField = sourceNode.value().begin(); sourceField != sourceNode.value().end(); ++sourceField){
            if(!sourceField.value().is_object()) continue;
            for(auto sinkNode = sourceField.value().begin(); sinkNode != sourceField.value().end(); ++sinkNode){
                if(!sinkNode.value().is_object()) continue;
                for(auto sinkField = sinkNode.value().begin(); sinkField != sinkNode.value().end(); ++sinkField){
                    result.insert(sourceNode.key() + "/" + sourceField.key() + " -> " +
                                  sinkNode.key() + "/" + sinkField.key());
                }
            }
        }
    }
    return result;
}

ofJson currentComments(ofxOceanodeContainer& container){
    ofJson json;
    auto& comments = container.getComments();
    json["NumComments"] = comments.size();
    for(size_t i = 0; i < comments.size(); ++i){
        auto& c = comments[i];
        auto& entry = json["Comments"][i];
        entry["Text"] = c.text;
        entry["Size"]["X"] = c.size.x;
        entry["Size"]["Y"] = c.size.y;
        entry["Pos"]["X"] = c.position.x;
        entry["Pos"]["Y"] = c.position.y;
        entry["Color"]["R"] = c.color.r;
        entry["Color"]["G"] = c.color.g;
        entry["Color"]["B"] = c.color.b;
        entry["Color"]["A"] = c.color.a;
        entry["TextColor"]["R"] = c.textColor.r;
        entry["TextColor"]["G"] = c.textColor.g;
        entry["TextColor"]["B"] = c.textColor.b;
        entry["TextColor"]["A"] = c.textColor.a;
    }
    return json;
}

ofJson normalizedSavedComments(ofJson json){
    // Older saves omitted alpha; the comment loader restores it as opaque.
    if(json.is_object() && json.contains("Comments") && json["Comments"].is_array()){
        for(auto& entry : json["Comments"]){
            for(const auto* key : {"Color", "TextColor"}){
                if(entry.contains(key) && entry[key].is_object() && !entry[key].contains("A")){
                    entry[key]["A"] = 1.0f;
                }
            }
        }
    }
    return json;
}

ofJson normalizedCustomGuis(ofJson json){
    auto panels = field(json, "panels");
    if(!panels.is_array()) return ofJson::array();
    for(auto& panel : panels){
        if(!panel.is_object()) continue;
        panel.erase("windowState");
        panel.erase("designMode");
        if(panel.contains("layout") && panel["layout"].is_object()) panel["layout"].erase("zoom");
    }
    return panels;
}

ofJson normalizedCustomGuiSnapshots(ofJson json){
    auto banks = field(json, "banks");
    if(!banks.is_array()) return ofJson::array();
    for(auto& bank : banks){
        if(bank.is_object()) bank.erase("currentSnapshotId");
    }
    return banks;
}

// The AI assistant's model choice (ofxOceanodeAIAssistant::save) is a tool
// preference stored with the node, at the top level or nested, not an edit.
ofJson withoutAssistantModel(ofJson json){
    if(json.is_object()){
        json.erase("requesty_model");
        for(auto& child : json) child = withoutAssistantModel(std::move(child));
    }
    return json;
}

// A field of an object without copying it (field() returns a copy).
const ofJson& member(const ofJson& object, const std::string& key){
    static const ofJson none;
    if(object.is_object()){
        auto it = object.find(key);
        if(it != object.end()) return *it;
    }
    return none;
}

// The node's parameters that a cable or a timeline track sets: their value is
// what is playing, not an edit (as recordUserEditedValues() takes a cabled one).
std::set<std::string> drivenParameterNames(ofxOceanodeNode& node){
    std::set<std::string> names;
    for(auto& entry : node.getParameters()){
        auto* parameter = dynamic_cast<ofxOceanodeAbstractParameter*>(entry.get());
        if(parameter != nullptr && (parameter->hasInConnection() || parameter->isTimelined()))
            names.insert(parameter->getEscapedName());
    }
    return names;
}

// A node that keeps its controls in a block of its own in presetSave (a box
// synth's "polyComb") writes there a second copy of the ones it publishes as
// parameters. `block` with the copies of the driven ones taken from `other`:
// they move with the cable or the timeline, and are no difference.
ofJson withDrivenCopiesFrom(ofJson block, const ofJson& other, const std::set<std::string>& driven){
    if(!block.is_object() || !other.is_object()) return block;
    for(const auto& name : driven){
        auto mine = block.find(name);
        auto theirs = other.find(name);
        if(mine != block.end() && theirs != other.end()) *mine = *theirs;
    }
    return block;
}

// Capture a baseline after loading/saving. Live clocks and unedited parameter
// values reuse that baseline; authored content is compared only on a request.
ofJson capturePresetEditState(ofxOceanodeContainer& container, const ofJson& baseline){
    ofJson state = {{"nodes", ofJson::object()}, {"connections", currentConnections(container)},
                    {"comments", currentComments(container)},
                    {"customGui", normalizedCustomGuis(container.getCustomGuisJsonForReview())},
                    {"customGuiSnapshots", normalizedCustomGuiSnapshots(container.getCustomGuiSnapshotsJsonForReview())},
                    {"midi", container.getMidiBindingsJsonForReview()}};
    if(container.isTransportOwner()){
        auto* automation = container.getAutomationExtension();
        if(automation) state["automation"] = automation->presetEditState();
        if(auto transport = container.getTransport()){
            // The transport's current beat and playing flag are runtime state.
            // Authored BPM is saved, while automated/external BPM is not an edit.
            const bool drivenTempo = transport->hasExternalClock() || (automation && automation->isBpmAutomationEnabled());
            state["bpm"] = drivenTempo && baseline.contains("bpm") ? baseline["bpm"] : ofJson(transport->getState().bpm);
        }
#ifdef OFXOCEANODE_USE_MIDI
        state["midiClockSync"] = container.isMidiClockSyncEnabled();
#endif
    }
    // An absent optional addon and its initial empty document are equivalent.
    if(!state.contains("automation")) state["automation"] = nullptr;
    for(auto* node : container.getAllModules()){
        const auto key = nodeKey(*node);
        const auto old = field(field(baseline, "nodes"), key);
        auto& model = node->getNodeModel();
        ofJson parameters = node->saveParametersToJson(false);
        ofJson inspector;
        node->saveInspectorParametersToJson(inspector);
        ofJson modelData;
        model.presetSave(modelData);
        modelData = withoutAssistantModel(std::move(modelData));
        if(modelData.is_object()){
            const ofJson& oldModel = member(old, "model");
            for(auto it = modelData.begin(); it != modelData.end();){
                if(parameters.contains(it.key()) || inspector.contains(it.key()) ||
                   it.key() == "AllCurvesOutput" || it.key() == "ExtWindowRect" ||
                   it.key() == "ExtWindowMode" || it.key() == "SelectedSnapshotSlot") it = modelData.erase(it);
                else if(!model.shouldReviewPresetSaveField(it.key(), it.value())){
                    // Running state, by the node's word: as the baseline has
                    // it, there or not. (A node may answer otherwise from one
                    // capture to the next: a timeline track drives a parameter
                    // only from the first frame after the load.)
                    const bool kept = oldModel.is_object() && oldModel.contains(it.key());
                    if(kept){ it.value() = oldModel[it.key()]; ++it; }
                    else it = modelData.erase(it);
                }
                else ++it;
            }
            // (The copy a block of the node's own keeps of a driven parameter.)
            const auto driven = drivenParameterNames(*node);
            if(!driven.empty()){
                for(auto it = modelData.begin(); it != modelData.end(); ++it){
                    if(it.value().is_object())
                        it.value() = withDrivenCopiesFrom(std::move(it.value()), member(oldModel, it.key()), driven);
                }
            }
        }
        auto maskRuntimeValues = [&](ofJson& values, const char* kind, bool isInspector){
            const auto previous = field(old, kind);
            if(!values.is_object() || !previous.is_object()) return;
            for(auto it = values.begin(); it != values.end(); ++it){
                if(!container.wasValueUserEdited(*node, it.key(), it.value(), isInspector) && previous.contains(it.key()))
                    it.value() = previous[it.key()];
            }
        };
        maskRuntimeValues(parameters, "parameters", false);
        maskRuntimeValues(inspector, "inspector", true);
        ofJson entry = {{"position", nodePosition(*node)}, {"persistent", node->getIsPersistent()},
                        {"parameters", parameters}, {"inspector", inspector}, {"model", modelData}};
        node->saveNodeSettings(entry["settings"]);
        // Recalling a node snapshot is playback; editing its stored slots is work.
        if(entry["settings"].contains("__NodeSnapshots"))
            entry["settings"]["__NodeSnapshots"].erase("Current");
        if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&model)){
            entry["macro"] = {{"local", macro->isLocal()}, {"name", macro->isLocal() ? macro->getLocalMacroName() : macro->getCurrentMacroName()},
                              {"category", macro->getCurrentMacroCategory()}};
            if(macro->isLocal()){
                entry["macro"]["order"] = macro->getRouterSortOrder();
                entry["macro"]["contents"] = capturePresetEditState(*macro->getContainer(), field(field(old, "macro"), "contents"));
            }
        }
        state["nodes"][key] = std::move(entry);
    }
    return state;
}

// ---- The unsaved-changes dialog's Report: what differs, one line each ----

// A name for an element of a saved list: its own name or id when it has one.
std::string elementLabel(const ofJson& element, size_t index){
    for(const auto* key : {"name", "Name", "id"}){
        const ofJson& value = member(element, key);
        if(value.is_string() && !value.get<std::string>().empty()) return value.get<std::string>();
    }
    return "#" + ofToString(index + 1);
}

// The values that differ inside two captured values, down to the one that
// changed: objects by key, lists of objects element by element. Whatever
// sameSavedValue() tells apart gets at least one line.
void listDifferences(std::vector<ofxOceanodeUnsavedChange>& out, const std::string& where,
                     const std::string& what, const ofJson& saved, const ofJson& current, int depth = 0){
    if(out.size() >= maxReportedDifferences || sameSavedValue(saved, current)) return;
    const auto inside = [&](const std::string& part){ return what.empty() ? part : what + " / " + part; };
    const size_t before = out.size();
    if(depth < 12 && saved.is_object() && current.is_object()){
        std::set<std::string> keys;
        for(auto it = saved.begin(); it != saved.end(); ++it) keys.insert(it.key());
        for(auto it = current.begin(); it != current.end(); ++it) keys.insert(it.key());
        for(const auto& key : keys)
            listDifferences(out, where, inside(key), member(saved, key), member(current, key), depth + 1);
        if(out.size() > before) return;
    }else if(saved.is_array() && current.is_array() &&
             ((!saved.empty() && saved[0].is_structured()) || (!current.empty() && current[0].is_structured()))){
        // (A list of numbers is one value; a list of clips or tracks is not.)
        if(saved.size() != current.size()){
            out.push_back({where, what, ofToString(saved.size()) + " items", ofToString(current.size()) + " items"});
            return;
        }
        if(depth < 12){
            for(size_t i = 0; i < saved.size(); ++i)
                listDifferences(out, where, inside(elementLabel(current[i], i)), saved[i], current[i], depth + 1);
            if(out.size() > before) return;
        }
    }
    out.push_back({where, what, preview(saved), preview(current)});
}

void listEditStateDifferences(std::vector<ofxOceanodeUnsavedChange>& out, const std::string& canvas,
                              const ofJson& saved, const ofJson& current){
    const ofJson& savedNodes = member(saved, "nodes");
    const ofJson& currentNodes = member(current, "nodes");
    std::set<std::string> keys;
    if(savedNodes.is_object()) for(auto it = savedNodes.begin(); it != savedNodes.end(); ++it) keys.insert(it.key());
    if(currentNodes.is_object()) for(auto it = currentNodes.begin(); it != currentNodes.end(); ++it) keys.insert(it.key());
    for(const auto& key : keys){
        const ofJson& before = member(savedNodes, key);
        const ofJson& after = member(currentNodes, key);
        const ofJson& beforeMacro = member(before, "macro");
        const ofJson& afterMacro = member(after, "macro");
        std::string label = key;
        const ofJson& macroName = member(afterMacro.is_object() ? afterMacro : beforeMacro, "name");
        if(macroName.is_string() && !macroName.get<std::string>().empty()) label += " \"" + macroName.get<std::string>() + "\"";
        const std::string where = canvas + " > " + label;
        if(!before.is_object()){ out.push_back({where, "Node added", "(absent)", "present"}); continue; }
        if(!after.is_object()){ out.push_back({where, "Node removed", "present", "(absent)"}); continue; }
        listDifferences(out, where, "Position", member(before, "position"), member(after, "position"));
        listDifferences(out, where, "Persistent", member(before, "persistent"), member(after, "persistent"));
        listDifferences(out, where, "Parameter", member(before, "parameters"), member(after, "parameters"));
        listDifferences(out, where, "Inspector", member(before, "inspector"), member(after, "inspector"));
        // What the node saves by itself (presetSave), outside its parameters.
        listDifferences(out, where, "Node data", member(before, "model"), member(after, "model"));
        listDifferences(out, where, "Node settings", member(before, "settings"), member(after, "settings"));
        listDifferences(out, where, "Local macro", member(beforeMacro, "local"), member(afterMacro, "local"));
        listDifferences(out, where, "Macro name", member(beforeMacro, "name"), member(afterMacro, "name"));
        listDifferences(out, where, "Macro category", member(beforeMacro, "category"), member(afterMacro, "category"));
        listDifferences(out, where, "Router order", member(beforeMacro, "order"), member(afterMacro, "order"));
        const ofJson& beforeContents = member(beforeMacro, "contents");
        const ofJson& afterContents = member(afterMacro, "contents");
        if(beforeContents.is_object() && afterContents.is_object())
            listEditStateDifferences(out, where, beforeContents, afterContents);
        else if(beforeContents.is_object() != afterContents.is_object())
            out.push_back({where, "Macro contents", beforeContents.is_object() ? "local" : "(none)",
                           afterContents.is_object() ? "local" : "(none)"});
    }

    const auto links = [](const ofJson& list){
        std::set<std::string> result;
        if(list.is_array()) for(const auto& link : list) if(link.is_string()) result.insert(link.get<std::string>());
        return result;
    };
    const auto savedLinks = links(member(saved, "connections"));
    const auto currentLinks = links(member(current, "connections"));
    for(const auto& link : currentLinks)
        if(savedLinks.count(link) == 0) out.push_back({canvas, "Connection added: " + link, "(absent)", "present"});
    for(const auto& link : savedLinks)
        if(currentLinks.count(link) == 0) out.push_back({canvas, "Connection removed: " + link, "present", "(absent)"});

    listDifferences(out, canvas, "Comments", member(saved, "comments"), member(current, "comments"));
    listDifferences(out, canvas, "Custom GUI", member(saved, "customGui"), member(current, "customGui"));
    listDifferences(out, canvas, "Custom GUI snapshots", member(saved, "customGuiSnapshots"), member(current, "customGuiSnapshots"));
    listDifferences(out, canvas, "MIDI bindings", member(saved, "midi"), member(current, "midi"));
    listDifferences(out, canvas, "Timeline", member(saved, "automation"), member(current, "automation"));
    listDifferences(out, canvas, "BPM", member(saved, "bpm"), member(current, "bpm"));
    listDifferences(out, canvas, "MIDI clock sync", member(saved, "midiClockSync"), member(current, "midiClockSync"));
}

void compareContainer(ofxOceanodeContainer& container, const std::string& savedFolder,
                      const std::string& location, std::vector<GlobalMacroSaveChange>& changes);

// Where a saved string may point as a file: as it is when absolute, else
// under the data folder, under the folder it was saved in, or in that
// folder's samples (the forms nodes save an embedded sample path in).
std::vector<std::filesystem::path> fileCandidates(const std::string& text, const std::string& savedFolder){
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates;
    // (Only what can be a path to a file: cheap to rule out, so nothing else touches the disk.)
    if(text.empty() || text.size() > 1024 || text.find_first_of("/\\") == std::string::npos ||
       text.find('\n') != std::string::npos || !fs::path(text).has_extension()) return candidates;
    const fs::path path(text);
    // (Absolute, so two spellings of one place compare equal by name.)
    const auto absolute = [](const fs::path& given){
        std::error_code error;
        const auto made = fs::absolute(given, error);
        return error ? given : made;
    };
    if(path.is_absolute()){ candidates.push_back(path); return candidates; }
    candidates.push_back(absolute(fs::path(ofToDataPath(text, true))));
    if(!savedFolder.empty()){
        const fs::path folder = absolute(fs::path(ofToDataPath(savedFolder, true)));
        candidates.push_back(folder / path);
        candidates.push_back(folder / "samples" / path.filename());
    }
    return candidates;
}

// The same existing file written two ways (relative in the saved folder,
// absolute once loaded) is one value, not an edit.
bool sameSavedFile(const std::string& saved, const std::string& current, const std::string& savedFolder){
    namespace fs = std::filesystem;
    if(saved == current) return true;
    const auto savedCandidates = fileCandidates(saved, savedFolder);
    if(savedCandidates.empty()) return false;
    const auto currentCandidates = fileCandidates(current, savedFolder);
    for(const auto& a : savedCandidates){
        std::error_code error;
        const bool exists = fs::is_regular_file(a, error);
        for(const auto& b : currentCandidates){
            // The same place by name (a file that is missing is still the
            // same reference), or the same file on disk (links, case).
            if(a.lexically_normal() == b.lexically_normal()) return true;
            if(exists && fs::is_regular_file(b, error) && fs::equivalent(a, b, error) && !error) return true;
        }
    }
    return false;
}

// Where a path is inside the data folder, by each reading of it: a relative
// path as it is; an absolute one under this machine's data folder; and an
// absolute one that is missing here but passes through a folder named like
// the data folder (saved on another machine, whose home folder differs).
std::vector<std::string> placesInDataFolder(const std::string& text){
    namespace fs = std::filesystem;
    std::vector<std::string> places;
    if(text.empty() || text.size() > 1024 || text.find('\n') != std::string::npos) return places;
    const auto trimmed = [](fs::path path){
        path = path.lexically_normal();
        return path.has_filename() ? path : path.parent_path();
    };
    const fs::path path = trimmed(fs::path(text));
    if(!path.is_absolute()){ places.push_back(path.generic_string()); return places; }
    const fs::path data = trimmed(fs::path(ofToDataPath("", true)));
    if(data.filename().empty()) return places; // no data folder to be inside of
    const fs::path relative = path.lexically_relative(data);
    if(!relative.empty() && relative != "." && *relative.begin() != ".."){
        places.push_back(relative.generic_string());
        return places;
    }
    std::error_code error;
    if(fs::exists(path, error)) return places; // a real place outside the data folder
    const std::string spelled = path.generic_string();
    const std::string marker = "/" + data.filename().generic_string() + "/";
    for(size_t at = spelled.find(marker); at != std::string::npos; at = spelled.find(marker, at + 1))
        if(at + marker.size() < spelled.size()) places.push_back(spelled.substr(at + marker.size()));
    return places;
}

// One place in a data folder shared between machines (a synced project):
// saved absolute on one machine, it is relative or under another home folder
// once loaded on this one. Not an edit.
bool sameDataFolderPlace(const std::string& saved, const std::string& current){
    namespace fs = std::filesystem;
    if(saved == current) return true;
    // (Two relative texts that differ are two values: nothing to look up.)
    if(!fs::path(saved).is_absolute() && !fs::path(current).is_absolute()) return false;
    const auto savedPlaces = placesInDataFolder(saved);
    if(savedPlaces.empty()) return false;
    for(const auto& place : placesInDataFolder(current))
        if(std::find(savedPlaces.begin(), savedPlaces.end(), place) != savedPlaces.end()) return true;
    return false;
}

// The saved value with every string that names the same file as the current
// one's written as the current one writes it, so only real differences
// (another file, a missing one) are compared.
ofJson withCurrentFileSpelling(ofJson saved, const ofJson& current, const std::string& savedFolder, int depth = 0){
    if(depth > 6) return saved;
    if(saved.is_string() && current.is_string()){
        if(sameSavedFile(saved.get<std::string>(), current.get<std::string>(), savedFolder) ||
           sameDataFolderPlace(saved.get<std::string>(), current.get<std::string>())) return current;
    }else if(saved.is_object() && current.is_object()){
        for(auto it = saved.begin(); it != saved.end(); ++it)
            if(current.contains(it.key())) it.value() = withCurrentFileSpelling(it.value(), current[it.key()], savedFolder, depth + 1);
    }else if(saved.is_array() && current.is_array() && saved.size() == current.size()){
        for(size_t i = 0; i < saved.size(); ++i) saved[i] = withCurrentFileSpelling(saved[i], current[i], savedFolder, depth + 1);
    }
    return saved;
}

void compareNode(ofxOceanodeContainer& owner, ofxOceanodeNode& node,
                 const std::string& savedFolder, const std::string& location,
                 std::vector<GlobalMacroSaveChange>& changes){
    auto& model = node.getNodeModel();
    const std::string label = nodeLabel(node);
    const ofJson saved = readJson(savedFolder + "/" + nodeKey(node) + ".json");
    ofJson parameters = node.saveParametersToJson(false);
    ofJson inspector;
    node.saveInspectorParametersToJson(inspector);

    if(parameters.is_object()){
        for(auto it = parameters.begin(); it != parameters.end(); ++it){
            if(owner.wasValueUserEdited(node, it.key(), it.value()))
                addChange(changes, location, label, it.key(), field(saved, it.key()), it.value());
        }
    }
    if(inspector.is_object()){
        for(auto it = inspector.begin(); it != inspector.end(); ++it){
            if(owner.wasValueUserEdited(node, it.key(), it.value(), true))
                addChange(changes, location, label, "Inspector / " + it.key(),
                          field(saved, it.key()), it.value());
        }
    }

    ofJson modelData;
    model.presetSave(modelData);
    modelData = withoutAssistantModel(std::move(modelData));
    if(modelData.is_object()){
        const auto driven = drivenParameterNames(node);
        for(auto it = modelData.begin(); it != modelData.end(); ++it){
            if(parameters.contains(it.key()) || inspector.contains(it.key())) continue;
            if(!model.shouldReviewPresetSaveField(it.key(), it.value())) continue;
            // These presetSave fields describe running output, external window
            // placement, or the current snapshot choice, not macro edits.
            if(it.key() == "AllCurvesOutput" || it.key() == "ExtWindowRect" ||
               it.key() == "ExtWindowMode" || it.key() == "SelectedSnapshotSlot") continue;
            // (A file saved by a relative path and held by its absolute one is the same file;
            // so is the copy a block keeps of a parameter a cable or the timeline sets.)
            compareJson(changes, location, label, it.key(),
                        withDrivenCopiesFrom(withCurrentFileSpelling(withoutAssistantModel(field(saved, it.key())), it.value(), savedFolder),
                                             it.value(), driven),
                        it.value());
        }
    }

    if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&model)){
        const ofJson local = macro->isLocal();
        const bool savedWasLocal = saved.is_object() ? saved.value("LocalPreset", true) : true;
        const ofJson savedLocal = savedWasLocal;
        const bool referenceUserEdited = macro->wasMacroReferenceUserEdited();
        if(saved.is_object() && savedWasLocal && !macro->isLocal()){
            if(!referenceUserEdited) return;
            const std::string localName = saved.value("Local_Name", std::string("Local"));
            const std::string macroName = macro->getCurrentMacroName();
            std::string categoryName;
            for(const auto& part : macro->getCurrentMacroCategory()){
                if(!categoryName.empty()) categoryName += " / ";
                categoryName += part;
            }
            const std::string oldLabel = "Local Macro \"" + localName + "\"";
            const std::string newLabel = "Global Macro \"" + macroName + "\"" +
                (categoryName.empty() ? "" : " (" + categoryName + ")");
            const ofJson oldIdentity = {{"LocalPreset", true}, {"Local_Name", localName}};
            const ofJson newIdentity = {{"LocalPreset", false}, {"Macro", macroName},
                                        {"CategoryStruct", macro->getCurrentMacroCategory()},
                                        {"MacroPath", macro->getCurrentMacroPath()}};
            changes.push_back({location,
                               model.nodeName() + " [" + ofToString(model.getNumIdentifier()) + "]",
                               "Macro replacement", oldLabel, newLabel,
                               fullValue(oldIdentity), fullValue(newIdentity),
                               GlobalMacroSaveChange::Kind::MacroReplacement});
            return;
        }
        if(referenceUserEdited) addChange(changes, location, label, "Local macro", savedLocal, local);
        if(macro->isLocal()){
            const ofJson savedOrder = field(saved, "RouterSortOrder");
            const ofJson currentOrder = macro->getRouterSortOrder();
            if(macro->wasRouterOrderUserEdited() &&
               !(savedOrder.is_null() && currentOrder.empty())){
                addChange(changes, location, label, "Router order", savedOrder, currentOrder);
            }
            if(savedWasLocal || referenceUserEdited){
                const std::string childFolder = savedFolder + "/" + nodeKey(node);
                // The local child is part of the owning global macro's definition.
                compareContainer(*macro->getContainer(), childFolder,
                                 location + " > " + label, changes);
            }
        }else{
            // MacroPath is resolved during loading and may change between
            // missing, relative, and absolute forms without a user edit.
            const ofJson oldMacro = field(saved, "Macro");
            const ofJson currentMacro = macro->getCurrentMacroName();
            if(referenceUserEdited) addChange(changes, location, label, "Referenced macro", oldMacro, currentMacro);
            const ofJson category = macro->getCurrentMacroCategory();
            const ofJson oldCategory = field(saved, "CategoryStruct");
            if(referenceUserEdited) addChange(changes, location, label, "Macro category", oldCategory, category);
        }
    }
}

void compareContainer(ofxOceanodeContainer& container, const std::string& savedFolder,
                      const std::string& location, std::vector<GlobalMacroSaveChange>& changes){
    const ofJson modules = readJson(savedFolder + "/modules.json");
    std::map<std::string, ofxOceanodeNode*> liveNodes;
    for(auto* node : container.getAllModules()){
        const std::string key = nodeKey(*node);
        liveNodes[key] = node;
        auto& model = node->getNodeModel();
        const std::string type = model.nodeName();
        const std::string id = node->getIsPersistent()
            ? ofToString(model.getNumIdentifier())
            : ofToString(model.getNumIdentifier(), 2, '0');
        const ofJson savedPosition = field(field(modules, type), id);
        if(savedPosition.is_null()){
            changes.push_back({location, nodeLabel(*node), "Node added", "(absent)", "present"});
            continue;
        }
        if(!savedPosition.is_array() || savedPosition.size() < 2){
            changes.push_back({location, nodeLabel(*node), "Saved position", preview(savedPosition), preview(nodePosition(*node))});
        }else{
            const ofJson savedXY = {savedPosition[0], savedPosition[1]};
            addChange(changes, location, nodeLabel(*node), "Position", savedXY, nodePosition(*node));
        }
        compareNode(container, *node, savedFolder, location, changes);
    }
    if(modules.is_object()){
        for(auto type = modules.begin(); type != modules.end(); ++type){
            if(!type.value().is_object()) continue;
            for(auto id = type.value().begin(); id != type.value().end(); ++id){
                if(liveNodes.count(savedNodeKey(type.key(), id.key())) == 0){
                    changes.push_back({location, savedNodeLabel(savedFolder, type.key(), id.key()),
                                       "Node removed", "present", "(absent)"});
                }
            }
        }
    }

    const auto savedLinks = savedConnections(readJson(savedFolder + "/connections.json"));
    const auto liveLinks = currentConnections(container);
    for(const auto& link : liveLinks){
        if(savedLinks.count(link) == 0) changes.push_back({location, link, "Connection added", "(absent)", "present"});
    }
    for(const auto& link : savedLinks){
        if(liveLinks.count(link) == 0) changes.push_back({location, link, "Connection removed", "present", "(absent)"});
    }

    compareJson(changes, location, "Comments", "Comments",
                normalizedSavedComments(readJson(savedFolder + "/comments.json")), currentComments(container));
    compareJson(changes, location, "Custom GUI", "Panels",
                normalizedCustomGuis(readJson(savedFolder + "/custom_guis.json")),
                normalizedCustomGuis(container.getCustomGuisJsonForReview()));
    compareJson(changes, location, "Custom GUI snapshots", "Snapshots",
                normalizedCustomGuiSnapshots(readJson(savedFolder + "/custom_gui_snapshots.json")),
                normalizedCustomGuiSnapshots(container.getCustomGuiSnapshotsJsonForReview()));
#ifdef OFXOCEANODE_USE_MIDI
    ofJson savedMidi = readJson(savedFolder + "/midi.json");
    if(savedMidi.is_null()) savedMidi = ofJson::object();
    compareJson(changes, location, "MIDI bindings", "Bindings",
                savedMidi, container.getMidiBindingsJsonForReview());
#endif
}

// Nested global macros are separate definitions; they get their own review.
GlobalMacroSaveReview reviewGlobalMacro(ofxOceanodeContainer& owner, ofxOceanodeNode& node,
                                        ofxOceanodeNodeMacro& macro, const std::string& instancePath){
    GlobalMacroSaveReview review;
    review.instance = &macro;
    review.name = macro.getCurrentMacroName();
    review.globalPath = canonicalMacroPath(macro.getCurrentMacroPath());
    review.instancePath = instancePath;
    compareContainer(*macro.getContainer(), review.globalPath, instancePath, review.changes);
    const ofJson savedSort = readJson(review.globalPath + "/router_sort_order.json");
    const ofJson currentSort = macro.getRouterSortOrder();
    const ofJson oldOrder = field(savedSort, "RouterSortOrder");
    if(macro.wasRouterOrderUserEdited() && !(oldOrder.is_null() && currentSort.empty()))
        addChange(review.changes, instancePath, "Macro interface", "Router order", oldOrder, currentSort);
    const ofJson savedDescription = readJson(review.globalPath + "/description.json");
    const ofJson currentDescription = macro.getMacroDescription();
    if(owner.wasValueUserEdited(node, "Description", currentDescription, true))
        addChange(review.changes, instancePath, "Macro info", "Description",
                  field(savedDescription, "Description"), currentDescription);
    return review;
}

void visitMacros(ofxOceanodeContainer& container, const std::string& breadcrumb,
                 std::set<ofxOceanodeNodeMacro*>& visited,
                 std::vector<GlobalMacroSaveReview>& reviews){
    for(auto* node : container.getAllModules()){
        auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel());
        if(macro == nullptr || !visited.insert(macro).second) continue;
        const std::string instancePath = breadcrumb + " > " + nodeLabel(*node);
        // Only the instance shown in the shared tab may save its global Macro.
        if(!macro->isLocal() && !macro->getCurrentMacroPath().empty() && macro->canSaveDefinition()){
            auto review = reviewGlobalMacro(container, *node, *macro, instancePath);
            if(!review.changes.empty()) reviews.push_back(std::move(review));
        }
        visitMacros(*macro->getContainer(), instancePath, visited, reviews);
    }
}

} // namespace

GlobalMacroSaveReview collectGlobalMacroSaveReview(ofxOceanodeContainer& owner, ofxOceanodeNode& node){
    auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node.getNodeModel());
    if(macro == nullptr || macro->isLocal() || macro->getCurrentMacroPath().empty()) return {};
    return reviewGlobalMacro(owner, node, *macro, nodeLabel(node));
}

std::vector<GlobalMacroSaveReview> collectGlobalMacroSaveReviews(ofxOceanodeContainer& root){
    std::vector<GlobalMacroSaveReview> reviews;
    std::set<ofxOceanodeNodeMacro*> visited;
    visitMacros(root, "Canvas", visited, reviews);
    std::sort(reviews.begin(), reviews.end(), [](const auto& a, const auto& b){
        return a.instancePath < b.instancePath;
    });
    return reviews;
}
