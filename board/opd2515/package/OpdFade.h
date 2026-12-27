// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
namespace opd_fade {
inline uint32_t level(uint32_t a,uint32_t b,uint32_t i,uint32_t n) {
    if(!n || i>=n)return b;
    const uint64_t w=uint64_t(i)*i*(3*n-2*i),d=uint64_t(n)*n*n;
    return uint32_t(((d-w)*a+w*b+d/2)/d);
}
}
