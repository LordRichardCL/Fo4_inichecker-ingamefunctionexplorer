#pragma once
#include <string>

namespace fo4 {
void Log(const std::string& text);         // kept in memory until OpenLog
void OpenLog(const std::string& path);     // does nothing the second time
}
