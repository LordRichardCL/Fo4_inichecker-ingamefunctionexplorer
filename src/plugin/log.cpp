#include "log.h"

#include <cstdio>
#include <mutex>
#include <share.h>

namespace fo4 {

static std::mutex g_lock;
static FILE* g_file;

void OpenLog(const std::string& path)
{
    std::scoped_lock hold(g_lock);
    if (!g_file)
        g_file = _fsopen(path.c_str(), "w", _SH_DENYWR);   // others may read it while the game runs
}

void Log(const std::string& text)
{
    std::scoped_lock hold(g_lock);
    if (!g_file)
        return;
    std::fputs((text + "\n").c_str(), g_file);
    std::fflush(g_file);
}

}  // namespace fo4
