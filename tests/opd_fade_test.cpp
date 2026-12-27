// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <initializer_list>
#include "Opd2515TouchProto.h"
#include "Opd2515TouchHbp.h"
#include "OpdFade.h"
#include <cstdio>
#include <cassert>
using namespace opd2515_touch;
int main(){
 for(unsigned n=11;n<=22;n++)for(unsigned x=0;x<=3515;x++){
 unsigned last=0;
 for(unsigned i=0;i<=n;i++){
 auto v=opd_fade::level(0,x,i,n);
 assert(v>=last && v<=x && opd_fade::level(x,0,n-i,n)==v);last=v;
 }assert(last==x);}
 puts("fade PASS");
 for(int rot=0;rot<4;rot++)for(int t=0;t<4;t++){
 HbpEngineState s{};initHbpEngine(s);s.cfg.displayRotation=rot; HbpFrameOutput o{};
 for(int i=0;i<=100;i++){
 int d[1536]={};int k=15*48+22;
 int a=t==0?(i==0?135:0):t==1?(i<3?240:96):t==2?240:70;
 if(i==100)a=0;
 d[k]=a;d[k-1]=d[k+1]=d[k-48]=d[k+48]=a*3/4;
 processHbpFrame(s,d,32,48,100+i*8,o);
 int expect=t==0?i==0:t==1?i<10:t==2?i<100:0;
 if(o.count!=expect){printf("fail test=%d i=%d count=%u expected=%d\n",t,i,o.count,expect);return 1;}
 }}
 puts("PASS tap, weak tail release, 800ms hold, noise, four rotations");
}
