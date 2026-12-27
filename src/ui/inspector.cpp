#include "inspector.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>

namespace fo4 {

namespace {

const ImVec4 kGood(0.49f, 0.83f, 0.55f, 1), kDead(0.62f, 0.66f, 0.70f, 1), kBad(0.98f, 0.67f, 0.36f, 1),
    kUnknown(0.55f, 0.73f, 0.95f, 1), kMuted(0.60f, 0.64f, 0.68f, 1), kLink(0.52f, 0.80f, 0.98f, 1);

ImVec4 ColorOf(Verdict v)
{
    return v == Verdict::Works ? kGood : v == Verdict::NoEffect ? kDead : v == Verdict::Problem ? kBad : kUnknown;
}

float Em(float n) { return n * ImGui::GetFontSize(); }

void Text(const std::string& s) { ImGui::TextUnformatted(s.data(), s.data() + s.size()); }

void Muted(const std::string& s)
{
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    Text(s);
    ImGui::PopStyleColor();
}

void Wrapped(const std::string& s)
{
    ImGui::PushTextWrapPos(0);
    Text(s);
    ImGui::PopTextWrapPos();
}

bool Contains(const std::string& text, const char* lowerWords)
{
    return !*lowerWords || Lower(text).find(Lower(lowerWords)) != std::string::npos;
}

std::string Address(uint32_t offset)
{
    char text[24];
    std::snprintf(text, sizeof text, "0x14%07X", offset);
    return text;
}

std::string Number(uint64_t n)
{
    std::string s = std::to_string(n);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3)
        s.insert(static_cast<size_t>(i), ",");
    return s;
}

// The name without its arguments, for lists.
std::string Short(const std::string& name)
{
    const size_t end = name.find('(', name.starts_with("(") ? 1 : 0);
    return name.substr(0, end);
}

}  // namespace

Inspector::Inspector(GameLink& game) : game_(game)
{
    loading_ = std::async(std::launch::async, [folder = game.DataFolder()] {
        auto data = std::make_unique<Loaded>();
        data->functions.Load(folder + "/fo4_functions.bin", data->error);
        if (!data->settings.Load(folder + "/fo4_settings.tsv"))
            data->error = "Can't open " + folder + "/fo4_settings.tsv";
        return data;
    });
}

Inspector::~Inspector()
{
    if (loading_.valid())
        loading_.wait();
    if (scan_.valid())
        scan_.wait();
}

void Inspector::ApplyStyle(float scale)
{
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    style.WindowPadding = { 14, 12 };
    style.FramePadding = { 9, 5 };
    style.ItemSpacing = { 9, 7 };
    style.CellPadding = { 8, 5 };
    style.ScrollbarSize = 13;
    style.WindowRounding = 6;
    style.FrameRounding = style.GrabRounding = style.TabRounding = style.ScrollbarRounding = style.ChildRounding = 4;
    style.WindowBorderSize = 1;
    style.TabBarBorderSize = 1;
    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg] = { 0.075f, 0.088f, 0.100f, 0.97f };
    c[ImGuiCol_ChildBg] = { 0.095f, 0.110f, 0.124f, 1 };
    c[ImGuiCol_PopupBg] = { 0.095f, 0.110f, 0.124f, 1 };
    c[ImGuiCol_Border] = { 0.20f, 0.23f, 0.26f, 1 };
    c[ImGuiCol_Text] = { 0.90f, 0.92f, 0.93f, 1 };
    c[ImGuiCol_TextDisabled] = kMuted;
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = { 0.11f, 0.13f, 0.15f, 1 };
    c[ImGuiCol_FrameBg] = { 0.14f, 0.163f, 0.185f, 1 };
    c[ImGuiCol_FrameBgHovered] = { 0.18f, 0.21f, 0.24f, 1 };
    c[ImGuiCol_FrameBgActive] = { 0.20f, 0.24f, 0.27f, 1 };
    c[ImGuiCol_Button] = { 0.17f, 0.23f, 0.28f, 1 };
    c[ImGuiCol_ButtonHovered] = { 0.22f, 0.31f, 0.38f, 1 };
    c[ImGuiCol_ButtonActive] = { 0.26f, 0.38f, 0.46f, 1 };
    c[ImGuiCol_Header] = { 0.17f, 0.25f, 0.31f, 1 };
    c[ImGuiCol_HeaderHovered] = { 0.16f, 0.21f, 0.25f, 1 };
    c[ImGuiCol_HeaderActive] = { 0.20f, 0.30f, 0.37f, 1 };
    c[ImGuiCol_Tab] = { 0.11f, 0.13f, 0.15f, 1 };
    c[ImGuiCol_TabHovered] = { 0.22f, 0.31f, 0.38f, 1 };
    c[ImGuiCol_TabSelected] = { 0.18f, 0.26f, 0.32f, 1 };
    c[ImGuiCol_TabSelectedOverline] = kLink;
    c[ImGuiCol_TableHeaderBg] = { 0.125f, 0.145f, 0.165f, 1 };
    c[ImGuiCol_TableRowBgAlt] = { 1, 1, 1, 0.018f };
    c[ImGuiCol_CheckMark] = c[ImGuiCol_PlotLines] = c[ImGuiCol_PlotHistogram] = kLink;
    style.ScaleAllSizes(scale);
    ImGui::GetStyle() = style;
}

