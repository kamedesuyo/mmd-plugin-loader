#include <windows.h>
#include <d3d9.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "mmd_d3d9_plugin.h"

namespace {

namespace fs = std::filesystem;

HMODULE g_selfModule = nullptr;
HMODULE g_headModule = nullptr;
std::once_flag g_initOnce;

struct LoaderConfig {
    bool enable = true;
    bool log = false;
    std::wstring pluginsDir = L"plugins";
    std::wstring backendD3D9;
    std::unordered_set<std::wstring> disabled;
    std::unordered_map<std::wstring, int32_t> priorityOverrides;
};

std::wstring toLowerW(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

std::wstring trimW(const std::wstring &s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == L' ' || s[b] == L'\t' || s[b] == L'\r' || s[b] == L'\n'))
        ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t' || s[e - 1] == L'\r' || s[e - 1] == L'\n'))
        --e;
    return s.substr(b, e - b);
}

fs::path getExeDir() {
    wchar_t buf[32768];
    DWORD len = GetModuleFileNameW(nullptr, buf, 32768);
    return len ? fs::path(std::wstring(buf, len)).parent_path() : fs::path{};
}

fs::path getModulePath(HMODULE mod) {
    wchar_t buf[32768];
    DWORD len = GetModuleFileNameW(mod, buf, 32768);
    return len ? fs::path(std::wstring(buf, len)) : fs::path{};
}

bool isSameFile(const fs::path &a, const fs::path &b) {
    std::error_code ec;
    return !a.empty() && !b.empty() && fs::equivalent(a, b, ec) && !ec;
}

void writeLogLine(bool enabled, const std::string &line) {
    if (!enabled)
        return;
    fs::path logPath = getExeDir() / L"MMD_Plugins.log";
    FILE *f = _wfopen(logPath.c_str(), L"a");
    if (!f)
        return;
    std::fprintf(f, "%s\n", line.c_str());
    std::fclose(f);
}

std::string wideToUtf8(const std::wstring &w) {
    if (w.empty())
        return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0)
        return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::vector<std::wstring> readSectionPairs(const std::wstring &iniPath, const wchar_t *section) {
    std::vector<std::wstring> result;
    std::vector<wchar_t> buf(32768, L'\0');
    DWORD n = GetPrivateProfileSectionW(section, buf.data(), static_cast<DWORD>(buf.size()), iniPath.c_str());
    if (n == 0)
        return result;
    const wchar_t *p = buf.data();
    while (*p) {
        std::wstring entry(p);
        result.push_back(entry);
        p += entry.size() + 1;
    }
    return result;
}

LoaderConfig loadConfig() {
    LoaderConfig cfg;
    fs::path iniPath = getExeDir() / L"MMD_Plugins.ini";
    std::error_code ec;
    if (!fs::exists(iniPath, ec) || ec) {
        if (g_selfModule) {
            fs::path modIni = getModulePath(g_selfModule).parent_path() / L"MMD_Plugins.ini";
            if (fs::exists(modIni, ec) && !ec)
                iniPath = modIni;
            else
                iniPath.clear();
        } else {
            iniPath.clear();
        }
    }
    if (iniPath.empty())
        return cfg;

    const std::wstring pathStr = iniPath.wstring();
    cfg.enable = GetPrivateProfileIntW(L"General", L"Enable", 1, pathStr.c_str()) != 0;
    cfg.log = GetPrivateProfileIntW(L"General", L"Log", 0, pathStr.c_str()) != 0;

    wchar_t strBuf[1024] = {};
    GetPrivateProfileStringW(L"General", L"PluginsDir", L"plugins", strBuf, 1024, pathStr.c_str());
    std::wstring dirStr = trimW(strBuf);
    if (!dirStr.empty())
        cfg.pluginsDir = dirStr;

    strBuf[0] = L'\0';
    GetPrivateProfileStringW(L"General", L"BackendD3D9", L"", strBuf, 1024, pathStr.c_str());
    cfg.backendD3D9 = trimW(strBuf);

    for (const auto &entry : readSectionPairs(pathStr, L"Disabled")) {
        auto eq = entry.find(L'=');
        if (eq == std::wstring::npos)
            continue;
        std::wstring key = toLowerW(trimW(entry.substr(0, eq)));
        std::wstring val = trimW(entry.substr(eq + 1));
        if (!key.empty() && _wtoi(val.c_str()) != 0)
            cfg.disabled.insert(key);
    }

    for (const auto &entry : readSectionPairs(pathStr, L"Priority")) {
        auto eq = entry.find(L'=');
        if (eq == std::wstring::npos)
            continue;
        std::wstring key = toLowerW(trimW(entry.substr(0, eq)));
        std::wstring val = trimW(entry.substr(eq + 1));
        if (!key.empty() && !val.empty())
            cfg.priorityOverrides[key] = static_cast<int32_t>(_wtoi(val.c_str()));
    }

    return cfg;
}

HMODULE loadSystemD3D9() {
    wchar_t sysDir[MAX_PATH] = {};
    if (!GetSystemDirectoryW(sysDir, MAX_PATH))
        return nullptr;
    return LoadLibraryW((fs::path(sysDir) / L"d3d9.dll").c_str());
}

