// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
namespace opd_smooth {
inline int16_t scale(int16_t pcm,uint32_t gain) {
    return static_cast<int16_t>((int64_t(pcm)*gain)/16777216LL);
}
inline unsigned steps(uint32_t a,uint32_t b){
    unsigned dist=a>b?a-b:b-a;
    unsigned n=(dist+(a>b?8u:13u)-1)/(a>b?8u:13u);
    return n<9?9:(n>135?135:n);
}
inline uint32_t linear(uint32_t a,uint32_t b,unsigned i,unsigned n){
    return (a*(n-i)+b*i+n/2)/n;
}
}
