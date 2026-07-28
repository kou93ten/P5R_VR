#include "DebugLog.h"
#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

static HANDLE g_logFile = INVALID_HANDLE_VALUE;

// Try to open a log file at 'path'. Returns the handle or INVALID_HANDLE_VALUE.
static HANDLE TryOpenLog(const char* path)
{
    HANDLE h = CreateFileA(
        path,
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);

    if (h == INVALID_HANDLE_VALUE)
    {
        char msg[512];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
            "[KAI_VR] CreateFileA FAILED for \"%s\" - GLE=%lu\r\n",
            path, GetLastError());
        OutputDebugStringA(msg);
    }
    else
    {
        char msg[512];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
            "[KAI_VR] Log opened at \"%s\"\r\n", path);
        OutputDebugStringA(msg);
    }

    return h;
}

static void KAI_InitLogFile()
{
    if (g_logFile != INVALID_HANDLE_VALUE)
        return;

    // ------------------------------------------------------------------
    // Attempt 1: same directory as the host EXE
    // (fails if the EXE is in Program Files without elevation)
    // ------------------------------------------------------------------
    {
        char exePath[MAX_PATH]{};
        GetModuleFileNameA(nullptr, exePath, MAX_PATH);

        char* lastSlash = strrchr(exePath, '\\');
        if (lastSlash)
            *(lastSlash + 1) = '\0';

        char logPath[MAX_PATH]{};
        _snprintf_s(logPath, sizeof(logPath), _TRUNCATE, "%sKAI_VR.log", exePath);

        g_logFile = TryOpenLog(logPath);
        if (g_logFile != INVALID_HANDLE_VALUE)
            return;
    }

    // ------------------------------------------------------------------
    // Attempt 2: same directory as OUR DLL
    // (injected DLLs often sit in a user-writable location)
    // ------------------------------------------------------------------
    {
        // Get the address of this function � it lives inside our DLL.
        HMODULE hSelf = nullptr;
        GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)&KAI_InitLogFile,
            &hSelf);

        if (hSelf)
        {
            char dllPath[MAX_PATH]{};
            GetModuleFileNameA(hSelf, dllPath, MAX_PATH);

            char* lastSlash = strrchr(dllPath, '\\');
            if (lastSlash)
                *(lastSlash + 1) = '\0';

            char logPath[MAX_PATH]{};
            _snprintf_s(logPath, sizeof(logPath), _TRUNCATE, "%sKAI_VR.log", dllPath);

            g_logFile = TryOpenLog(logPath);
            if (g_logFile != INVALID_HANDLE_VALUE)
                return;
        }
    }

    OutputDebugStringA("[KAI_VR] ALL log paths failed - output is DebugView only\r\n");
}

static void KAI_WriteFile(const char* text)
{
    if (g_logFile == INVALID_HANDLE_VALUE)
        return;

    DWORD written = 0;
    WriteFile(g_logFile, text, (DWORD)strlen(text), &written, nullptr);
    FlushFileBuffers(g_logFile);
}

void KAI_Log(const char* fmt, ...)
{
    KAI_InitLogFile();

    char buffer[2048];
    constexpr size_t kLineSuffixSize = 2;
    constexpr size_t kContentBufferSize =
        sizeof(buffer) - kLineSuffixSize;
    strcpy_s(buffer, sizeof(buffer), "[KAI_VR] ");
    int offset = (int)strlen(buffer);

    if (fmt)
    {
        va_list args;
        va_start(args, fmt);
        _vsnprintf_s(buffer + offset,
            kContentBufferSize - offset,
            _TRUNCATE,
            fmt,
            args);
        va_end(args);
    }
    else
    {
        strcpy_s(
            buffer + offset,
            kContentBufferSize - offset,
            "<NULL FORMAT>");
    }

    size_t used = strnlen_s(buffer, kContentBufferSize);
    buffer[used++] = '\r';
    buffer[used++] = '\n';
    buffer[used] = '\0';

    OutputDebugStringA(buffer);
    KAI_WriteFile(buffer);
}
