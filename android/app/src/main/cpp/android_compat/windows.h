#pragma once
// Android compatibility additions on top of sdk/harness/compat/windows.h
#include_next <windows.h>

#include <cctype>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <ctime>
#include <sched.h>
#include <unistd.h>

#ifndef DWORD
typedef uint32_t DWORD;
#endif
#ifndef BYTE
typedef uint8_t BYTE;
#endif
#ifndef WORD
typedef uint16_t WORD;
#endif
#ifndef LONG
typedef int32_t LONG;
#endif
#ifndef RECT_DEFINED
#define RECT_DEFINED
struct RECT {
    LONG left;
    LONG top;
    LONG right;
    LONG bottom;
};
#endif
inline HMODULE GetModuleHandleW(const wchar_t*) { return nullptr; }
#ifndef LPSTR
typedef char* LPSTR;
#endif
#ifndef LARGE_INTEGER
union LARGE_INTEGER {
    int64_t QuadPart;
};
#endif
#ifndef CP_UTF8
#define CP_UTF8 65001
#endif
#ifndef MAX_COMPUTERNAME_LENGTH
#define MAX_COMPUTERNAME_LENGTH 64
#endif
#ifndef MAX_PATH
#define MAX_PATH 260
#endif
#ifndef THREAD_PRIORITY_HIGHEST
#define THREAD_PRIORITY_HIGHEST 2
#endif

inline void Sleep(DWORD ms) { usleep(useconds_t(ms) * 1000u); }
inline BOOL SetThreadPriority(HANDLE, int) { return 1; }
inline BOOL SwitchToThread() {
    sched_yield();
    return 1;
}
inline void YieldProcessor() {
#if defined(__aarch64__) || defined(_M_ARM64)
    __asm__ volatile("yield" ::: "memory");
#endif
}
inline void _ReadWriteBarrier() { __atomic_signal_fence(__ATOMIC_SEQ_CST); }
inline BOOL QueryPerformanceCounter(LARGE_INTEGER* out) {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if (out) out->QuadPart = int64_t(ts.tv_sec) * 1000000000ll + int64_t(ts.tv_nsec);
    return 1;
}
inline BOOL QueryPerformanceFrequency(LARGE_INTEGER* out) {
    if (out) out->QuadPart = 1000000000ll;
    return 1;
}
inline LPSTR CharUpperA(LPSTR p) {
    uintptr_t v = reinterpret_cast<uintptr_t>(p);
    if (v <= 0xFFFFu) {
        return reinterpret_cast<LPSTR>(uintptr_t(std::toupper(int(v & 0xFFu))));
    }
    if (p) {
        for (char* s = p; *s; ++s) *s = char(std::toupper(static_cast<unsigned char>(*s)));
    }
    return p;
}
inline int GetKeyNameTextW(LONG, wchar_t*, int) { return 0; }
inline DWORD GetModuleFileNameW(HMODULE, wchar_t* buf, DWORD size) {
    if (!buf || !size) return 0;
    buf[0] = L'\0';
    return 0;
}

inline uint64_t GetTickCount64() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1000ull + uint64_t(ts.tv_nsec) / 1000000ull;
}

inline BOOL GetComputerNameA(char* buf, DWORD* size) {
    if (!buf || !size || *size == 0) return 0;
    if (gethostname(buf, size_t(*size)) != 0) {
        buf[0] = '\0';
        *size = 0;
        return 0;
    }
    buf[*size - 1] = '\0';
    *size = DWORD(std::strlen(buf));
    return 1;
}

// Minimal UTF-8 <-> UTF-16/wchar_t conversion helpers for src/game/key_binds.cpp and key_glyphs.cpp
inline int WideCharToMultiByte(UINT /*cp*/, DWORD /*flags*/, const wchar_t* src, int src_len,
                               char* dst, int dst_len, const char*, BOOL*) {
    if (!src) return 0;
    int len = src_len < 0 ? int(std::wcslen(src)) : src_len;
    int out = 0;
    for (int i = 0; i < len; ++i) {
        uint32_t cp = uint32_t(src[i]);
        char buf[4];
        int n = 0;
        if (cp < 0x80) {
            buf[0] = char(cp);
            n = 1;
        } else if (cp < 0x800) {
            buf[0] = char(0xC0 | (cp >> 6));
            buf[1] = char(0x80 | (cp & 0x3F));
            n = 2;
        } else if (cp < 0x10000) {
            buf[0] = char(0xE0 | (cp >> 12));
            buf[1] = char(0x80 | ((cp >> 6) & 0x3F));
            buf[2] = char(0x80 | (cp & 0x3F));
            n = 3;
        } else {
            buf[0] = char(0xF0 | (cp >> 18));
            buf[1] = char(0x80 | ((cp >> 12) & 0x3F));
            buf[2] = char(0x80 | ((cp >> 6) & 0x3F));
            buf[3] = char(0x80 | (cp & 0x3F));
            n = 4;
        }
        if (dst_len == 0) {
            out += n;
        } else {
            if (out + n > dst_len) break;
            std::memcpy(dst + out, buf, size_t(n));
            out += n;
        }
    }
    return out;
}

inline int MultiByteToWideChar(UINT /*cp*/, DWORD /*flags*/, const char* src, int src_len,
                               wchar_t* dst, int dst_len) {
    if (!src) return 0;
    int len = src_len < 0 ? int(std::strlen(src)) : src_len;
    int i = 0, out = 0;
    while (i < len) {
        uint8_t c = uint8_t(src[i++]);
        uint32_t cp = c;
        if ((c & 0xE0) == 0xC0 && i < len) {
            cp = ((c & 0x1F) << 6) | (uint8_t(src[i++]) & 0x3F);
        } else if ((c & 0xF0) == 0xE0 && i + 1 < len) {
            cp = ((c & 0x0F) << 12) | ((uint8_t(src[i]) & 0x3F) << 6) | (uint8_t(src[i + 1]) & 0x3F);
            i += 2;
        } else if ((c & 0xF8) == 0xF0 && i + 2 < len) {
            cp = ((c & 0x07) << 18) | ((uint8_t(src[i]) & 0x3F) << 12) |
                 ((uint8_t(src[i + 1]) & 0x3F) << 6) | (uint8_t(src[i + 2]) & 0x3F);
            i += 3;
        }
        if (dst_len == 0) {
            ++out;
        } else {
            if (out >= dst_len) break;
            dst[out++] = wchar_t(cp);
        }
    }
    return out;
}