HMODULE resolveBackend(const LoaderConfig &cfg, const fs::path &selfPath, fs::path &resolvedPath) {
    if (!cfg.backendD3D9.empty()) {
        fs::path req(cfg.backendD3D9);
        fs::path candidates[3];
        size_t count = 0;
        if (req.is_absolute()) {
            candidates[count++] = req;
        } else {
            if (!selfPath.empty())
                candidates[count++] = selfPath.parent_path() / req;
            candidates[count++] = getExeDir() / req;
            candidates[count++] = req;
        }
        for (size_t i = 0; i < count; ++i) {
            std::error_code ec;
            if (!fs::exists(candidates[i], ec) || ec)
                continue;
            if (isSameFile(candidates[i], selfPath))
                continue;
            HMODULE mod = LoadLibraryW(candidates[i].c_str());
            if (mod && mod != g_selfModule) {
                resolvedPath = candidates[i];
                return mod;
            }
        }
        writeLogLine(cfg.log, "[warn] BackendD3D9 not loaded, falling back to System32\\d3d9.dll: " +
                                  wideToUtf8(cfg.backendD3D9));
    }
    HMODULE sys = loadSystemD3D9();
    if (sys)
        resolvedPath = getModulePath(sys);
    return sys;
}

struct ChainEntry {
    HMODULE module = nullptr;
    PFN_MmdD3D9Plugin_SetNext setNext = nullptr;
    int32_t priority = 500;
    std::wstring lowerName;
    std::string displayName;
};

void initLoader() {
    const LoaderConfig cfg = loadConfig();
    const fs::path selfPath = g_selfModule ? getModulePath(g_selfModule) : fs::path{};
    const fs::path selfDir = selfPath.parent_path();

    fs::path backendPath;
    HMODULE backend = resolveBackend(cfg, selfPath, backendPath);
    g_headModule = backend;

    if (cfg.log) {
        writeLogLine(true, "=== mmd-plugin-loader init (ABI v1) ===");
        writeLogLine(true, "backend: " + (backendPath.empty() ? std::string("(none)") : wideToUtf8(backendPath.wstring())));
    }

    if (!cfg.enable || !backend)
        return;

    fs::path pluginsDir(cfg.pluginsDir);
    if (!pluginsDir.is_absolute())
        pluginsDir = selfDir / pluginsDir;

    std::error_code ec;
    if (!fs::exists(pluginsDir, ec) || !fs::is_directory(pluginsDir, ec) || ec) {
        writeLogLine(cfg.log, "pluginsDir not found (passthrough): " + wideToUtf8(pluginsDir.wstring()));
        return;
    }

    std::vector<fs::path> dllPaths;
    for (const auto &entry : fs::directory_iterator(pluginsDir, ec)) {
        if (ec)
            break;
        if (!entry.is_regular_file(ec) || ec)
            continue;
        fs::path p = entry.path();
        if (toLowerW(p.extension().wstring()) != L".dll")
            continue;
        if (isSameFile(p, selfPath) || isSameFile(p, backendPath))
            continue;
        std::wstring lowerFile = toLowerW(p.filename().wstring());
        if (cfg.disabled.count(lowerFile)) {
            writeLogLine(cfg.log, "disabled: " + wideToUtf8(p.filename().wstring()));
            continue;
        }
        dllPaths.push_back(p);
    }

    std::sort(dllPaths.begin(), dllPaths.end(), [](const fs::path &a, const fs::path &b) {
        return toLowerW(a.filename().wstring()) < toLowerW(b.filename().wstring());
    });

    std::vector<ChainEntry> chain;
    HMODULE tailNonChainable = nullptr;
    std::string tailName;

    for (const auto &p : dllPaths) {
        HMODULE mod = LoadLibraryW(p.c_str());
        if (!mod || mod == g_selfModule) {
            writeLogLine(cfg.log, "[warn] LoadLibraryW failed: " + wideToUtf8(p.wstring()));
            continue;
        }

        std::wstring lowerFile = toLowerW(p.filename().wstring());
        int32_t priority = 500;
        std::string displayName = wideToUtf8(p.filename().wstring());

        auto queryFn = reinterpret_cast<PFN_MmdD3D9Plugin_Query>(
            reinterpret_cast<void *>(GetProcAddress(mod, "MmdD3D9Plugin_Query")));
        if (queryFn) {
            MmdD3D9PluginInfo info{};
            info.structSize = sizeof(info);
            if (queryFn(&info) && info.abiVersion == MMD_D3D9_PLUGIN_ABI_VERSION) {
                priority = info.priority;
                if (info.name && info.name[0]) {
                    displayName = info.name;
                    if (info.version && info.version[0]) {
                        displayName += " ";
                        displayName += info.version;
                    }
                }
            }
        }

        auto ovIt = cfg.priorityOverrides.find(lowerFile);
        if (ovIt != cfg.priorityOverrides.end())
            priority = ovIt->second;

        auto onLoadFn = reinterpret_cast<PFN_MmdD3D9Plugin_OnLoad>(
            reinterpret_cast<void *>(GetProcAddress(mod, "MmdD3D9Plugin_OnLoad")));
        if (onLoadFn)
            onLoadFn(g_selfModule);

        void *createFn = reinterpret_cast<void *>(GetProcAddress(mod, "Direct3DCreate9"));
        auto setNextFn = reinterpret_cast<PFN_MmdD3D9Plugin_SetNext>(
            reinterpret_cast<void *>(GetProcAddress(mod, "MmdD3D9Plugin_SetNext")));

        if (createFn && setNextFn) {
            chain.push_back(ChainEntry{mod, setNextFn, priority, lowerFile, displayName});
        } else if (createFn) {
            if (!tailNonChainable) {
                tailNonChainable = mod;
                tailName = displayName;
                writeLogLine(cfg.log, "tail (non-chainable D3D9): " + displayName);
            } else {
                writeLogLine(cfg.log, "[warn] skipped extra non-chainable D3D9 plugin: " + displayName);
            }
        } else {
            writeLogLine(cfg.log, "utility plugin loaded: " + displayName);
        }
    }

    std::stable_sort(chain.begin(), chain.end(), [](const ChainEntry &a, const ChainEntry &b) {
        if (a.priority != b.priority)
            return a.priority < b.priority;
        return a.lowerName < b.lowerName;
    });

    HMODULE next = tailNonChainable ? tailNonChainable : backend;
    for (size_t i = chain.size(); i > 0; --i) {
        ChainEntry &e = chain[i - 1];
        e.setNext(next);
        next = e.module;
    }
    g_headModule = next;

    if (cfg.log) {
        std::string summary = "chain: loader";
        for (const auto &e : chain)
            summary += " -> " + e.displayName + " (prio=" + std::to_string(e.priority) + ")";
        if (tailNonChainable)
            summary += " -> " + tailName + " (tail)";
        else
            summary += " -> backend";
        writeLogLine(true, summary);
    }
}

