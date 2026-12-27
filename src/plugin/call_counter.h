#pragma once
#include <cstdint>
#include <string>

namespace fo4 {

// Counts how often a function runs, by placing a jump to a small stub at its start. The stub adds one, remembers the
// return address and carries on. It keeps every register, so it works for any function.
class CallCounters {
public:
    static constexpr int kMaximum = 128;
    bool Start(uint64_t function, uint32_t size, std::string& error);
    void Stop(uint64_t function);
    bool Sample(uint64_t function, uint64_t& calls, uint64_t& lastReturn) const;

    // Lets a wrapper run in place of the function. *original is what the wrapper has to call. One function can be
    // wrapped and counted at once. The change takes effect with Apply().
    bool Wrap(uint64_t function, uint32_t size, void* wrapper, void** original, std::string& error);
    void Unwrap(uint64_t function);
    bool Apply(std::string& error);

private:
    struct Slot {
        uint64_t function = 0;
        bool on = false, wrapped = false;
        void* original = nullptr;
        uint64_t base = 0;         // calls counted before the last start
    };
    struct Data {                  // written by the stubs
        volatile uint64_t calls, lastReturn;
        void* volatile next;       // the function itself, or its wrapper
        uint64_t unused;
    };
    int Find(uint64_t function) const;
    int Prepare(uint64_t function, uint32_t size, std::string& error);   // the slot, or -1

    Slot slots_[kMaximum];
    uint8_t* code_ = nullptr;
    Data* data_ = nullptr;
};

}  // namespace fo4
