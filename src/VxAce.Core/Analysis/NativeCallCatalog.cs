namespace VxAce.Core.Analysis;

/// <summary>
/// Classifies Win32API calls found in scripts by what a 3DS runtime would need to do about them.
/// Most scripts use a handful of well-known calls (keyboard state, window tricks, INI files) that
/// can be emulated or ignored; anything unknown or loading custom native code is a real problem.
/// </summary>
public static class NativeCallCatalog
{
    private static readonly string[] SystemDlls =
    [
        "user32", "kernel32", "gdi32", "winmm", "shell32", "advapi32", "ws2_32", "wsock32", "wininet",
        "winhttp", "urlmon", "msvcrt", "ntdll", "ole32", "oleaut32", "comdlg32", "imm32", "shlwapi",
        "dwmapi", "uxtheme", "psapi", "version", "msimg32", "gdiplus", "xinput1_3", "xinput1_4", "xinput9_1_0",
        "rpcrt4", "crypt32", "bcrypt", "secur32", "netapi32", "iphlpapi", "dbghelp", "setupapi", "hid", "dinput8",
        "d3d9", "opengl32", "kernelbase", "comctl32", "mpr", "wtsapi32", "powrprof", "dwrite", "d2d1", "dsound",
        "msvcp140", "msvcr120", "msvcr100", "vcruntime140", "ucrtbase",
    ];

    public static string NormalizeDll(string dll)
    {
        var name = Path.GetFileName(dll.Trim().Replace('/', '\\')).ToLowerInvariant();
        return name.EndsWith(".dll") ? name[..^4] : name;
    }

    public static bool IsSystemDll(string dll) => SystemDlls.Contains(NormalizeDll(dll));

    public static bool IsEngineDll(string dll) => NormalizeDll(dll).StartsWith("rgss", StringComparison.Ordinal);

