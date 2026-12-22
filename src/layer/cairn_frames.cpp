// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// VK_LAYER_CAIRN_frames: an implicit Vulkan layer that writes the time between
// presented frames to a small CSV, for CAIRN's telemetry. It is switched on only
// for programs started with CAIRN_FRAMES=1 (Steam: CAIRN_FRAMES=1 %command%),
// draws nothing, and does nothing but read the clock at each present.
// Proton games present through DXVK or VKD3D-Proton, so they are covered too.
//
// The log goes to $XDG_STATE_HOME/cairn/frames (~/.local/state/cairn/frames):
//   # cairn-frames 1
//   # appid=1086940
//   # program=bg3.exe
//   # started=2026-12-03T21:15:02
//   frame_ms
//   16.671
//   ...

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <unordered_map>

#include <sys/stat.h>
#include <unistd.h>

#define CAIRN_EXPORT extern "C" __attribute__((visibility("default")))

namespace {

std::mutex g_lock;

struct InstanceData {
    PFN_vkGetInstanceProcAddr next = nullptr;
    PFN_vkDestroyInstance destroy = nullptr;
};
struct DeviceData {
    PFN_vkGetDeviceProcAddr next = nullptr;
    PFN_vkDestroyDevice destroy = nullptr;
    PFN_vkQueuePresentKHR present = nullptr;
};

// Dispatchable handles start with the loader's dispatch table pointer: the usual key.
template <typename T> void *key(T handle) { return *reinterpret_cast<void **>(handle); }

std::unordered_map<void *, InstanceData> g_instances;
std::unordered_map<void *, DeviceData> g_devices;

// --- the log -----------------------------------------------------------------------------
FILE *g_file = nullptr;
bool g_failed = false;
timespec g_last{};
timespec g_lastFlush{};

double msBetween(const timespec &a, const timespec &b)
{
    return double(b.tv_sec - a.tv_sec) * 1000.0 + double(b.tv_nsec - a.tv_nsec) / 1e6;
}

bool mkdirs(const std::string &path)
{
    for (size_t i = 1; i <= path.size(); ++i)
        if (i == path.size() || path[i] == '/') {
            const std::string part = path.substr(0, i);
            if (mkdir(part.c_str(), 0755) != 0 && errno != EEXIST)
                return false;
        }
    return true;
}

std::string programName()
{
    // Wine shows a Windows program's own path as the first argument.
    std::string name;
    if (FILE *f = std::fopen("/proc/self/cmdline", "rb")) {
        char buf[4096];
        const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
        std::fclose(f);
        buf[n] = 0;
        name = buf;
    }
    const size_t cut = name.find_last_of("/\\");
    if (cut != std::string::npos)
        name = name.substr(cut + 1);
    if (name.empty())
        name = "unknown";
    for (char &c : name)
        if (c == ',' || c == '\n' || c == ' ')
            c = '_';
    return name;
}

// A program Steam started for a game (not Steam itself, not the desktop's own Vulkan programs).
bool steamGame()
{
    for (const char *var : {"SteamAppId", "SteamGameId"}) {
        const char *v = std::getenv(var);
        if (v && *v && std::strcmp(v, "0") != 0)
            return true;
    }
    return false;
}

// "Record the frame times of every game Steam starts" (CAIRN's settings): a file, so that it
// works in every desktop session. A variable in ~/.config/environment.d reaches programs only
// in sessions that take their environment from systemd (Plasma, GNOME, uwsm); labwc, Wayfire,
// Niri or Hyprland on their own never pass it to Steam.
bool everyGame()
{
    std::string p;
    if (const char *c = std::getenv("XDG_CONFIG_HOME"); c && *c == '/')
        p = c;
    else if (const char *h = std::getenv("HOME"))
        p = std::string(h) + "/.config";
    else
        return false;
    p += "/cairn/frames-every-game";
    return access(p.c_str(), F_OK) == 0;
}

bool decide()
{
    // gamescope shows the game's picture on the desktop; the game inside it is what counts.
    if (programName().rfind("gamescope", 0) == 0)
        return false;
    // CAIRN_FRAMES=1: the game's launch options, or a game CAIRN started. With
    // CAIRN_FRAMES_GAMES_ONLY=1 (the old session-wide setting) only Steam's games.
    const char *on = std::getenv("CAIRN_FRAMES");
    if (on && std::strcmp(on, "1") == 0) {
        const char *only = std::getenv("CAIRN_FRAMES_GAMES_ONLY");
        return !(only && std::strcmp(only, "1") == 0) || steamGame();
    }
    return steamGame() && everyGame();
}

// Decided once per process. Everything else the layer passes on untouched.
bool wanted()
{
    static const bool w = decide();
    return w;
}

// Which compatibility tool runs the game: Steam passes their folders in
// STEAM_COMPAT_TOOL_PATHS (Proton first, then the runtime). None but a runtime: native.
std::string toolName()
{
    const char *paths = std::getenv("STEAM_COMPAT_TOOL_PATHS");
    if (!paths || !*paths)
        return "native";
    std::string all(paths), first;
    size_t start = 0;
    while (start <= all.size()) {
        size_t end = all.find(':', start);
        if (end == std::string::npos)
            end = all.size();
        std::string part = all.substr(start, end - start);
        while (!part.empty() && part.back() == '/')
            part.pop_back();
        const std::string base = part.substr(part.find_last_of('/') + 1);
        std::string low = base;
        for (char &c : low)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        if (!base.empty() && low.find("steamlinuxruntime") == std::string::npos) {
            first = base;
            break;
        }
        start = end + 1;
    }
    return first.empty() ? "native" : first;
}

void openLog()
{
    g_failed = true; // one try per process
    if (!wanted())
        return;
    std::string dir;
    if (const char *s = std::getenv("XDG_STATE_HOME"); s && *s == '/')
        dir = s;
    else if (const char *h = std::getenv("HOME"))
        dir = std::string(h) + "/.local/state";
    else
        return;
    dir += "/cairn/frames";
    if (!mkdirs(dir))
        return;
    const char *appid = std::getenv("SteamAppId");
    if (!appid || !*appid)
        appid = std::getenv("SteamGameId");
    const std::string program = programName();
    const time_t now = std::time(nullptr);
    tm local{};
    localtime_r(&now, &local);
    char stamp[32], iso[32];
    std::strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", &local);
    std::strftime(iso, sizeof iso, "%Y-%m-%dT%H:%M:%S", &local);
    const std::string path = dir + "/" + (appid && *appid ? appid : "0") + "_" + program + "_" + stamp + "_"
        + std::to_string(getpid()) + ".csv";
    g_file = std::fopen(path.c_str(), "we");
    if (!g_file)
        return;
    std::setvbuf(g_file, nullptr, _IOFBF, 1 << 16);
    std::fprintf(g_file, "# cairn-frames 1\n# appid=%s\n# program=%s\n# tool=%s\n# started=%s\nframe_ms\n",
                 appid && *appid ? appid : "0", program.c_str(), toolName().c_str(), iso);
    g_failed = false;
}

void onPresent()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    std::lock_guard<std::mutex> l(g_lock);
    if (!g_file) {
        if (g_failed)
            return;
        openLog(); // only once something is actually shown: launchers that never present leave no file
        g_last = g_lastFlush = now;
        return;
    }
    std::fprintf(g_file, "%.3f\n", msBetween(g_last, now));
    g_last = now;
    if (msBetween(g_lastFlush, now) > 1000.0) { // CAIRN shows live FPS from this; a crash loses at most a second
        std::fflush(g_file);
        g_lastFlush = now;
    }
}

