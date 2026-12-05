#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "mmd_d3d9_plugin.h"

namespace fs = std::filesystem;

static int g_failures = 0;

#define CHECK(cond, msg)                                                                                       \
    do {                                                                                                       \
        if (!(cond)) {                                                                                         \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            ++g_failures;                                                                                      \
        }                                                                                                      \
    } while (0)

static std::vector<std::string> readLines(const fs::path &p) {
    std::vector<std::string> lines;
    std::ifstream ifs(p);
    std::string line;
    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (!line.empty())
            lines.push_back(line);
    }
    return lines;
}

static int runChildScenario(const fs::path &loaderPath, const fs::path &tracePath) {
    SetEnvironmentVariableW(L"MMD_LOADER_TEST_TRACE", tracePath.c_str());
    HMODULE mod = LoadLibraryW(loaderPath.c_str());
    if (!mod) {
        std::fprintf(stderr, "child: LoadLibraryW failed (%lu)\n", GetLastError());
        return 2;
    }
    using FnVer = uint32_t(WINAPI *)();
    auto fnVer = reinterpret_cast<FnVer>(reinterpret_cast<void *>(GetProcAddress(mod, "MmdD3D9Loader_GetVersion")));
    if (!fnVer || fnVer() != MMD_D3D9_PLUGIN_ABI_VERSION)
        return 3;

    using FnCreate9 = void *(WINAPI *)(UINT);
    auto fnCreate9 = reinterpret_cast<FnCreate9>(reinterpret_cast<void *>(GetProcAddress(mod, "Direct3DCreate9")));
    if (!fnCreate9)
        return 4;
    void *res = fnCreate9(32);
    if (res != reinterpret_cast<void *>(static_cast<uintptr_t>(0x1020u)))
        return 5;

    using FnPerf = DWORD(WINAPI *)();
    auto fnPerf = reinterpret_cast<FnPerf>(reinterpret_cast<void *>(GetProcAddress(mod, "D3DPERF_GetStatus")));
    if (!fnPerf || fnPerf() != 0xCAFEBABEu)
        return 6;
    return 0;
}

