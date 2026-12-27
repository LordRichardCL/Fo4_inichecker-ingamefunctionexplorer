// inicheck: checks Fallout 4's INI files without starting the game.
#include "../core/ini_check.h"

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

static fs::path DefaultPlugins()
{
#ifdef _WIN32
    wchar_t path[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, path)))
        return fs::path(path) / "Fallout4" / "Plugins.txt";
#endif
    return "Plugins.txt";
}

static int Usage()
{
    std::puts("inicheck [folder] [--data <Fallout 4\\Data>] [--plugins Plugins.txt] [--out report.txt] [--clean <new folder>]\n\n"
              "Checks Fallout4.ini, Fallout4Custom.ini and Fallout4Prefs.ini and says which lines do anything.\n"
              "  folder     where the INI files are. Default: Documents\\My Games\\Fallout4\n"
              "  --data     also check the INI files that active mods put in the game's Data folder\n"
              "  --plugins  the list of active mods. Default: AppData\\Local\\Fallout4\\Plugins.txt\n"
              "  --out      write the report to a file instead of the screen\n"
              "  --clean    also write copies of your INI files there with the dead lines switched off\n\n"
              "The list of settings is from game version 1.10.163. Your own files are never changed.");
    return 2;
}

int main(int argc, char** argv)
{
    fs::path folder, data, out, clean, plugins = DefaultPlugins();
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if ((arg == "--data" || arg == "--out" || arg == "--plugins" || arg == "--clean") && i + 1 < argc)
            (arg == "--data" ? data : arg == "--out" ? out : arg == "--clean" ? clean : plugins) = argv[++i];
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
        std::string list;
        if (!ReadFile(plugins.string(), list))
            std::printf("%s can't be opened, so the INI files of mods are left out.\n", plugins.string().c_str());
        for (const std::string& name : ActivePluginInis(list))
            add(data / name, IniRole::Plugin);
    }

    const Report report = CheckInis(sources, settings);
    if (!clean.empty()) {
        std::error_code error;
        fs::create_directories(clean, error);
        if (fs::equivalent(clean, folder, error)) {
            std::puts("Choose another folder for --clean, so your own files stay as they are.");
            return 1;
        }
        for (size_t s = 0; s < sources.size(); ++s) {
            if (sources[s].role == IniRole::Plugin)
                continue;
            int removed = 0;
            const std::string copy = CleanedIni(report, sources, s, &removed);
            const fs::path path = clean / sources[s].file.name;
            if (!(std::ofstream(path, std::ios::binary) << copy)) {
                std::printf("Can't write %s\n", path.string().c_str());
                return 1;
            }
            std::printf("%s: %d lines switched off\n", path.string().c_str(), removed);
        }
    }
    const std::string text = FormatReport(report, sources);
    if (out.empty())
        std::fputs(text.c_str(), stdout);
    else if (!(std::ofstream(out, std::ios::binary) << text)) {
        std::printf("Can't write %s\n", out.string().c_str());
        return 1;
    }
    return 0;
}
