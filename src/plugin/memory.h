#pragma once
#include <cstdint>
#include <string>

namespace fo4 {

bool ReadMemory(uint64_t address, void* out, size_t size);          // false instead of a crash
bool ReadText(uint64_t address, std::string& out, size_t limit);    // a zero-terminated string
bool WriteMemory(uint64_t address, const void* from, size_t size);
template <class T>
bool Read(uint64_t address, T& out) { return ReadMemory(address, &out, sizeof out); }

// The DLL that code outside the game leads to, following the small jumps that hooking libraries leave in between.
// Empty when the address isn't runnable code or leads back into the exe.
std::string OwnerOfCode(uint64_t address, uint64_t exe, uint64_t exeSize);
std::string ModuleAt(uint64_t address);                             // file name, or empty

}  // namespace fo4