static int spawnSelf(const fs::path &exePath, const fs::path &loaderPath, const fs::path &tracePath) {
    std::wstring cmd = L"\"" + exePath.wstring() + L"\" --child \"" + loaderPath.wstring() + L"\" \"" +
                       tracePath.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    if (!CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
        return -1;
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD exitCode = 99;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(exitCode);
}

static void writeIni(const fs::path &p, const std::string &content) {
    std::ofstream ofs(p, std::ios::binary);
    ofs << content;
}

int wmain(int argc, wchar_t **argv) {
    if (argc == 4 && std::wcscmp(argv[1], L"--child") == 0) {
        return runChildScenario(argv[2], argv[3]);
    }

    wchar_t exeBuf[32768];
    DWORD len = GetModuleFileNameW(nullptr, exeBuf, 32768);
    fs::path selfExe(std::wstring(exeBuf, len));
    fs::path workDir = selfExe.parent_path();
    fs::path rootDir = workDir.parent_path();
    fs::path loaderSrc = rootDir / L"x64" / L"d3d9.dll";

    // 1. Verify all 15 d3d9.dll exports + loader version export
    std::printf("[test] Verifying all 15 d3d9.dll + loader exports ...\n");
    HMODULE img = LoadLibraryExW(loaderSrc.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    CHECK(img != nullptr, "LoadLibraryExW(x64\\d3d9.dll)");
    if (img) {
        const char *exports[] = {
            "Direct3DCreate9", "Direct3DCreate9Ex", "D3DPERF_BeginEvent", "D3DPERF_EndEvent",
            "D3DPERF_SetMarker", "D3DPERF_SetRegion", "D3DPERF_QueryRepeatFrame", "D3DPERF_SetOptions",
            "D3DPERF_GetStatus", "Direct3DShaderValidatorCreate9", "DebugSetMute", "DebugSetLevel",
            "Direct3D9EnableMaximizedWindowedModeShim", "PSGPError", "PSGPSampleTexture",
            "MmdD3D9Loader_GetVersion",
        };
        for (const char *name : exports) {
            CHECK(GetProcAddress(img, name) != nullptr, name);
        }
        FreeLibrary(img);
    }

    // Prepare isolated sandbox dir under D_work/scenario
    fs::path sandbox = workDir / L"scenario_run";
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    fs::create_directories(sandbox / L"plugins");
    fs::copy_file(loaderSrc, sandbox / L"d3d9.dll", fs::copy_options::overwrite_existing);
    fs::copy_file(workDir / L"mock_backend.dll", sandbox / L"mock_backend.dll", fs::copy_options::overwrite_existing);
    fs::copy_file(workDir / L"plugin_outer.dll", sandbox / L"plugins" / L"plugin_outer.dll",
                  fs::copy_options::overwrite_existing);
    fs::copy_file(workDir / L"plugin_inner.dll", sandbox / L"plugins" / L"plugin_inner.dll",
                  fs::copy_options::overwrite_existing);
    fs::copy_file(workDir / L"plugin_util.dll", sandbox / L"plugins" / L"plugin_util.dll",
                  fs::copy_options::overwrite_existing);

    // Scenario A: Default priority order (outer=100 -> inner=500 -> backend) + util OnLoad
    std::printf("[test] Scenario A: Priority chain (outer=100 -> inner=500 -> backend) + util OnLoad ...\n");
    {
        fs::path trace = sandbox / L"trace_a.txt";
        fs::remove(trace, ec);
        writeIni(sandbox / L"MMD_Plugins.ini",
                 "[General]\nEnable=1\nPluginsDir=plugins\nBackendD3D9=mock_backend.dll\nLog=1\n");
        int rc = spawnSelf(selfExe, sandbox / L"d3d9.dll", trace);
        CHECK(rc == 0, "Scenario A child exit code == 0");
        auto lines = readLines(trace);
        std::vector<std::string> expected = {
            "util:onload", "outer:create9", "inner:create9", "backend:create9",
            "outer:perf",  "inner:perf",    "backend:perf",
        };
        CHECK(lines == expected, "Scenario A exact chain & OnLoad order");
    }

    // Scenario B: [Disabled] skips plugin_inner.dll
    std::printf("[test] Scenario B: [Disabled] skips plugin_inner.dll ...\n");
    {
        fs::path trace = sandbox / L"trace_b.txt";
        fs::remove(trace, ec);
        writeIni(sandbox / L"MMD_Plugins.ini",
                 "[General]\nEnable=1\nPluginsDir=plugins\nBackendD3D9=mock_backend.dll\n"
                 "[Disabled]\nplugin_inner.dll=1\n");
        int rc = spawnSelf(selfExe, sandbox / L"d3d9.dll", trace);
        CHECK(rc == 0, "Scenario B child exit code == 0");
        auto lines = readLines(trace);
        std::vector<std::string> expected = {
            "util:onload", "outer:create9", "backend:create9", "outer:perf", "backend:perf",
        };
        CHECK(lines == expected, "Scenario B disabled plugin skipped");
    }

    // Scenario C: [Priority] reverses chain order (inner=50 -> outer=200 -> backend)
    std::printf("[test] Scenario C: [Priority] override reverses order ...\n");
    {
        fs::path trace = sandbox / L"trace_c.txt";
        fs::remove(trace, ec);
        writeIni(sandbox / L"MMD_Plugins.ini",
                 "[General]\nEnable=1\nPluginsDir=plugins\nBackendD3D9=mock_backend.dll\n"
                 "[Priority]\nplugin_inner.dll=50\nplugin_outer.dll=200\n");
        int rc = spawnSelf(selfExe, sandbox / L"d3d9.dll", trace);
        CHECK(rc == 0, "Scenario C child exit code == 0");
        auto lines = readLines(trace);
        std::vector<std::string> expected = {
            "util:onload", "inner:create9", "outer:create9", "backend:create9",
            "inner:perf",  "outer:perf",    "backend:perf",
        };
        CHECK(lines == expected, "Scenario C priority override order");
    }

    // Scenario D: Enable=0 bypasses all plugins
    std::printf("[test] Scenario D: Enable=0 bypasses all plugins ...\n");
    {
        fs::path trace = sandbox / L"trace_d.txt";
        fs::remove(trace, ec);
        writeIni(sandbox / L"MMD_Plugins.ini",
                 "[General]\nEnable=0\nPluginsDir=plugins\nBackendD3D9=mock_backend.dll\n");
        int rc = spawnSelf(selfExe, sandbox / L"d3d9.dll", trace);
        CHECK(rc == 0, "Scenario D child exit code == 0");
        auto lines = readLines(trace);
        std::vector<std::string> expected = {"backend:create9", "backend:perf"};
        CHECK(lines == expected, "Scenario D Enable=0 passthrough");
    }

    if (g_failures == 0) {
        std::printf("\nALL LOADER TESTS PASSED.\n");
        return 0;
    }
    std::fprintf(stderr, "\n%d TEST(S) FAILED.\n", g_failures);
    return 1;
}
