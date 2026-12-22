#pragma once
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>

namespace usbcam {

inline void LogMessage(const char* component, const char* fmt, ...) {
    char msg[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    char appData[MAX_PATH] = {0};
    DWORD len = GetEnvironmentVariableA("LOCALAPPDATA", appData, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return;

    char dir[MAX_PATH];
    snprintf(dir, sizeof(dir), "%s\\USB Cam Studio\\logs", appData);
    CreateDirectoryA(dir, NULL); // creates parent if missing handled below
    char parent[MAX_PATH];
    snprintf(parent, sizeof(parent), "%s\\USB Cam Studio", appData);
    CreateDirectoryA(parent, NULL);
    CreateDirectoryA(dir, NULL);

    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\native.log", dir);

    SYSTEMTIME st;
    GetLocalTime(&st);

    FILE* f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d.%03d] [%s] [PID:%lu] %s\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            component, GetCurrentProcessId(), msg);
    fclose(f);
}

} // namespace usbcam
