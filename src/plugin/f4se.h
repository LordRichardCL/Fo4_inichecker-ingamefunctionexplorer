#pragma once
// The few parts of F4SE's plugin interface that this plugin uses.
#include <cstdint>

struct F4SEInterface {
    uint32_t f4seVersion, runtimeVersion, editorVersion, isEditor;
    void* (*QueryInterface)(uint32_t id);
    uint32_t (*GetPluginHandle)();
    uint32_t (*GetReleaseIndex)();
};

struct PluginInfo {
    uint32_t infoVersion;
    const char* name;
    uint32_t version;
};

struct F4SEMessage {
    const char* sender;
    uint32_t type, dataLen;
    void* data;
};

struct F4SEMessagingInterface {
    uint32_t interfaceVersion;
    bool (*RegisterListener)(uint32_t listener, const char* sender, void (*handler)(F4SEMessage*));
    bool (*Dispatch)(uint32_t sender, uint32_t type, void* data, uint32_t dataLen, const char* receiver);
    void* (*GetEventDispatcher)(uint32_t id);
};

constexpr uint32_t kF4SEMessaging = 1;
constexpr uint32_t kMessageInputLoaded = 7, kMessageGameLoaded = 9;
constexpr uint32_t kRuntime_1_10_163 = 0x010A0A30;
