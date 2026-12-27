// SPDX-License-Identifier: BSD-2-Clause-Patent
#import <Foundation/Foundation.h>
#import <CoreAudio/CoreAudio.h>
#include <unistd.h>
static AudioObjectID device(NSString *uid){
 AudioObjectID d=0; UInt32 n=sizeof d;
 AudioObjectPropertyAddress a={kAudioHardwarePropertyTranslateUIDToDevice,kAudioObjectPropertyScopeGlobal,0};
 AudioObjectGetPropertyData(1,&a,sizeof uid,&uid,&n,&d);return d;
}
int main(int argc,char **argv){@autoreleasepool{
 NSString *uid=@"org.unixnu.local.OPD2515.SiriMic";
 AudioObjectID m=device(@"Mic"),d=device(uid),cur=0; UInt32 n=4;
 AudioObjectPropertyAddress a={kAudioHardwarePropertyDefaultInputDevice,kAudioObjectPropertyScopeGlobal,0};
 if(!m||AudioObjectGetPropertyData(1,&a,0,NULL,&n,&cur))return 1;
 printf("mic=%u test=%u selected=%u\n",m,d,cur);
 if(argc!=2)return 0;
 if(!strcmp(argv[1],"restore")){
 if(!d)return 0;
 if(cur==d && AudioObjectSetPropertyData(1,&a,0,NULL,4,&m))return 2;
 sleep(1);
 return AudioHardwareDestroyAggregateDevice(d)!=0;
 }
 if(d||cur!=m||strcmp(argv[1],"test"))return 3;
 NSDictionary *cfg=@{@"uid":uid,@"name":@"OPPO Pad Mini Siri Microphone",@"subdevices":@[@{@"uid":@"Mic"}],@"master":@"Mic",@"private":@0};
 OSStatus e=AudioHardwareCreateAggregateDevice((CFDictionaryRef)cfg,&d);
 if(e||!d){printf("error %d\n",e);return 4;}
 sleep(2);
 if(AudioObjectSetPropertyData(1,&a,0,NULL,4,&d)){AudioHardwareDestroyAggregateDevice(d);return 5;}
 sleep(1);
 return 0;
}}
