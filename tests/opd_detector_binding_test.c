// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "ShengAudioReach.h"
#include "ShengGpr.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    ArDetectorBinding b = {0};
    uint8_t cmd[64], buf[128];
    GprPacket p = {.src_domain=GPR_DOMAIN_ADSP,.dst_domain=GPR_DOMAIN_APPS,
        .src_port=0x6012,.dst_port=42,.token=22,.opcode=GPR_OP_BASIC_RESULT};
    uint32_t ack[]={AR_OP_REGISTER_EVENTS,0};
    uint32_t report[]={AR_EVENT_DETECTION_INFO,20,16u<<16,0x2002,8,10,0};
    for(unsigned i=0;i<64;i++){
        assert(!ar_detector_request(&b,cmd,i,42,0x6012,22,1));
        assert(b.state==ArDetached);
    }
    assert(!ar_detector_request(&b,cmd,64,42,AR_APM_IID,22,1));
    assert(ar_detector_request(&b,cmd,64,42,0x6012,22,1)==64);
    GprPacket c;
    assert(gpr_decode(cmd,64,&c)==GprOk && c.opcode==AR_OP_REGISTER_EVENTS);
    assert(c.dst_port==0x6012 && c.src_port==42 && c.token==22 && c.payload[12]==24 && c.payload[24]==1);
#define RX(body) ar_detector_receive(&b,buf,gpr_encode(buf,sizeof buf,&p,body,sizeof body))
    p.opcode=AR_OP_MODULE_EVENT;assert(RX(report)==ArIgnored);
    p.opcode=GPR_OP_BASIC_RESULT;p.token=21;assert(RX(ack)==ArIgnored);
    p.token=22;ack[1]=1;assert(RX(ack)==ArRejected && b.state==ArDetached);
    assert(ar_detector_request(&b,cmd,64,42,0x6012,23,1)==64);
    ack[1]=0;assert(RX(ack)==ArIgnored);
    p.token=23;assert(RX(ack)==ArConfirmed);
    p.opcode=AR_OP_MODULE_EVENT;assert(RX(report)==ArReport);
    p.src_port++;assert(RX(report)==ArIgnored);p.src_port--;
    p.dst_port++;assert(RX(report)==ArIgnored);p.dst_port--;
    p.token--;assert(RX(report)==ArIgnored);p.token++;
    report[2]++;assert(RX(report)==ArIgnored);report[2]--;
    assert(ar_detector_request(&b,cmd,64,42,0x6012,24,0)==64 && cmd[48]==0);
    assert(RX(report)==ArIgnored);
    p.opcode=GPR_OP_BASIC_RESULT;p.token=24;ack[1]=1;
    assert(RX(ack)==ArRejected && b.state==ArRegistered);
    assert(ar_detector_request(&b,cmd,64,42,0x6012,25,0)==64);
    ack[1]=0;p.token++;assert(RX(ack)==ArConfirmed && b.state==ArDetached);
    p.opcode=AR_OP_MODULE_EVENT;p.token=23;assert(RX(report)==ArIgnored);
    puts("PASS registration, stale replies, endpoint filtering, shutdown and error recovery");
}