void closeLog()
{
    std::lock_guard<std::mutex> l(g_lock);
    if (g_file) {
        std::fclose(g_file);
        g_file = nullptr;
    }
}

struct AtExit {
    ~AtExit() { closeLog(); }
} g_atExit;

// --- the layer ---------------------------------------------------------------------------

template <typename T> T *chainInfo(const void *pNext, VkStructureType type, VkLayerFunction function)
{
    auto *info = static_cast<const T *>(pNext);
    while (info && !(info->sType == type && info->function == function))
        info = static_cast<const T *>(info->pNext);
    return const_cast<T *>(info);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *alloc, VkInstance *out)
{
    auto *link = chainInfo<VkLayerInstanceCreateInfo>(ci->pNext, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, VK_LAYER_LINK_INFO);
    if (!link || !link->u.pLayerInfo)
        return VK_ERROR_INITIALIZATION_FAILED;
    const PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    auto create = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!create)
        return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult r = create(ci, alloc, out);
    if (r != VK_SUCCESS)
        return r;
    InstanceData d;
    d.next = gipa;
    d.destroy = reinterpret_cast<PFN_vkDestroyInstance>(gipa(*out, "vkDestroyInstance"));
    std::lock_guard<std::mutex> l(g_lock);
    g_instances[key(*out)] = d;
    return r;
}

VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance instance, const VkAllocationCallbacks *alloc)
{
    InstanceData d;
    {
        std::lock_guard<std::mutex> l(g_lock);
        auto it = g_instances.find(key(instance));
        if (it == g_instances.end())
            return;
        d = it->second;
        g_instances.erase(it);
    }
    if (d.destroy)
        d.destroy(instance, alloc);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice gpu, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *alloc,
                                            VkDevice *out)
{
    auto *link = chainInfo<VkLayerDeviceCreateInfo>(ci->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, VK_LAYER_LINK_INFO);
    if (!link || !link->u.pLayerInfo)
        return VK_ERROR_INITIALIZATION_FAILED;
    const PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const PFN_vkGetDeviceProcAddr gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    auto create = reinterpret_cast<PFN_vkCreateDevice>(gipa(VK_NULL_HANDLE, "vkCreateDevice"));
    if (!create)
        return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult r = create(gpu, ci, alloc, out);
    if (r != VK_SUCCESS)
        return r;
    DeviceData d;
    d.next = gdpa;
    d.destroy = reinterpret_cast<PFN_vkDestroyDevice>(gdpa(*out, "vkDestroyDevice"));
    d.present = reinterpret_cast<PFN_vkQueuePresentKHR>(gdpa(*out, "vkQueuePresentKHR"));
    std::lock_guard<std::mutex> l(g_lock);
    g_devices[key(*out)] = d;
    return r;
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks *alloc)
{
    DeviceData d;
    {
        std::lock_guard<std::mutex> l(g_lock);
        auto it = g_devices.find(key(device));
        if (it == g_devices.end())
            return;
        d = it->second;
        g_devices.erase(it);
        if (g_file)
            std::fflush(g_file);
    }
    if (d.destroy)
        d.destroy(device, alloc);
}

VKAPI_ATTR VkResult VKAPI_CALL QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *info)
{
    PFN_vkQueuePresentKHR next = nullptr;
    {
        std::lock_guard<std::mutex> l(g_lock);
        auto it = g_devices.find(key(queue)); // a queue shares its device's dispatch table
        if (it != g_devices.end())
            next = it->second.present;
    }
    if (!next)
        return VK_ERROR_DEVICE_LOST;
    onPresent();
    return next(queue, info);
}

// The layer's own entry points are file-local and handed out by address. Exported
// symbols with these names would not do: in a process that links the Vulkan loader
// (every game), taking their address can give the loader's function of the same name
// (symbol interposition, the usual case in 32-bit builds), and the layer would then
// call itself through the loader forever.
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char *name);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance, const char *name);

PFN_vkVoidFunction ownDeviceFunction(const char *name)
{
    if (!std::strcmp(name, "vkGetDeviceProcAddr"))
        return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceProcAddr);
    if (!std::strcmp(name, "vkDestroyDevice"))
        return reinterpret_cast<PFN_vkVoidFunction>(&DestroyDevice);
    // Only a recorded program has its presents counted; any other gets the next layer's own.
    if (!std::strcmp(name, "vkQueuePresentKHR") && wanted())
        return reinterpret_cast<PFN_vkVoidFunction>(&QueuePresentKHR);
    return nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char *name)
{
    if (PFN_vkVoidFunction f = ownDeviceFunction(name))
        return f;
    PFN_vkGetDeviceProcAddr next = nullptr;
    {
        std::lock_guard<std::mutex> l(g_lock);
        auto it = g_devices.find(key(device));
        if (it != g_devices.end())
            next = it->second.next;
    }
    return next ? next(device, name) : nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance, const char *name)
{
    if (!std::strcmp(name, "vkGetInstanceProcAddr"))
        return reinterpret_cast<PFN_vkVoidFunction>(&GetInstanceProcAddr);
    if (!std::strcmp(name, "vkCreateInstance"))
        return reinterpret_cast<PFN_vkVoidFunction>(&CreateInstance);
    if (!std::strcmp(name, "vkDestroyInstance"))
        return reinterpret_cast<PFN_vkVoidFunction>(&DestroyInstance);
    if (!std::strcmp(name, "vkCreateDevice"))
        return reinterpret_cast<PFN_vkVoidFunction>(&CreateDevice);
    if (PFN_vkVoidFunction f = ownDeviceFunction(name))
        return f;
    if (!instance)
        return nullptr;
    PFN_vkGetInstanceProcAddr next = nullptr;
    {
        std::lock_guard<std::mutex> l(g_lock);
        auto it = g_instances.find(key(instance));
        if (it != g_instances.end())
            next = it->second.next;
    }
    return next ? next(instance, name) : nullptr;
}

} // namespace

// What the loader looks up by name (older loaders without negotiation); they only pass on.
CAIRN_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *name)
{
    return GetDeviceProcAddr(device, name);
}

CAIRN_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name)
{
    return GetInstanceProcAddr(instance, name);
}

CAIRN_EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *v)
{
    if (!v || v->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT)
        return VK_ERROR_INITIALIZATION_FAILED;
    if (v->loaderLayerInterfaceVersion > 2)
        v->loaderLayerInterfaceVersion = 2;
    v->pfnGetInstanceProcAddr = &GetInstanceProcAddr;
    v->pfnGetDeviceProcAddr = &GetDeviceProcAddr;
    v->pfnGetPhysicalDeviceProcAddr = nullptr;
    return VK_SUCCESS;
}