    public static (Severity Severity, string Assessment) Classify(string dll, string function, bool dllShippedWithGame)
    {
        var d = NormalizeDll(dll);
        var f = function.Trim();
        bool Is(params string[] names) => names.Any(n => f.Equals(n, StringComparison.OrdinalIgnoreCase)
                                                      || f.Equals(n + "A", StringComparison.OrdinalIgnoreCase)
                                                      || f.Equals(n + "W", StringComparison.OrdinalIgnoreCase));

        if (IsEngineDll(d))
            return (Severity.Major, "Calls into the RGSS engine DLL directly (usually memory tricks); needs a custom shim");

        switch (d)
        {
            case "user32":
                if (Is("GetAsyncKeyState", "GetKeyState", "GetKeyboardState", "MapVirtualKey", "GetKeyboardLayout", "ToUnicode", "ToAscii"))
                    return (Severity.Minor, "Keyboard state; map to 3DS buttons");
                if (Is("GetCursorPos", "ScreenToClient", "ClientToScreen", "ShowCursor", "SetCursorPos", "GetCursorInfo", "ClipCursor"))
                    return (Severity.Major, "Mouse input; needs touchscreen mapping");
                if (Is("MessageBox", "MessageBoxEx"))
                    return (Severity.Minor, "Message box; show as an on-screen dialog");
                if (Is("keybd_event", "SendInput", "SendMessage", "PostMessage"))
                    return (Severity.Minor, "Simulated input/messages (often a fullscreen toggle); no-op");
                if (Is("FindWindow", "FindWindowEx", "GetActiveWindow", "GetForegroundWindow", "GetDesktopWindow", "GetWindowRect",
                       "GetClientRect", "SetWindowPos", "MoveWindow", "ShowWindow", "SetWindowLong", "GetWindowLong",
                       "GetSystemMetrics", "SetWindowText", "GetWindowText", "AdjustWindowRect", "AdjustWindowRectEx",
                       "GetWindowThreadProcessId", "IsWindowVisible", "UpdateWindow", "SetForegroundWindow", "GetDC",
                       "ReleaseDC", "LoadIcon", "LoadImage", "SetClassLong", "SendMessageTimeout", "IsIconic", "IsZoomed",
                       "CreateWindowEx", "CreateWindow", "DestroyWindow", "RegisterClass", "RegisterClassEx", "DefWindowProc",
                       "SystemParametersInfo", "FillRect", "InvalidateRect", "BeginPaint", "EndPaint", "EnumDisplaySettings",
                       "ChangeDisplaySettings", "MonitorFromWindow", "GetMonitorInfo", "SetWindowRgn", "GetWindowPlacement",
                       "SetWindowPlacement", "SetMenu", "GetMenu", "GetParent", "GetFocus", "SetFocus"))
                    return (Severity.Minor, "Window management or painting (fullscreen/resize helpers); no-op on 3DS");
                break;

            case "kernel32":
                if (Is("GetPrivateProfileString", "WritePrivateProfileString", "GetPrivateProfileInt", "GetPrivateProfileSection"))
                    return (Severity.Minor, "INI file access; emulate");
                if (Is("MultiByteToWideChar", "WideCharToMultiByte", "lstrlen", "lstrcpy", "lstrcat"))
                    return (Severity.Minor, "Text conversion; emulate");
                if (Is("GetTickCount", "GetTickCount64", "QueryPerformanceCounter", "QueryPerformanceFrequency", "Sleep",
                       "GetLocalTime", "GetSystemTime", "GetSystemTimeAsFileTime"))
                    return (Severity.Minor, "Timing; emulate");
                if (Is("GetUserDefaultLangID", "GetSystemDefaultLangID", "GetUserDefaultLCID", "GetSystemDefaultLCID",
                       "GetUserDefaultUILanguage", "GetLocaleInfo"))
                    return (Severity.Minor, "Locale query; emulate");
                if (Is("GetCurrentDirectory", "SetCurrentDirectory", "GetModuleFileName", "CreateDirectory", "DeleteFile", "CopyFile",
                       "MoveFile", "GetFileAttributes", "FindFirstFile", "FindNextFile", "FindClose", "GetTempPath"))
                    return (Severity.Minor, "File system; map to the SD card");
                if (Is("GetModuleHandle", "GetProcAddress", "LoadLibrary", "LoadLibraryEx", "FreeLibrary"))
                    return (Severity.Major, "Loads native code at runtime");
                if (Is("RtlMoveMemory", "RtlZeroMemory", "RtlFillMemory", "GlobalAlloc", "GlobalLock", "GlobalUnlock", "GlobalFree",
                       "LocalAlloc", "LocalFree", "VirtualAlloc", "VirtualProtect", "ReadProcessMemory", "WriteProcessMemory",
                       "GetCurrentProcess", "GetCurrentProcessId"))
                    return (Severity.Major, "Raw memory access; must be replaced with Ruby code");
                break;

            case "gdi32":
                if (Is("AddFontResource", "AddFontResourceEx", "RemoveFontResource", "RemoveFontResourceEx"))
                    return (Severity.Minor, "Font install; load the font file directly");
                if (Is("CreateSolidBrush", "DeleteObject", "SelectObject", "GetStockObject", "CreateRectRgn", "CombineRgn",
                       "GetDeviceCaps", "SetBkColor", "SetBkMode"))
                    return (Severity.Minor, "GDI window painting (fullscreen borders etc.); no-op on 3DS");
                return (Severity.Major, "GDI drawing or screen capture; reimplement");

            case "winmm":
                if (Is("timeGetTime", "timeBeginPeriod", "timeEndPeriod"))
                    return (Severity.Minor, "Timing; emulate");
                return (Severity.Major, "Direct Windows audio; reimplement with 3DS audio");

            case "shell32":
                if (Is("ShellExecute", "ShellExecuteEx"))
                    return (Severity.Minor, "Opens a URL/program; no-op");
                if (Is("SHGetFolderPath", "SHGetSpecialFolderPath", "SHGetKnownFolderPath"))
                    return (Severity.Minor, "User folder (e.g. saves in Documents); map to the SD card");
                break;

            case "advapi32":
                return (Severity.Minor, "Registry / user info; emulate or stub");

            case "ws2_32" or "wsock32" or "wininet" or "winhttp" or "urlmon":
                return (Severity.Major, "Networking; not available");

            case "xinput1_3" or "xinput1_4" or "xinput9_1_0":
                return (Severity.Minor, "Gamepad input; map to 3DS buttons");

            case "rpcrt4":
                if (Is("UuidCreate", "UuidFromString", "UuidToString", "RpcStringFree"))
                    return (Severity.Minor, "UUID generation; emulate");
                break;

            case "steam_api" or "steam_api64":
                return (Severity.Minor, "Steam integration (achievements/stats); stub out");
        }

        if (IsSystemDll(d)) return (Severity.Major, "Unrecognised Windows call; needs investigating");

        // Small community helper DLLs whose whole job has no meaning on 3DS.
        if (d.Contains("f12") || d.Contains("altenter") || d.Contains("disablef1"))
            return (Severity.Minor, "Helper DLL that blocks PC hotkeys (F1/F12/Alt+Enter); no-op on 3DS");
        if (d.Contains("mousewheel") || d.Contains("wheel"))
            return (Severity.Minor, "Mouse-wheel helper DLL; stub out or map to buttons");

        return dllShippedWithGame
            ? (Severity.Blocker, "Custom native DLL shipped with the game; its code can't run on 3DS and must be rewritten")
            : (Severity.Blocker, "Calls a non-standard DLL that isn't in the game folder; likely broken or optional");
    }
}
