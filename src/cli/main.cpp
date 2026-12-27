// inicheck: checks Fallout 4's INI files without starting the game.
#include "../core/ini_check.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace fs = std::filesystem;
using namespace fo4;

static fs::path DefaultFolder()
{
#ifdef _WIN32
    wchar_t path[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, path)))
        return fs::path(path) / "My Games" / "Fallout4";
#endif
    return fs::current_path();
}

static int Usage()
{
    std::puts("inicheck [folder] [--data <Fallout 4\\Data>] [--out report.txt]\n\n"
              "Checks Fallout4.ini, Fallout4Custom.ini and Fallout4Prefs.ini and says which lines do anything.\n"
              "  folder   where the INI files are. Default: Documents\\My Games\\Fallout4\n"
              "  --data   also check the INI files that mods put in the game's Data folder\n"
              "  --out    write the report to a file instead of the screen\n\n"
              "The list of settings is from game version 1.10.163. Nothing is changed.");
    return 2;
}

int main(int argc, char** argv)
{
    fs::path folder, data, out;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if ((arg == "--data" || arg == "--out") && i + 1 < argc)
            (arg == "--data" ? data : out) = argv[++i];
        else if (arg.starts_with("-") || !folder.empty())
            return Usage();
        else
            folder = arg;
    }
    if (folder.empty())
        folder = DefaultFolder();

    SettingDatabase settings;
    const fs::path here = fs::path(argv[0]).parent_path();
    bool loaded = false;
    for (const fs::path& p : { here / "fo4_settings.tsv", here / "Data/F4SE/Plugins/EngineInspector/fo4_settings.tsv",
                               here / "EngineInspector/fo4_settings.tsv", fs::path("data/fo4_settings.tsv") })
        loaded = loaded || settings.Load(p.string());
    if (!loaded) {
        std::puts("fo4_settings.tsv was not found. Keep it in the same folder as inicheck.");
        return 1;
    }

    std::vector<IniSource> sources;
    const auto add = [&sources](const fs::path& path, IniRole role) {
        std::error_code error;
        if (fs::exists(path, error))
            sources.push_back({ LoadIni(path.filename().string(), path.string()), role });
    };
    add(folder / "Fallout4.ini", IniRole::Main);
    add(folder / "Fallout4Custom.ini", IniRole::Custom);
    add(folder / "Fallout4Prefs.ini", IniRole::Prefs);
    if (sources.empty()) {
        std::printf("There are no Fallout 4 INI files in %s\n", folder.string().c_str());
        return 1;
    }
    if (!data.empty()) {
        std::vector<fs::path> plugins;
        std::error_code error;
        for (const auto& item : fs::directory_iterator(data, error)) {
            if (!EqualNoCase(item.path().extension().string(), ".ini"))
                continue;
            for (const char* type : { ".esp", ".esm", ".esl" })
                if (fs::exists(fs::path(item.path()).replace_extension(type), error)) {
                    plugins.push_back(item.path());
                    break;
                }
        }
        std::sort(plugins.begin(), plugins.end());
        for (const fs::path& p : plugins)
            add(p, IniRole::Plugin);
    }

    const std::string text = FormatReport(CheckInis(sources, settings), sources);
    if (out.empty())
        std::fputs(text.c_str(), stdout);
    else if (!(std::ofstream(out, std::ios::binary) << text)) {
        std::printf("Can't write %s\n", out.string().c_str());
        return 1;
    }
    return 0;
}
