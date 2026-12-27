#pragma once
#include "function_db.h"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace fo4 {

// A place where the game's code was changed to run something outside Fallout4.exe.
struct CodePatch {
    uint32_t function = 0;    // index in the FunctionDatabase
    uint32_t offset = 0;      // of the changed instruction, from the start of the exe
    bool whole = false;       // true: the function itself is replaced; false: one call or jump inside it
    std::string owner;        // the DLL it leads to
};

// Says who owns an address outside the exe. Empty: not runnable code, so not a patch.
using OwnerOf = std::function<std::string(uint64_t address)>;

// image is the exe as loaded in memory; address is where it is loaded.
std::vector<CodePatch> FindPatches(const uint8_t* image, uint64_t imageSize, uint64_t address,
                                   const FunctionDatabase& functions, const OwnerOf& owner,
                                   std::atomic<uint32_t>* progress = nullptr);

// If code starts with an unconditional jump, gives its target. slot is where an indirect jump reads its target from,
// or 0; the caller must check that it can be read.
bool DecodeJump(const uint8_t* code, uint64_t address, uint64_t& target, uint64_t& slot);

// Whether a 5-byte jump can be placed at the start of a function without breaking it. Gives a reason when it can't.
bool CanDetour(const uint8_t* code, uint32_t size, std::string& reason);

}  // namespace fo4