void Inspector::CheckInis()
{
    inis_ = game_.ReadInis();
    report_ = fo4::CheckInis(inis_, data_->settings, [this](const SettingInfo& s) { return game_.LiveValue(s); });
    selectedFinding_ = -1;
}

void Inspector::SelectSetting(const std::string& key)
{
    for (size_t i = 0; i < report_.findings.size(); ++i)
        if (EqualNoCase(report_.findings[i].key, key))
            selectedFinding_ = static_cast<int>(i);
}

void Inspector::Search(const std::string& text) { std::snprintf(search_, sizeof search_, "%s", text.c_str()); }

void Inspector::Open(uint32_t f)
{
    if (f == current_)
        return;
    if (current_ != FunctionDatabase::npos)
        back_.push_back(current_);
    forward_.clear();
    current_ = f;
    functionStatus_.clear();
}

void Inspector::ToggleWatch(uint32_t f)
{
    functionStatus_.clear();
    if (Watching(f)) {
        game_.StopWatch(f);
        rates_.erase(f);
        std::erase_if(samples_, [f](const WatchSample& s) { return s.function == f; });
    } else if (game_.StartWatch(data_->functions, f, functionStatus_)) {
        rates_[f] = {};
        functionStatus_ = "Counting. See the Call counters tab.";
    }
}

void Inspector::UpdateRates(uint64_t frame, double seconds)
{
    if (rates_.empty())
        return;
    samples_ = game_.Watches(data_->functions);
    for (const WatchSample& s : samples_) {
        const auto it = rates_.find(s.function);
        if (it == rates_.end())
            continue;
        Rate& r = it->second;
        if (r.time == 0) {
            r.calls = s.calls, r.frame = frame, r.time = seconds;
        } else if (seconds - r.time >= 0.25) {
            const float calls = static_cast<float>(s.calls - r.calls);
            r.perSecond = calls / static_cast<float>(seconds - r.time);
            r.perFrame = frame > r.frame ? calls / static_cast<float>(frame - r.frame) : 0;
            r.calls = s.calls, r.frame = frame, r.time = seconds;
            r.history.push_back(r.perFrame);
            if (r.history.size() > 120)
                r.history.pop_front();
        }
    }
}

bool Inspector::FunctionLink(uint32_t f, const char* id)
{
    const std::string name = data_->functions.Name(f);
    ImGui::PushID(id);
    ImGui::PushID(static_cast<int>(f));
    ImGui::PushStyleColor(ImGuiCol_Text, data_->functions.Named(f) ? kLink : kMuted);
    const bool clicked = ImGui::Selectable(Short(name).c_str(), false, ImGuiSelectableFlags_None);
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered() && ImGui::BeginTooltip()) {
        ImGui::PushTextWrapPos(Em(40));
        Text(name);
        ImGui::PopTextWrapPos();
        Muted(Address(data_->functions.Offset(f)) + ", " + Number(data_->functions.Size(f)) + " bytes");
        ImGui::EndTooltip();
    }
    ImGui::PopID();
    ImGui::PopID();
    if (clicked) {
        Open(f);
        wanted_ = TabFunctions;
    }
    return clicked;
}

