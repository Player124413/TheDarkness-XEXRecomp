#pragma once
// Android compatibility additions on top of sdk/harness/compat/winsock2.h
#include <windows.h>
#define Sleep ws_sleep_duplicate_avoided
#include_next <winsock2.h>
#undef Sleep

inline void ws_clr(SOCKET s, ws_fd_set* p) {
    for (unsigned i = 0; i < p->fd_count; ) {
        if (p->fd_array[i] == s) {
            p->fd_array[i] = p->fd_array[--p->fd_count];
        } else {
            ++i;
        }
    }
}
#undef FD_CLR
#define FD_CLR(s, p) ws_clr((s), (p))
