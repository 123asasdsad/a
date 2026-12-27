// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <initializer_list>
#include "Opd2515TouchProto.h"
#include "Opd2515TouchHbp.h"
#include <cstdio>
using namespace opd2515_touch;
int main(){
 int bad=0;
 for(int t=8;t<12;t++){
 int fail=0;
 for(int rot=0;rot<4;rot++)for(int dt:{5,8,12,16})for(int r=5;r<30;r+=6)for(int c=6;c<45;c+=8){
 HbpEngineState s{};initHbpEngine(s);s.cfg.displayRotation=rot;HbpFrameOutput o{};
 TouchSlotState st;initTouchSlotState(st);
 int downs=0, ups=0, firstUp=-1;bool down=false;
 for(int ms=0;ms<=860;ms+=dt){
 int d[1536]={};int k=r*48+c;
 int a=ms<48?240:96;
 if(t==1 && ms>=48&&ms%48<dt)a=123;
 if(t==2 && ms>=48&&ms<200)a=136;
 if(t==3 && ms>=200&&ms<256)a=235;
 if(t==4)a=240;
 if(t==5)a=145;
 if(t==6 && ms>=48)a=0;
 if(t==7)a=ms<32?0:75;
 if(t==8)a=ms<48||ms>=88?240:96;
 if(t==9)a=ms<320?240:96;
 if(t==10)a=ms<48?240:ms<80?96:125;
 if(t==11){if(ms>=48)k++;a=ms<144?240:96;}
 if(ms>=800)a=0;
 d[k]=a;d[k-1]=d[k+1]=d[k-48]=d[k+48]=a*3/4;
 processHbpFrame(s,d,32,48,0xffffffd0u+ms,o);
 uint8_t rep[kTouchReportLen]={};
 if(!encodeTouchReportEx(st,o.count,o.xs,o.ys,o.ids,o.strengths,o.widths01Mm,o.heights01Mm,o.cancelMask,ms*10,rep))continue;
 bool x=rep[1]&kFlagTip;
 if(x&&!down)downs++;
 if(!x&&down){ups++;if(firstUp<0)firstUp=ms;}
 down=x;}
 int want=t==3?2:t==7?0:1;
 if(downs!=want||ups!=want||(t<4&&firstUp>280)||((t>=8)&&firstUp<800))fail++;
 }
 printf("%d: %d/400 failed\n",t,fail);bad+=fail;}
 return !!bad;}
