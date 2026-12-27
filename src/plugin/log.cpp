#include "log.h"

#include <cstdio>
#include <mutex>
#include <share.h>

namespace fo4 {

static std::mutex g_lock;
static std::string g_all;
static FILE* g_file;

static void Write(const std::string& text)
{
    std::fputs(text.c_str(), g_file);
    std::fflush(g_file);
}

void OpenLog(const std::string& path)
{
    std::scoped_lock hold(g_lock);
    if (g_file)
        return;
    if (const size_t end = path.rfind(".log"); end != std::string::npos) {   // keep the one of the last session
        const std::string previous = path.substr(0, end) + "_previous.log";
        std::remove(previous.c_str());
        std::rename(path.c_str(), previous.c_str());
    }
    g_file = _fsopen(path.c_str(), "w", _SH_DENYWR);   // others may read it while the game runs
    if (g_file)
        Write(g_all);
}

void Log(const std::string& text)
{
    std::scoped_lock hold(g_lock);
    if (g_all.size() < 65536)
        g_all += text + "\n";
    if (g_file)
        Write(text + "\n");
}

std::string LogText()
{
    std::scoped_lock hold(g_lock);
    return g_all;
}

}  // namespace fo4
