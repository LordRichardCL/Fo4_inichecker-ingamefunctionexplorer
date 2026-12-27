#pragma once
#include <cstdint>
#include <string>

namespace fo4 {

// Counts how often a function runs, by placing a jump to a small stub at its start. The stub adds one, remembers the
// return address and carries on. It keeps every register, so it works for any function.
class CallCounters {
public:
    static constexpr int kMaximum = 64;
    bool Start(uint64_t function, uint32_t size, std::string& error);
    void Stop(uint64_t function);
    bool Sample(uint64_t function, uint64_t& calls, uint64_t& lastReturn) const;

private:
    struct Slot {
        uint64_t function = 0;
        bool on = false;
        uint64_t base = 0;         // calls counted before the last start
    };
    struct Data {                  // written by the stubs
        volatile uint64_t calls, lastReturn;
        void* original;
        uint64_t unused;
    };
    int Find(uint64_t function) const;

    Slot slots_[kMaximum];
    uint8_t* code_ = nullptr;
    Data* data_ = nullptr;
};

}  // namespace fo4
