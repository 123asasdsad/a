// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <initializer_list>
#include "OpdSmooth.h"
#include "Opd2515AudioVolume.h"
#include <cassert>
#include <cstdio>
using namespace opd_smooth;
int main(){
 for(int x=-32768;x<=32767;x++){
 assert(scale(x,iceaud::gainQ24(64,false))==x);
 assert(scale(x,iceaud::gainQ24(64,true))==0);
 assert(scale(x,iceaud::gainQ24(0,false))==0);}
 for(unsigned a=175;a<=3515;a+=5)for(unsigned b=175;b<=3515;b+=5){
 unsigned n=steps(a,b),p=a;assert(n>=9&&n<=135);
 for(unsigned i=1;i<=n;i++){unsigned v=linear(a,b,i,n);assert(a<b?(v>=p&&v<=b):(v<=p&&v>=b));p=v;}assert(p==b);}
 puts("PASS 65536 signed PCM samples, mute, full gain, linear brightness endpoints and monotonicity");}
