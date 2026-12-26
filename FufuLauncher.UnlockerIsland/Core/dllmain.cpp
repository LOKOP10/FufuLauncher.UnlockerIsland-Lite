/*
Copyright (c) FufuLauncher Dev Team. All rights reserved.
Licensed under the AGPL-3.0 License.
*/
#include <Windows.h>
#include <thread>
#include <iostream>
#include <cstdio>
#include <psapi.h>
#include <string>
#include <vector>
#include <sstream>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <atomic>

#include "../Config/Config.h"
#include "Hooks.h"

#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "User32.lib")

static std::string g_LogPath;

static void LogToFile(const std::string& msg)
{
    std::error_code ec;
    if (std::filesystem::exists(g_LogPath, ec))
    {
        if (std::filesystem::file_size(g_LogPath, ec) > 1048576)
        {
            std::ofstream truncFile(g_LogPath, std::ios::trunc);
            truncFile.close();
        }
    }

    std::ofstream ofs(g_LogPath, std::ios::app);
    if (ofs.is_open())
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        char timeBuf[64];
        sprintf_s(timeBuf, "[%02d:%02d:%02d] ", st.wHour, st.wMinute, st.wSecond);
        ofs << timeBuf << msg << std::endl;
    }
}

static bool IsSystemModulePath(const std::string& path)
{
    char windowsDir[MAX_PATH];
    UINT length = GetSystemWindowsDirectoryA(windowsDir, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return false;

    std::string prefix(windowsDir, length);
    prefix += '\\';

    return path.size() >= prefix.size() && _strnicmp(path.c_str(), prefix.c_str(), prefix.size()) == 0;
}

static void LogInjectedModules()
{
    HMODULE modules[1024];
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed))
    {
        LogToFile("Injected module enumeration failed, error " + std::to_string(GetLastError()));
        return;
    }

    size_t count = needed / sizeof(HMODULE);
    constexpr size_t kModuleCapacity = sizeof(modules) / sizeof(modules[0]);
    if (count > kModuleCapacity) count = kModuleCapacity;

    constexpr size_t kMaxLogged = 32;
    HMODULE mainModule = GetModuleHandleA(nullptr);
    std::vector<std::string> injected;

    for (size_t i = 0; i < count; ++i)
    {
        if (modules[i] == mainModule) continue;

        char path[MAX_PATH];
        if (GetModuleFileNameExA(GetCurrentProcess(), modules[i], path, MAX_PATH) == 0) continue;
        if (IsSystemModulePath(path)) continue;

        injected.emplace_back(path);
    }

    std::ostringstream log;
    log << "Injected DLLs detected (non-system modules): " << injected.size();
    for (size_t i = 0; i < injected.size() && i < kMaxLogged; ++i)
    {
        log << "\n  " << injected[i];
    }
    if (injected.size() > kMaxLogged)
    {
        log << "\n  ... and " << (injected.size() - kMaxLogged) << " more";
    }
    LogToFile(log.str());
}

std::atomic<bool> g_ShouldShowDialog{false};
std::atomic<bool> g_StopDialogPolling{true};
std::string g_DialogText = "";
std::mutex g_DialogMutex;

inline FILETIME GetFileLastWriteTime(const std::string& path)
{
    FILETIME lastWriteTime = {0, 0};
    WIN32_FILE_ATTRIBUTE_DATA fileInfo;
    if (GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &fileInfo))
    {
        lastWriteTime = fileInfo.ftLastWriteTime;
    }
    return lastWriteTime;
}

LONG WINAPI CrashHandler(EXCEPTION_POINTERS* pExceptionInfo)
{
    std::cout << "\n\n[!] CRASH DETECTED" << '\n';
    std::cout << "Exception Code: 0x" << std::hex << pExceptionInfo->ExceptionRecord->ExceptionCode << '\n';
    return EXCEPTION_CONTINUE_SEARCH;
}

void OpenConsole(const char* title)
{
    if (AllocConsole())
    {
        FILE* f;
        freopen_s(&f, "CONOUT$", "w", stdout);
        freopen_s(&f, "CONOUT$", "w", stderr);
        freopen_s(&f, "CONIN$", "r", stdin);
        SetConsoleTitleA(title);
        SetUnhandledExceptionFilter(CrashHandler);
        std::cout << R"(
 __        __  _____   _        ____    ___    __  __   _____ 
 \ \      / / | ____| | |      / ___|  / _ \  |  \/  | | ____|
  \ \ /\ / /  |  _|   | |     | |     | | | | | |\/| | |  _|  
   \ V  V /   | |___  | |___  | |___  | |_| | | |  | | | |___ 
    \_/\_/    |_____| |_____|  \____|  \___/  |_|  |_| |_____|
)" << '\n';
        std::cout << "GitHub: https://github.com/CodeCubist/FufuLauncher.UnlockerIsland" << '\n';
        std::cout << "FufuLauncher Project. Built with Love" << '\n';
        std::cout << "[+] Console Allocated" << '\n';
    }
}

