#include <string>

#include "core/log.h"
#include "xdk/hle.h"

PPC_FUNC(sub_828AC0F0) {
    (void)base;
    uint32_t str = uint32_t(ctx.r[3]);
    uint16_t len = kernel::R16(str);
    uint32_t buf = kernel::R32(str + 4);
    if (!buf || !len) return;
    std::string text(static_cast<const char*>(kernel::HostPtr(buf)), len);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    if (!text.empty()) LOGR("game: %s", text.c_str());
}
