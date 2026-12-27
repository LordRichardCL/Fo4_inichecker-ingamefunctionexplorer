#include "call_counter.h"

#include "../core/code_scan.h"
#include "memory.h"

#include <windows.h>
#include <MinHook.h>

#include <cstring>

namespace fo4 {

static constexpr size_t kStub = 32, kCodeBytes = 0x10000;   // data starts in the next 64 KB, away from the code

int CallCounters::Find(uint64_t function) const
{
    for (int i = 0; i < kMaximum; ++i)
        if (slots_[i].function == function)
            return i;
    return -1;
}

bool CallCounters::Start(uint64_t function, uint32_t size, std::string& error)
{
    int slot = Find(function);
    if (slot < 0) {
        uint8_t bytes[4096 + 16];
        const uint32_t readable = size < 4096 ? size : 4096;
        if (!ReadMemory(function, bytes, readable + 16)) {
            error = "This function can't be read.";
            return false;
        }
        if (!CanDetour(bytes, readable, error))
            return false;
        slot = Find(0);
        if (slot < 0) {
            error = "You can count up to 64 functions in one session.";
            return false;
        }
        const MH_STATUS ready = MH_Initialize();
        if (ready != MH_OK && ready != MH_ERROR_ALREADY_INITIALIZED) {
            error = MH_StatusToString(ready);
            return false;
        }
        if (!code_) {
            code_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, kCodeBytes * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
            if (!code_) {
                error = "Out of memory.";
                return false;
            }
            data_ = reinterpret_cast<Data*>(code_ + kCodeBytes);
        }

        uint8_t* stub = code_ + slot * kStub;
        Data* data = &data_[slot];
        uint8_t code[kStub];
        std::memset(code, 0xCC, sizeof code);
        int at = 0;
        const auto put = [&](std::initializer_list<uint8_t> b) { for (const uint8_t x : b) code[at++] = x; };
        const auto relative = [&](const volatile void* to) {
            const int32_t offset = static_cast<int32_t>(reinterpret_cast<const volatile uint8_t*>(to) - (stub + at + 4));
            std::memcpy(code + at, &offset, 4);
            at += 4;
        };
        put({ 0x50 });                                              // push rax
        put({ 0x48, 0x8B, 0x44, 0x24, 0x08 });                      // mov rax, [rsp+8]
        put({ 0x48, 0x89, 0x05 }), relative(&data->lastReturn);     // mov [lastReturn], rax
        put({ 0x58 });                                              // pop rax
        put({ 0xF0, 0x48, 0xFF, 0x05 }), relative(&data->calls);    // lock inc qword [calls]
        put({ 0xFF, 0x25 }), relative(&data->original);             // jmp [original]

        DWORD old;
        VirtualProtect(code_, kCodeBytes, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy(stub, code, sizeof code);
        VirtualProtect(code_, kCodeBytes, PAGE_EXECUTE_READ, &old);
        FlushInstructionCache(GetCurrentProcess(), stub, sizeof code);

        const MH_STATUS made = MH_CreateHook(reinterpret_cast<void*>(function), stub, &data->original);
        if (made != MH_OK) {
            error = std::string("This function can't be counted (") + MH_StatusToString(made) + ").";
            return false;
        }
        slots_[slot].function = function;
    }
    if (slots_[slot].on)
        return true;
    slots_[slot].base = data_[slot].calls;
    const MH_STATUS on = MH_EnableHook(reinterpret_cast<void*>(function));
    if (on != MH_OK) {
        error = std::string("Counting could not start (") + MH_StatusToString(on) + ").";
        return false;
    }
    slots_[slot].on = true;
    return true;
}

void CallCounters::Stop(uint64_t function)
{
    // The stub and the hook stay in memory: another thread may still be passing through them.
    if (const int slot = Find(function); function && slot >= 0 && slots_[slot].on) {
        MH_DisableHook(reinterpret_cast<void*>(function));
        slots_[slot].on = false;
    }
}

bool CallCounters::Sample(uint64_t function, uint64_t& calls, uint64_t& lastReturn) const
{
    const int slot = Find(function);
    if (!function || slot < 0 || !slots_[slot].on)
        return false;
    calls = data_[slot].calls - slots_[slot].base;
    lastReturn = calls ? data_[slot].lastReturn : 0;
    return true;
}

}  // namespace fo4