HMODULE getHeadModule() {
    std::call_once(g_initOnce, initLoader);
    return g_headModule;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        g_selfModule = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}

#define LOADER_EXPORT extern "C" __declspec(dllexport)

LOADER_EXPORT uint32_t WINAPI MmdD3D9Loader_GetVersion() {
    return MMD_D3D9_PLUGIN_ABI_VERSION;
}

#define FORWARD_RET(retType, name, params, args, fallback)                                                     \
    LOADER_EXPORT retType WINAPI name params {                                                                 \
        using Fn = retType(WINAPI *) params;                                                                   \
        HMODULE mod = getHeadModule();                                                                         \
        static Fn fn = mod ? reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(mod, #name)))        \
                           : nullptr;                                                                          \
        return fn ? fn args : fallback;                                                                        \
    }

#define FORWARD_VOID(name, params, args)                                                                       \
    LOADER_EXPORT void WINAPI name params {                                                                    \
        using Fn = void(WINAPI *) params;                                                                      \
        HMODULE mod = getHeadModule();                                                                         \
        static Fn fn = mod ? reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(mod, #name)))        \
                           : nullptr;                                                                          \
        if (fn)                                                                                                \
            fn args;                                                                                           \
    }

FORWARD_RET(IDirect3D9 *, Direct3DCreate9, (UINT SDKVersion), (SDKVersion), nullptr)
FORWARD_RET(HRESULT, Direct3DCreate9Ex, (UINT SDKVersion, IDirect3D9Ex **ppD3D), (SDKVersion, ppD3D),
            D3DERR_NOTAVAILABLE)
FORWARD_RET(int, D3DPERF_BeginEvent, (D3DCOLOR col, LPCWSTR wszName), (col, wszName), -1)
FORWARD_RET(int, D3DPERF_EndEvent, (), (), -1)
FORWARD_VOID(D3DPERF_SetMarker, (D3DCOLOR col, LPCWSTR wszName), (col, wszName))
FORWARD_VOID(D3DPERF_SetRegion, (D3DCOLOR col, LPCWSTR wszName), (col, wszName))
FORWARD_RET(BOOL, D3DPERF_QueryRepeatFrame, (), (), FALSE)
FORWARD_VOID(D3DPERF_SetOptions, (DWORD dwOptions), (dwOptions))
FORWARD_RET(DWORD, D3DPERF_GetStatus, (), (), 0)
FORWARD_RET(void *, Direct3DShaderValidatorCreate9, (), (), nullptr)
FORWARD_VOID(DebugSetMute, (), ())
FORWARD_RET(int, DebugSetLevel, (), (), 0)
FORWARD_RET(int, Direct3D9EnableMaximizedWindowedModeShim, (UINT enable), (enable), 0)
FORWARD_VOID(PSGPError, (void *vertex, UINT id, UINT code), (vertex, id, code))
FORWARD_VOID(PSGPSampleTexture, (void *vertex, UINT a, float (*b)[4], UINT c, float (*d)[4]),
             (vertex, a, b, c, d))
