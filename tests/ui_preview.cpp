// Draws the inspector's window to image files without a graphics card, so its look can be checked anywhere.
//   ui_preview <data folder> <font.ttf> <output folder> [width height text-size]
#include "../src/ui/inspector.h"
#include "preview_link.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace fo4;

namespace {
int kWidth = 1920, kHeight = 1080;
std::vector<float> g_pixels;
unsigned char* g_font;
int g_fontWidth, g_fontHeight;

void Triangle(const ImDrawVert& a, const ImDrawVert& b, const ImDrawVert& c, const ImVec4& clip)
{
    const float area = (b.pos.x - a.pos.x) * (c.pos.y - a.pos.y) - (b.pos.y - a.pos.y) * (c.pos.x - a.pos.x);
    if (area == 0)
        return;
    const int x0 = std::max({ 0, int(clip.x), int(std::min({ a.pos.x, b.pos.x, c.pos.x })) });
    const int y0 = std::max({ 0, int(clip.y), int(std::min({ a.pos.y, b.pos.y, c.pos.y })) });
    const int x1 = std::min({ kWidth - 1, int(clip.z) - 1, int(std::max({ a.pos.x, b.pos.x, c.pos.x })) });
    const int y1 = std::min({ kHeight - 1, int(clip.w) - 1, int(std::max({ a.pos.y, b.pos.y, c.pos.y })) });
    const auto edge = [](const ImVec2& p, const ImVec2& q, float x, float y) { return (q.x - p.x) * (y - p.y) - (q.y - p.y) * (x - p.x); };
    const auto topLeft = [area](const ImVec2& p, const ImVec2& q) {
        const float dx = area > 0 ? q.x - p.x : p.x - q.x, dy = area > 0 ? q.y - p.y : p.y - q.y;
        return dy < 0 || (dy == 0 && dx > 0);
    };
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const float px = float(x) + 0.5f, py = float(y) + 0.5f;
            const float w0 = edge(b.pos, c.pos, px, py) / area, w1 = edge(c.pos, a.pos, px, py) / area, w2 = edge(a.pos, b.pos, px, py) / area;
            if (w0 < 0 || w1 < 0 || w2 < 0 || (w0 == 0 && !topLeft(b.pos, c.pos)) || (w1 == 0 && !topLeft(c.pos, a.pos)) || (w2 == 0 && !topLeft(a.pos, b.pos)))
                continue;
            const float u = (a.uv.x * w0 + b.uv.x * w1 + c.uv.x * w2) * float(g_fontWidth) - 0.5f;
            const float v = (a.uv.y * w0 + b.uv.y * w1 + c.uv.y * w2) * float(g_fontHeight) - 0.5f;
            const int iu = int(std::floor(u)), iv = int(std::floor(v));
            const float fu = u - float(iu), fv = v - float(iv);
            const auto texel = [](int s, int t) { return float(g_font[std::clamp(t, 0, g_fontHeight - 1) * g_fontWidth + std::clamp(s, 0, g_fontWidth - 1)]) / 255; };
            const float cover = (texel(iu, iv) * (1 - fu) + texel(iu + 1, iv) * fu) * (1 - fv) + (texel(iu, iv + 1) * (1 - fu) + texel(iu + 1, iv + 1) * fu) * fv;
            float* out = &g_pixels[size_t(y * kWidth + x) * 3];
            const auto channel = [&](int shift) { return float(a.col >> shift & 255) * w0 + float(b.col >> shift & 255) * w1 + float(c.col >> shift & 255) * w2; };
            const float alpha = channel(24) / 255 * cover;
            for (int k = 0; k < 3; ++k)
                out[k] = out[k] * (1 - alpha) + channel(k * 8) * alpha;
        }
}

void Save(const std::string& path)
{
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x)
            for (int k = 0; k < 3; ++k)
                g_pixels[size_t(y * kWidth + x) * 3 + size_t(k)] = float(60 + 40 * y / kHeight - 12 * k);
    const ImDrawData* data = ImGui::GetDrawData();
    for (const ImDrawList* list : data->CmdLists)
        for (const ImDrawCmd& cmd : list->CmdBuffer)
            for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
                const ImDrawIdx* index = &list->IdxBuffer[int(cmd.IdxOffset + i)];
                const ImDrawVert* vertex = &list->VtxBuffer[int(cmd.VtxOffset)];
                Triangle(vertex[index[0]], vertex[index[1]], vertex[index[2]], cmd.ClipRect);
            }
    std::vector<unsigned char> bytes(g_pixels.size());
    for (size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<unsigned char>(std::clamp(g_pixels[i] + 0.5f, 0.f, 255.f));
    if (FILE* out = std::fopen(path.c_str(), "wb")) {
        std::fprintf(out, "P6\n%d %d\n255\n", kWidth, kHeight);
        std::fwrite(bytes.data(), 1, bytes.size(), out);
        std::fclose(out);
    }
}
}  // namespace

