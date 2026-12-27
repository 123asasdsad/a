// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <initializer_list>
#include <CoreAudio/CoreAudio.h>
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
static int step,failAt,live;
bool fail(){return ++step==failAt;}
struct Obj {
 int refs=1;
 Obj(){++live;}
 virtual ~Obj(){--live;}
 void release(){if(--refs==0)delete this;}
};
Obj flag;
Obj *kOSBooleanTrue=&flag;
struct OSNumber:Obj{
 uint32_t v;
 static OSNumber*withNumber(uint32_t a,int bits){
  assert(bits==32);if(fail())return nullptr;
  auto p=new OSNumber;p->v=a;return p;
 }
};
struct OSString:Obj{
 std::string v;
 static OSString* withCString(const char *s){
  if(fail())return nullptr;auto p=new OSString;p->v=s;return p;
 }
};
struct OSDictionary:Obj{
 std::map<std::string,Obj*> entries;
 ~OSDictionary(){for(auto& e:entries)e.second->release();}
 static OSDictionary*withCapacity(int){return fail()?nullptr:new OSDictionary;}
 bool setObject(const char*k,Obj*v){
  if(fail())return false;assert(v&&!entries.count(k));++v->refs;entries[k]=v;return true;
 }
 uint32_t num(const char*k){return dynamic_cast<OSNumber*>(entries.at(k))->v;}
};
struct OSArray:Obj {
 Obj *obj=nullptr;
 ~OSArray(){if(obj)obj->release();}
 static OSArray*withCapacity(int){return fail()?nullptr:new OSArray;}
 bool setObject(Obj*v){if(fail())return false;assert(!obj);obj=v;++v->refs;return true;}
};
#define OSSafeReleaseNULL(x) do { if(x) (x)->release(); (x)=nullptr; }while(0)
#include "Opd2515AudioSource.h"
int main(){
 for(bool input:{true,false}){
  step=failAt=0;auto d=opd_source::make(input);
  assert(d&&d->entries.size()==10&&d->num("control ID")==3);
  assert(d->num("base class")==kAudioSelectorControlClassID&&d->num("class")==kAudioDataSourceControlClassID);
  assert(d->num("scope")== (input?kAudioObjectPropertyScopeInput:kAudioObjectPropertyScopeOutput));
  assert(d->num("element")==kAudioObjectPropertyElementMain&&d->entries.at("read only")==&flag);
  auto item=dynamic_cast<OSDictionary*>(dynamic_cast<OSArray*>(d->entries.at("selectors"))->obj);
  assert(item->num("value")==d->num("value")&&item->num("value")== (input?'imic':'ispk'));
  assert(item->entries.at("name")==d->entries.at("name"));
  d->release();assert(live==1&&flag.refs==1);
  int steps=step;
  for(int i=1;i<=steps;i++){step=0;failAt=i;assert(!opd_source::make(input));assert(live==1&&flag.refs==1);}
  printf("PASS %s selector and %d failure paths\n",input?"input":"output",steps);
 }
}
