// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <stdint.h>
#include "Opd2515AudioVolume.h"
#include <cassert>
#include <cstdio>
#include <thread>
#include <atomic>
int main() {
    iceaud::MicRing<16384> mic{};
    auto &c = mic.cursor;
    int16_t old[2048]={}, next[2048]={};
    for(auto &v:old)v=-400;
    for(auto &v:next)v=500;
    for(int i=0;i<10000;++i)assert(!mic.push(old,2048));
    c.open();
    for(int i=0;i<8;++i)assert(mic.push(old,2048)==2048);
    assert(!mic.push(old,1));
    auto stale=c.snapshot();
    c.close();c.open();
    assert(!c.commit(stale,1)&&uint32_t(c.snapshot())==0&&c.read==0);
    assert(mic.push(next,2048)==2048);
    for(int i=0;i<2048;++i)assert(mic.buf[i]==500);
    c.close();c.open();
    const auto before=c.snapshot();
    c.close();c.open();
    assert(!c.commit(before,2048));
    c.read=UINT32_MAX-99;
    c.published|=c.read;
    assert(mic.push(next,200)==200&&uint32_t(c.snapshot())==100);
    assert((c.snapshot()&c.generation)!=0);
    c.close();
    std::atomic<int> phase{0};
    std::thread t([&]{
        for(int i=0;i<10000;i++){
            while(phase.load()!=1)std::this_thread::yield();
            auto ticket=c.snapshot();
            phase=2;
            while(phase.load()!=3)std::this_thread::yield();
            assert(!c.commit(ticket,240));phase=0;
        }
    });
    for(int i=0;i<10000;i++){
        c.open();phase=1;
        while(phase.load()!=2)std::this_thread::yield();
        c.close();c.open();phase=3;
        while(phase.load()!=0)std::this_thread::yield();
        assert(uint32_t(c.snapshot())==0);c.close();
    }
    t.join();
    puts("PASS idle, full ring, fresh first frame, index wrap and 10000 delayed producer completions");
}