void Inspector::Draw(bool& open, uint64_t frame, double seconds)
{
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize({ screen.x * 0.80f, screen.y * 0.82f }, ImGuiCond_Once);
    ImGui::SetNextWindowPos({ screen.x * 0.10f, screen.y * 0.08f }, ImGuiCond_Once);
    ImGui::SetNextWindowSizeConstraints({ Em(38), Em(20) }, { screen.x, screen.y });
    if (!ImGui::Begin("Fallout 4 Engine Inspector", &open, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }

    if (loading_.valid() && loading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        data_ = loading_.get();
        if (data_->error.empty()) {
            game_.LearnSettings(data_->settings);
            CheckInis();
            ready_ = true;
        }
    }
    if (scan_.valid() && scan_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        patches_ = scan_.get();
        scanned_ = true;
        std::map<std::string, int> count;
        for (const CodePatch& p : patches_)
            ++count[p.owner];
        owners_.assign(count.begin(), count.end());
        std::stable_sort(owners_.begin(), owners_.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        if (!count.contains(owner_))
            owner_.clear();
    }

    if (!data_) {
        Text("Loading the function list...");
    } else if (!data_->error.empty()) {
        Wrapped(data_->error);
        Wrapped("Reinstall the mod and keep its files together in Data\\F4SE\\Plugins.");
    } else {
        UpdateRates(frame, seconds);
        if (ImGui::BeginTabBar("tabs")) {
            const std::string counters = rates_.empty() ? "Call counters###w" : "Call counters (" + std::to_string(rates_.size()) + ")###w";
            const struct { const char* label; Tab tab; void (Inspector::*draw)(); } tabs[] = {
                { "INI checker", TabInis, &Inspector::DrawInis },
                { "Functions", TabFunctions, &Inspector::DrawFunctions },
                { counters.c_str(), TabWatches, &Inspector::DrawWatches },
                { "Changed by mods", TabPatches, &Inspector::DrawPatches },
                { "Help", TabHelp, &Inspector::DrawHelp },
            };
            const Tab wanted = wanted_;
            for (const auto& t : tabs) {
                if (ImGui::BeginTabItem(t.label, nullptr, wanted == t.tab ? ImGuiTabItemFlags_SetSelected : 0)) {
                    if (wanted == t.tab)
                        wanted_ = TabNone;
                    ImGui::Spacing();
                    (this->*t.draw)();
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
}

void Inspector::DrawInis()
{
    const Verdict order[] = { Verdict::Problem, Verdict::NoEffect, Verdict::Unknown, Verdict::Works };
    for (const Verdict v : order) {
        bool& on = showVerdict_[static_cast<int>(v)];
        ImGui::PushStyleColor(ImGuiCol_Text, on ? ColorOf(v) : kMuted);
        ImGui::Checkbox((std::string(VerdictName(v)) + "  " + std::to_string(report_.Count(v))).c_str(), &on);
        ImGui::PopStyleColor();
        ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(Em(12));
    ImGui::InputTextWithHint("##filter", "Filter by name", iniFilter_, sizeof iniFilter_);
    ImGui::SameLine();
    if (ImGui::Button("Check again")) {
        CheckInis();
        status_ = "Checked again.";
    }
    ImGui::SameLine();
    if (ImGui::Button("Save report")) {
        const std::string path = game_.SaveText("EngineInspector_report.txt", FormatReport(report_, inis_));
        status_ = path.empty() ? "The report could not be saved." : "Saved to " + path;
    }
    if (!status_.empty())
        Muted(status_);

    if (!report_.problems.empty() && ImGui::CollapsingHeader((std::to_string(report_.problems.size()) + (report_.problems.size() == 1 ? " file problem" : " file problems") + "###problems").c_str()))
        for (const auto& [source, p] : report_.problems)
            Wrapped(inis_[source].file.name + " line " + std::to_string(p.line) + ": " + p.text);

    std::vector<int> rows;
    for (const Verdict v : order)
        for (size_t i = 0; i < report_.findings.size(); ++i) {
            const Finding& f = report_.findings[i];
            if (f.verdict == v && showVerdict_[static_cast<int>(v)] && Contains(f.key + " " + f.section, iniFilter_))
                rows.push_back(static_cast<int>(i));
        }

    const bool details = selectedFinding_ >= 0 && selectedFinding_ < static_cast<int>(report_.findings.size());
    const float detailHeight = details ? Em(10.5f) : 0;
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerH;
    if (ImGui::BeginTable("inis", 6, flags, { 0, -detailHeight - (details ? ImGui::GetStyle().ItemSpacing.y : 0) })) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Result", ImGuiTableColumnFlags_WidthFixed, Em(5.2f));
        ImGui::TableSetupColumn("Setting", ImGuiTableColumnFlags_WidthStretch, 3.2f);
        ImGui::TableSetupColumn("In the file", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("In game now", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("Why", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Where", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()));
        while (clipper.Step())
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                const int index = rows[static_cast<size_t>(r)];
                const Finding& f = report_.findings[static_cast<size_t>(index)];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushStyleColor(ImGuiCol_Text, ColorOf(f.verdict));
                ImGui::PushID(index);
                if (ImGui::Selectable(VerdictName(f.verdict), index == selectedFinding_, ImGuiSelectableFlags_SpanAllColumns))
                    selectedFinding_ = index == selectedFinding_ ? -1 : index;
                ImGui::PopID();
                ImGui::PopStyleColor();
                ImGui::TableNextColumn();
                Text(f.key);
                ImGui::TableNextColumn();
                Text(f.value);
                ImGui::TableNextColumn();
                f.live.empty() ? Muted("-") : Text(f.live);
                ImGui::TableNextColumn();
                Text(f.headline);
                ImGui::TableNextColumn();
                Muted(inis_[f.source].file.name + ":" + std::to_string(f.line));
            }
        ImGui::EndTable();
    }
    if (details) {
        ImGui::BeginChild("details", { 0, 0 }, ImGuiChildFlags_Borders);
        DrawFinding(report_.findings[static_cast<size_t>(selectedFinding_)]);
        ImGui::EndChild();
    }
}

void Inspector::DrawFinding(const Finding& f)
{
    Text("[" + f.section + "]  " + f.key + " = " + f.value);
    ImGui::PushStyleColor(ImGuiCol_Text, ColorOf(f.verdict));
    Text(f.headline);
    ImGui::PopStyleColor();
    Wrapped(f.detail);
    if (!f.setting)
        return;
    std::string facts = f.setting->prefs ? "Loaded from Fallout4.ini, then Fallout4Prefs.ini."
                                         : "Loaded from Fallout4.ini, then Fallout4Custom.ini, then each plugin's INI.";
    if (!f.setting->defaultValue.empty())
        facts += " Built-in value: " + f.setting->defaultValue + ".";
    Muted(facts);
    if (!f.setting->readers.empty()) {
        Muted("Read by:");
        ImGui::Indent();
        for (const uint32_t offset : f.setting->readers) {
            const uint32_t reader = data_->functions.Find(offset);
            if (reader != FunctionDatabase::npos)
                FunctionLink(reader, "reader");
        }
        ImGui::Unindent();
    }
}

void Inspector::DrawFunctions()
{
    const FunctionDatabase& db = data_->functions;
    ImGui::BeginChild("search", { ImGui::GetContentRegionAvail().x * 0.38f, 0 }, ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##search", "Name or address, e.g. Actor Kill", search_, sizeof search_);
    if (searched_ != search_) {
        searched_ = search_;
        results_ = db.Search(searched_, 500, &resultCount_);
    }
    if (searched_.empty())
        Muted(Number(db.Count()) + " functions");
    else if (resultCount_ > results_.size())
        Muted("Best " + Number(results_.size()) + " of " + Number(resultCount_));
    else
        Muted(resultCount_ == 1 ? "1 match" : Number(resultCount_) + " matches");
    ImGui::BeginChild("results");
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(results_.size()));
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            FunctionLink(results_[static_cast<size_t>(i)], "result");
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("function", { 0, 0 }, ImGuiChildFlags_Borders);
    if (current_ == FunctionDatabase::npos) {
        Wrapped("Search for one of the game's functions, then pick it to see where it is, what it uses and what uses it.");
        Muted("Try: PlayerCharacter Update, Pipboy, Workshop, 0x140D38E60");
    } else {
        DrawFunction(current_);
    }
    ImGui::EndChild();
}

void Inspector::DrawFunction(uint32_t f)
{
    const FunctionDatabase& db = data_->functions;
    const auto step = [this](std::vector<uint32_t>& from, std::vector<uint32_t>& to) {
        to.push_back(current_);
        current_ = from.back();
        from.pop_back();
        functionStatus_.clear();
    };
    ImGui::BeginDisabled(back_.empty());
    if (ImGui::Button("< Back"))
        step(back_, forward_);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(forward_.empty());
    if (ImGui::Button("Forward >"))
        step(forward_, back_);
    ImGui::EndDisabled();
    f = current_;

    Wrapped(db.Name(f));
    if (!db.Named(f))
        Muted("Nobody has named this function yet.");
    Muted(Address(db.Offset(f)) + "   offset 0x" + Address(db.Offset(f)).substr(4) + "   " + Number(db.Size(f)) + " bytes");

    if (ImGui::Button(Watching(f) ? "Stop counting" : "Count calls"))
        ToggleWatch(f);
    ImGui::SameLine();
    if (ImGui::Button("Copy address"))
        ImGui::SetClipboardText(Address(db.Offset(f)).c_str()), functionStatus_ = "Address copied.";
    ImGui::SameLine();
    if (ImGui::Button("Copy source link"))
        ImGui::SetClipboardText(db.SourceUrl(f).c_str()), functionStatus_ = "Link copied. It opens this function in the decompilation on GitHub.";
    if (!functionStatus_.empty())
        Muted(functionStatus_);
    if (scanned_)
        for (const CodePatch& p : patches_)
            if (p.function == f) {
                ImGui::PushStyleColor(ImGuiCol_Text, kBad);
                Text((p.whole ? "Replaced by " : "Partly changed by ") + p.owner);
                ImGui::PopStyleColor();
                break;
            }
    ImGui::Spacing();
    const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
    ImGui::BeginChild("usedby", { width, 0 });
    DrawFunctionList("Used by", "I found nothing that calls it directly. It may be called through a class's function table.", db.UsedBy(f));
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("uses", { 0, 0 });
    DrawFunctionList("Uses", "It doesn't use any other function.", db.Uses(f));
    ImGui::EndChild();
}

void Inspector::DrawFunctionList(const char* title, const char* empty, std::span<const uint32_t> list)
{
    ImGui::SeparatorText((std::string(title) + " (" + Number(list.size()) + ")").c_str());
    if (list.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
        Wrapped(empty);
        ImGui::PopStyleColor();
        return;
    }
    ImGui::BeginChild(title);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(list.size()));
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            FunctionLink(list[static_cast<size_t>(i)], title);
    ImGui::EndChild();
}

void Inspector::DrawWatches()
{
    if (rates_.empty()) {
        Wrapped("Nothing is being counted. Open a function in the Functions tab and press \"Count calls\".");
        Wrapped("You'll see how often the game runs it and what called it last. Save your game first: counting changes "
                "the game's code while it runs, and a few functions may not cope with that.");
        return;
    }
    uint32_t stop = FunctionDatabase::npos;
    if (ImGui::BeginTable("watches", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Function", ImGuiTableColumnFlags_WidthStretch, 3);
        ImGui::TableSetupColumn("Per frame", ImGuiTableColumnFlags_WidthStretch, 1);
        ImGui::TableSetupColumn("Per second", ImGuiTableColumnFlags_WidthStretch, 1);
        ImGui::TableSetupColumn("Last 30 seconds, per frame", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableSetupColumn("Last called by", ImGuiTableColumnFlags_WidthStretch, 2.4f);
        ImGui::TableSetupColumn("##stop", ImGuiTableColumnFlags_WidthFixed, Em(3.6f));
        ImGui::TableHeadersRow();
        for (const WatchSample& s : samples_) {
            const auto it = rates_.find(s.function);
            if (it == rates_.end())
                continue;
            const Rate& r = it->second;
            ImGui::PushID(static_cast<int>(s.function));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            FunctionLink(s.function, "watch");
            ImGui::TableNextColumn();
            ImGui::Text(r.perFrame < 10 ? "%.2f" : "%.0f", r.perFrame);
            ImGui::TableNextColumn();
            Text(Number(static_cast<uint64_t>(r.perSecond + 0.5f)));
            ImGui::TableNextColumn();
            const std::vector<float> history(r.history.begin(), r.history.end());
            ImGui::PlotLines("##h", history.data(), static_cast<int>(history.size()), 0, nullptr, 0, FLT_MAX, { -FLT_MIN, Em(1.6f) });
            ImGui::TableNextColumn();
            if (s.lastCaller != FunctionDatabase::npos)
                FunctionLink(s.lastCaller, "caller");
            else
                Muted(!s.lastCallerModule.empty() ? s.lastCallerModule : s.calls ? "Unknown" : "Not called yet");
            ImGui::TableNextColumn();
            if (ImGui::Button("Stop"))
                stop = s.function;
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (stop != FunctionDatabase::npos)
        ToggleWatch(stop);
}

void Inspector::ScanPatches()
{
    if (scan_.valid() || !data_)
        return;
    scanProgress_ = 0;
    scan_ = std::async(std::launch::async, [this] { return game_.FindPatches(data_->functions, scanProgress_); });
}

void Inspector::DrawPatches()
{
    const FunctionDatabase& db = data_->functions;
    if (scan_.valid()) {
        Text("Reading the game's code...");
        ImGui::ProgressBar(static_cast<float>(scanProgress_) / static_cast<float>(db.Count()), { Em(24), 0 });
        return;
    }
    if (ImGui::Button(scanned_ ? "Scan again" : "Scan the game's code"))
        ScanPatches();
    if (!scanned_) {
        Wrapped("This finds every place where a mod's DLL has replaced one of the game's functions or a call inside one. "
                "It only reads memory, and helps when two mods don't get along.");
        return;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(Em(14));
    ImGui::InputTextWithHint("##filter", "Filter by function", patchFilter_, sizeof patchFilter_);
    ImGui::SameLine();
    if (ImGui::Button("Save list")) {
        std::string text = "address\ttype\tby\tfunction\n";
        for (const CodePatch& p : patches_)
            text += Address(p.offset) + (p.whole ? "\tfunction\t" : "\tcall\t") + p.owner + "\t" + db.Name(p.function) + "\n";
        const std::string path = game_.SaveText("EngineInspector_changed_by_mods.txt", text);
        status_ = path.empty() ? "The list could not be saved." : "Saved to " + path;
    }
    Muted(patches_.empty() ? "No changes found." : Number(patches_.size()) + " changes by " + Number(owners_.size()) +
          (owners_.size() == 1 ? " source. " : " sources. ") + "Mods that swap a class's function table don't show up here.");
    if (patches_.empty())
        return;

    ImGui::BeginChild("owners", { Em(15), 0 }, ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    if (ImGui::Selectable("All", owner_.empty()))
        owner_.clear();
    for (const auto& [name, count] : owners_)
        if (ImGui::Selectable((name + "  " + std::to_string(count)).c_str(), owner_ == name))
            owner_ = name;
    ImGui::EndChild();
    ImGui::SameLine();
    std::vector<const CodePatch*> rows;
    for (const CodePatch& p : patches_)
        if ((owner_.empty() || p.owner == owner_) && Contains(db.Name(p.function), patchFilter_))
            rows.push_back(&p);
    if (ImGui::BeginTable("patches", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Game function", ImGuiTableColumnFlags_WidthStretch, 3);
        ImGui::TableSetupColumn("What changed", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn("By", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("Address", ImGuiTableColumnFlags_WidthFixed, Em(7));
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()));
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const CodePatch& p = *rows[static_cast<size_t>(i)];
                ImGui::PushID(static_cast<int>(p.offset));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                FunctionLink(p.function, "patch");
                ImGui::TableNextColumn();
                Text(p.whole ? "Whole function" : "A call inside it");
                ImGui::TableNextColumn();
                Text(p.owner);
                ImGui::TableNextColumn();
                Muted(Address(p.offset));
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
}

void Inspector::DrawHelp()
{
    ImGui::BeginChild("help");
    ImGui::SeparatorText("INI checker");
    Wrapped("Works: the game reads the line and uses it. No effect: the line does nothing, and you can delete it. "
            "Problem: the line does something other than it says. Click a line for the reason.");
    Wrapped("Your INI files are only read, never changed.");
    ImGui::SeparatorText("How the game loads its INI files");
    Wrapped("Most settings come from Fallout4.ini, then Fallout4Custom.ini, then the INI of each active plugin. Some "
            "belong to a second group that comes from Fallout4.ini, then Fallout4Prefs.ini. A setting in the other "
            "group's file is ignored. Later files win.");
    ImGui::SeparatorText("Call counters");
    Wrapped("Counting puts a small jump at the start of a function. Save first, count a few functions at a time, and "
            "stop when you're done. Nothing is kept after you quit the game.");
    ImGui::SeparatorText("Where this comes from");
    Wrapped("Names, addresses and links between functions come from the community's Fallout 4 decompilation, for game "
            "version 1.10.163. \"Never used\" means no code there refers to the setting. A setting that is only "
            "reached in an indirect way could be missed.");
    ImGui::Spacing();
    if (ImGui::Button("Save the game's full settings list")) {
        std::string text = "offset\tcollection\tkey\tvalue now\n";
        char offset[16];
        for (const SettingInfo& s : data_->settings.All()) {
            std::snprintf(offset, sizeof offset, "%X", s.offset);
            text += std::string(offset) + (s.prefs ? "\tprefs\t" : "\tini\t") + s.key + "\t" + game_.LiveValue(s).value_or("") + "\n";
        }
        const std::string path = game_.SaveText("EngineInspector_settings.txt", text);
        status_ = path.empty() ? "The list could not be saved." : "Saved to " + path;
    }
    if (!status_.empty())
        Muted(status_);
    ImGui::EndChild();
}

}  // namespace fo4
