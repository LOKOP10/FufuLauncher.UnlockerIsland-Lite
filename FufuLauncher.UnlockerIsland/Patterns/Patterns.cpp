/*
Copyright (c) FufuLauncher Dev Team. All rights reserved.
Licensed under the AGPL-3.0 License.
*/
#include "Patterns.h"
#include "Game73.h"
#include "../Core/Compatibility.h"
#include "../Scanner/Scanner.h"
#include <iostream>

namespace Offsets
{
    bool IsOS = false;
    bool IsDynamicFallback = false;
    void* DynamicGetFrameCount = nullptr;
    void* DynamicSetFrameCount = nullptr;
    void* DynamicSetSyncCountImpl = nullptr;
    void* DynamicChangeFOV = nullptr;

    namespace
    {
        bool CheckUnwindBoundaryIfPresent(void* address)
        {
            if (!address) return false;
            const auto base = reinterpret_cast<DWORD64>(GetModuleHandleW(nullptr));
            const auto addr = reinterpret_cast<DWORD64>(address);
            DWORD64 imageBase = 0;
            auto* fn = RtlLookupFunctionEntry(addr, &imageBase, nullptr);
            if (fn && imageBase == base)
                return fn->BeginAddress == static_cast<DWORD>(addr - base);
            return true;
        }

        bool TryResolveDynamicCoreOffsets()
        {
            // Match adjacent GetFrameCount (mov eax,[rip+x]; ret) + SetFrameCount (mov [rip+y],ecx; ret)
            // and require both instructions to reference the exact same global variable.
            constexpr const char* kFrameRatePairSig =
                "8B 05 ?? ?? ?? ?? C3 CC CC CC CC CC CC CC CC CC 89 0D ?? ?? ?? ?? C3";
            constexpr const char* kSetSyncImplSig =
                "48 83 EC 28 48 63 41 5C 4C 69 C0 B0 01 00 00 48 8B 41 40 41 39 54 00 6C 74 ?? 41 89 54 00 6C 48 8B 01 FF 50 28";
            constexpr const char* kChangeFovSig =
                "40 53 48 83 EC 60 0F 29 74 24 50 48 8B D9 0F 28 F1 E8 ?? ?? ?? ?? 48 85 C0 0F 84 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B C8 48 8B 10 FF 92 F8 00 00 00";

            auto* pair = static_cast<uint8_t*>(Scanner::ScanUniqueMainMod(kFrameRatePairSig));
            if (!pair) return false;
            void* getGlobal = Scanner::ResolveRelative(pair, 2, 6);
            void* setGlobal = Scanner::ResolveRelative(pair + 16, 2, 6);
            if (!getGlobal || getGlobal != setGlobal) return false;

            auto* changeFov = Scanner::ScanUniqueMainMod(kChangeFovSig);
            if (!changeFov || !CheckUnwindBoundaryIfPresent(changeFov)) return false;

            auto* setSyncImpl = Scanner::ScanUniqueMainMod(kSetSyncImplSig);
            if (setSyncImpl && !CheckUnwindBoundaryIfPresent(setSyncImpl)) setSyncImpl = nullptr;

            DynamicGetFrameCount = pair;
            DynamicSetFrameCount = pair + 16;
            DynamicSetSyncCountImpl = setSyncImpl;
            DynamicChangeFOV = changeFov;
            IsDynamicFallback = true;

            const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
            std::cout << "[INFO] Dynamic fallback offsets active for " << (IsOS ? "OS" : "CN")
                      << " (Get=0x" << std::hex << (reinterpret_cast<uintptr_t>(DynamicGetFrameCount) - base)
                      << ", Set=0x" << (reinterpret_cast<uintptr_t>(DynamicSetFrameCount) - base)
                      << ", SyncImpl=0x" << (DynamicSetSyncCountImpl ? reinterpret_cast<uintptr_t>(DynamicSetSyncCountImpl) - base : 0)
                      << ", FOV=0x" << (reinterpret_cast<uintptr_t>(DynamicChangeFOV) - base)
                      << std::dec << "); version-pinned Game73 features skipped.\n";
            return true;
        }
    }

    bool InitOffsets()
    {
        const auto game = GetModuleHandleW(nullptr);
        const bool isOS = game == GetModuleHandleW(L"GenshinImpact.exe");
        if (!isOS && game != GetModuleHandleW(L"YuanShen.exe")) return false;

        IsOS = isOS;
        IsDynamicFallback = false;
        DynamicGetFrameCount = nullptr;
        DynamicSetFrameCount = nullptr;
        DynamicSetSyncCountImpl = nullptr;
        DynamicChangeFOV = nullptr;

        // Prefer exact PE-fingerprinted Game73 offsets first.
        if (Game73::GetFrameCount.Resolve() && Game73::ChangeFOV.Resolve())
        {
            std::cout << "[INFO] Selected 7.3 " << (IsOS ? "OS" : "CN") << " offsets\n";
            return true;
        }

        // Fallback: strict unique wildcard scan for core FPS/VSync/FOV targets only.
        return TryResolveDynamicCoreOffsets();
    }
}