int main(int argc, char** argv)
{
    if (argc != 4 && argc != 7)
        return 2;
    float text = 20;
    if (argc == 7) {
        kWidth = std::max(640, std::atoi(argv[4]));
        kHeight = std::max(360, std::atoi(argv[5]));
        text = static_cast<float>(std::max(8, std::atoi(argv[6])));
    }
    g_pixels.resize(size_t(kWidth) * size_t(kHeight) * 3);
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = { float(kWidth), float(kHeight) };
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.Fonts->AddFontFromFileTTF(argv[2], text);
    io.Fonts->GetTexDataAsAlpha8(&g_font, &g_fontWidth, &g_fontHeight);
    Inspector::ApplyStyle(text / 18);

    PreviewLink game(argv[1]);
    Inspector inspector(game);
    bool open = true;
    double time = 0;
    const auto frames = [&](int n) {
        for (int i = 0; i < n; ++i) {
            io.DeltaTime = 1.f / 60;
            time += 1.0 / 60;
            ++game.tick;
            ImGui::NewFrame();
            inspector.Draw(open, uint64_t(game.tick), time);
            ImGui::Render();
            if (!inspector.Ready() || inspector.Scanning())
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    while (!inspector.Ready())
        frames(1);
    const std::string out = std::string(argv[3]) + "/";
    inspector.SelectSetting("iNumHWThreads");
    frames(5);
    Save(out + "1_ini.ppm");

    FunctionDatabase db;
    std::string error;
    db.Load(std::string(argv[1]) + "/fo4_functions.bin", error);
    inspector.Search("PlayerCharacter Update");
    inspector.Open(db.Search("Main::OnIdle", 1).at(0));
    inspector.Open(db.Search("PlayerCharacter::UpdateCamera", 1).at(0));
    inspector.Show(Inspector::TabFunctions);
    frames(5);
    Save(out + "2_functions.ppm");

    std::string ignored;
    inspector.ScanPatches();
    inspector.Show(Inspector::TabPatches);
    do
        frames(1);
    while (inspector.Scanning());
    frames(5);
    Save(out + "3_patches.ppm");

    for (const char* name : { "Main::OnIdle", "TESForm::GetFormByNumericID", "MemoryManager::Allocate", "BSReadWriteLock::LockForRead" })
        inspector.Watch(db.Search(name, 1).at(0));
    inspector.Show(Inspector::TabWatches);
    frames(900);
    Save(out + "4_counters.ppm");
    inspector.ShowSetting("fUpdateBudgetMS:Papyrus");
    inspector.Show(Inspector::TabSettings);
    frames(5);
    Save(out + "6_settings.ppm");
    PerfRecording& r = game.sample;
    r.title = "2026-12-28 14:05:00";
    r.timers = 40;
    for (int i = 0; i < 9000; ++i) {
        PerfFrame f;
        f.time = i / 60.0;
        f.ms = 16.6f;
        f.cost[StFrame] = { 1.9f, 0, 1 }, f.cost[StDrawWorld] = { 5.1f, 0, 1 }, f.cost[StPresent] = { 6.2f, 0, 1 };
        f.cost[StWorkers] = { 2.6f, 0, 3 }, f.cost[StActor] = { 0, 3.8f, 24 }, f.cost[StScripts] = { 0, 0.8f, 1 }, f.cost[StMenus] = { 0.4f, 0, 1 };
        if (i % 700 == 699)
            f.ms += 48, f.cost[StWorkers].ms += 48, f.cost[StAttach] = { 0, 45, 1 };
        if (i % 1900 == 1899)
            f.ms += 31, f.cost[StPipItem] = { 31, 0, 190 };
        r.Add(f);
    }
    r.kept = true;
    fo4::SpeedTest t;                          // made up: 2.1 ms faster with god rays off
    t.setting = "bVolumetricLightingEnable:Display", t.first = "1", t.second = "0";
    t.readers = t.readersWatched = 4, t.readerCalls = 9000;
    for (int i = 0; !t.Done(); ++i) {
        PerfFrame f;
        const float noise = static_cast<float>(i * 7919 % 13) / 20;
        f.cost[StPresent] = { (t.Second() ? 7.f : 9.f) + noise, 0, 1 }, f.cost[StDrawWorld] = { t.Second() ? 3.1f : 3.2f, 0, 1 }, f.cost[StFrame] = { 1, 0, 1 };
        f.ms = f.cost[StPresent].ms + f.cost[StDrawWorld].ms + 1;
        t.Add(f);
    }
    game.tests.push_back(t);
    game.files["EngineInspector_history.tsv"] = "2026-12-28 14:05:00\t612\t58.1\t34.0\t16.7\t41\t2100\t212\t\n2026-12-28 14:31:10\t598\t59.4\t42.5\t16.7\t22\t900\t212\tfDirShadowDistance:Display 14000 > 3000\n";
    inspector.Show(Inspector::TabPerformance);
    frames(40);
    Save(out + "7_performance.ppm");
    inspector.Show(Inspector::TabTest);
    inspector.StartChecks();
    do
        frames(1);
    while (inspector.Checking());
    frames(5);
    Save(out + "8_test.ppm");
    inspector.Show(Inspector::TabHelp);
    frames(5);
    Save(out + "5_help.ppm");
    ImGui::DestroyContext();
    return 0;
}