void MainWorker(HMODULE hMod)
{
    char dllPath[MAX_PATH];
    GetModuleFileNameA(hMod, dllPath, MAX_PATH);
    g_LogPath = dllPath;
    size_t lastSlash = g_LogPath.find_last_of("\\/");
    if (lastSlash != std::string::npos)
        g_LogPath = g_LogPath.substr(0, lastSlash + 1);
    g_LogPath += "heartbeat.log";
    LogToFile("=== DLL Loaded (local-only build) ===");

    Config::Load();

    if (Config::Get().debug_console)
    {
        OpenConsole("Unlocker Debug Console");
    }

    std::cout << Config::Get().hide_quest_banner << '\n';

    std::thread([]
    {
        while (!Hooks::IsGameUpdateInit())
        {
            Sleep(1000);
        }

        LogInjectedModules();
    }).detach();

    std::cout << "[*] Initializing Hooks..." << '\n';
    if (!Hooks::Init())
    {
        std::cout << "[!] Hooks::Init Failed!" << '\n';
        return;
    }

    std::cout << "[*] Waiting for GameUpdate..." << '\n';
    while (!Hooks::IsGameUpdateInit())
    {
        Sleep(1000);
    }

    std::string configPath = Config::GetConfigPath();
    FILETIME lastConfigWriteTime = GetFileLastWriteTime(configPath);

    while (true)
    {
        auto& cfg = Config::Get();

        HWND hForeground = GetForegroundWindow();
        DWORD foregroundProcessId = 0;
        if (hForeground)
        {
            GetWindowThreadProcessId(hForeground, &foregroundProcessId);
        }
        bool isFocused = (foregroundProcessId == GetCurrentProcessId());

        if (isFocused && (GetAsyncKeyState(cfg.toggle_key) & 0x8000))
        {
            Config::Load();
            Hooks::TriggerReloadPopup();
            Sleep(500);
        }

        FILETIME currentWriteTime = GetFileLastWriteTime(configPath);

        if (CompareFileTime(&lastConfigWriteTime, &currentWriteTime) != 0)
        {
            Sleep(100);

            Config::Load();
            Hooks::TriggerReloadPopup();

            if (Config::Get().debug_console)
            {
                std::cout << "[*] Automatic reload" << '\n';
            }

            lastConfigWriteTime = GetFileLastWriteTime(configPath);
        }

        Sleep(100);
    }
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call)
{
    if (ul_reason_for_call == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hModule);
        std::thread(MainWorker, hModule).detach();
    }
    return TRUE;
}

/***
* _____            __           _                                      _                         _   _           _                  _                    ___         _                       _ 
* |  ___|  _   _   / _|  _   _  | |       __ _   _   _   _ __     ___  | |__     ___   _ __      | | | |  _ __   | |   ___     ___  | | __   ___   _ __  |_ _|  ___  | |   __ _   _ __     __| |
* | |_    | | | | | |_  | | | | | |      / _` | | | | | | '_ \   / __| | '_ \   / _ \ | '__|     | | | | | '_ \  | |  / _ \   / __| | |/ /  / _ \ | '__|  | |  / __| | |  / _` | | '_ \   / _` |
* |  _|   | |_| | |  _| | |_| | | |___  | (_| | | |_| | | | | | | (__  | | | | |  __/ | |     _  | |_| | | | | | | | | (_) | | (__  |   <  |  __/ | |     | |  \__ \ | | | (_| | | | | | | (_| |
* |_|      \__,_| |_|    \__,_| |_____|  \__,_|  \__,_| |_| |_|  \___| |_| |_|  \___| |_|    (_)  \___/  |_| |_| |_|  \___/   \___| |_|\_\  \___| |_|    |___| |___/ |_|  \__,_| |_| |_|  \__,_|
*
* 感谢项目https://github.com/SnapHutaoRemasteringProject/Snap.Hutao.Remastered.UnlockerIsland和其开发者对本项目的帮助
 */
