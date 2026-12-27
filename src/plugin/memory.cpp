#include "memory.h"

#include "../core/code_scan.h"

#include <windows.h>

#include <cstring>

#include "hde64.h"

namespace fo4 {

bool ReadMemory(uint64_t address, void* out, size_t size)
{
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(address), size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool WriteMemory(uint64_t address, const void* from, size_t size)
{
    __try {
        std::memcpy(reinterpret_cast<void*>(address), from, size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool ReadText(uint64_t address, std::string& out, size_t limit)
{
    out.clear();
    for (char c; out.size() < limit && address && Read(address + out.size(), c); out += c)
        if (c == 0)
            return true;
    return false;
}

std::string ModuleAt(uint64_t address)
{
    HMODULE module = nullptr;
    char path[MAX_PATH];
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<const char*>(address), &module) ||
        !GetModuleFileNameA(module, path, MAX_PATH))
        return {};
    const char* name = std::strrchr(path, '\\');
    return name ? name + 1 : path;
}

static bool Runnable(uint64_t address)
{
    MEMORY_BASIC_INFORMATION info;
    constexpr DWORD kRun = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof info) && info.State == MEM_COMMIT && (info.Protect & kRun);
}

std::string OwnerOfCode(uint64_t address, uint64_t exe, uint64_t exeSize)
{
    const auto inExe = [&](uint64_t a) { return a >= exe && a < exe + exeSize; };
    for (int hop = 0; hop < 8; ++hop) {
        if (inExe(address) || !Runnable(address))
            return {};
        if (std::string module = ModuleAt(address); !module.empty())
            return module;
        // Memory that belongs to no file: a hooking library's stub. It usually just jumps on.
        uint8_t code[16];
        uint64_t target = 0, slot = 0;
        if (!Read(address, code))
            return {};
        if (!DecodeJump(code, address, target, slot) || (slot && !Read(slot, target)) || target == address)
            break;
        address = target;
    }
    // Generated code. The first DLL it mentions is almost always the one that made it.
    for (int length = 0; length < 256;) {
        uint8_t code[16];
        if (!Read(address + length, code))
            break;
        hde64s i;
        const unsigned size = hde64_disasm(code, &i);
        if (!size || (i.flags & F_ERROR))
            break;
        uint64_t mentioned = 0;
        if (i.flags & F_IMM64)
            mentioned = i.imm.imm64;
        else if ((i.opcode == 0xE8 || i.opcode == 0xE9) && (i.flags & F_IMM32))
            mentioned = address + length + size + static_cast<int32_t>(i.imm.imm32);
        else if (i.opcode == 0xFF && i.modrm_mod == 0 && i.modrm_rm == 5)
            Read(address + length + size + static_cast<int32_t>(i.disp.disp32), mentioned);
        if (mentioned && !inExe(mentioned))
            if (std::string module = ModuleAt(mentioned); !module.empty())
                return module;
        length += static_cast<int>(size);
    }
    return "(code made while running)";
}

}  // namespace fo4
