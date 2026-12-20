/* SPDX-License-Identifier: Apache-2.0 OR MIT */
#pragma once
#include <cstdint>
#include <string>
namespace android { namespace lowmem {
constexpr int64_t kLowMemKb = 1300000;
inline bool memAbove(int64_t totalKb) { return totalKb > kLowMemKb; }
inline int64_t parseMemTotalKb(const std::string& text) {
    const std::string key = "MemTotal:";
    size_t p = text.find(key); if (p == std::string::npos) return 0;
    p += key.size(); while (p < text.size() && (text[p]==' '||text[p]=='\t')) p++;
    int64_t v=0; bool any=false; while(p<text.size()&&text[p]>='0'&&text[p]<='9'){v=v*10+(text[p]-'0');p++;any=true;}
    return any?v:0;
}
}} // namespace android::lowmem
