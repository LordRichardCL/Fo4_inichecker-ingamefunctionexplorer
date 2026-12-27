#include "code_scan.h"

#include <cstring>

#include "hde64.h"

namespace fo4 {

template <class T>
static T ReadAs(const uint8_t* p)
{
    T value;
    std::memcpy(&value, p, sizeof value);
    return value;
}

bool DecodeJump(const uint8_t* code, uint64_t address, uint64_t& target, uint64_t& slot)
{
    target = slot = 0;
    if (code[0] == 0xE9) {                                             // jmp rel32
        target = address + 5 + ReadAs<int32_t>(code + 1);
        return true;
    }
    if (code[0] == 0xFF && code[1] == 0x25) {                          // jmp [rip+disp32]
        slot = address + 6 + ReadAs<int32_t>(code + 2);
        return true;
    }
    if (code[0] == 0x48 && code[1] == 0xB8 && code[10] == 0xFF && code[11] == 0xE0) {   // mov rax, imm64; jmp rax
        target = ReadAs<uint64_t>(code + 2);
        return true;
    }
    return false;
}

std::vector<CodePatch> FindPatches(const uint8_t* image, uint64_t imageSize, uint64_t address,
                                   const FunctionDatabase& functions, const OwnerOf& owner,
                                   std::atomic<uint32_t>* progress)
{
    std::vector<CodePatch> found;
    const auto inside = [&](uint64_t a) { return a >= address && a < address + imageSize; };

    for (uint32_t f = 0; f < functions.Count(); ++f) {
        if (progress)
            progress->store(f, std::memory_order_relaxed);
        const uint32_t start = functions.Offset(f), size = functions.Size(f);
        if (uint64_t(start) + size + 16 > imageSize)
            continue;
        for (uint32_t at = 0; at < size;) {
            const uint8_t* code = image + start + at;
            const uint64_t here = address + start + at;
            uint64_t target = 0, slot = 0;
            uint32_t length = 0;

            if ((code[0] == 0xE8 || code[0] == 0xE9) && at + 5 <= size) {
                target = here + 5 + ReadAs<int32_t>(code + 1);
                length = 5;
            } else if (code[0] == 0xFF && (code[1] == 0x25 || code[1] == 0x15) && at + 6 <= size) {
                // Normal code jumps through the exe's import table. A patch keeps its target beside the jump, or
                // outside the exe.
                slot = here + 6 + ReadAs<int32_t>(code + 2);
                if (slot >= here && slot + 8 <= here + 16 && inside(slot + 7))
                    target = ReadAs<uint64_t>(image + (slot - address));
                length = 6;
            } else if (at == 0 && size >= 12 && DecodeJump(code, here, target, slot)) {
                length = 12;
            } else {
                hde64s instruction;
                length = hde64_disasm(code, &instruction);
                if (length == 0 || (instruction.flags & F_ERROR))
                    break;                                             // data, or an instruction the decoder doesn't know
            }

            if (target && !inside(target)) {
                std::string name = owner(target);
                if (!name.empty()) {
                    found.push_back({ f, start + at, at == 0 && code[0] != 0xE8 && !(code[0] == 0xFF && code[1] == 0x15),
                                      std::move(name) });
                    if (found.back().whole)
                        break;                                         // the rest no longer runs from here
                }
            }
            at += length;
        }
    }
    if (progress)
        progress->store(functions.Count(), std::memory_order_relaxed);
    return found;
}

bool CanDetour(const uint8_t* code, uint32_t size, std::string& reason)
{
    if (size < 5) {
        reason = "This function is too small to count.";
        return false;
    }
    uint32_t moved = 0;
    bool first = true;
    for (uint32_t at = 0; at < size;) {
        hde64s i;
        const uint32_t length = hde64_disasm(code + at, &i);
        if (length == 0 || (i.flags & F_ERROR)) {
            if (at < 5) {
                reason = "The start of this function can't be decoded safely.";
                return false;
            }
            break;
        }
        if (moved < 5) {
            moved += length;
            first = false;
        }
        // A jump back into the bytes that get replaced would land in the middle of the new jump.
        const bool shortJump = i.opcode == 0xEB || (i.opcode & 0xF0) == 0x70 || (i.opcode & 0xFC) == 0xE0;
        const bool nearJump = i.opcode == 0xE9 || (i.opcode == 0x0F && (i.opcode2 & 0xF0) == 0x80);
        if (shortJump || nearJump) {
            const int64_t offset = shortJump ? static_cast<int8_t>(i.imm.imm8) : static_cast<int32_t>(i.imm.imm32);
            const int64_t target = static_cast<int64_t>(at) + length + offset;
            if (target > 0 && target < 16) {
                reason = "This function loops back into its own first bytes, so counting it could crash the game.";
                return false;
            }
        }
        at += length;
    }
    if (first || moved < 5) {
        reason = "This function is too small to count.";
        return false;
    }
    return true;
}

}  // namespace fo4
