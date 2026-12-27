// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "ShengAudioReach.h"
#include "ShengGpr.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    uint8_t buf[513], *packet = buf + 1;
    GprPacket p = {.dst_domain=GPR_DOMAIN_APPS,.src_domain=GPR_DOMAIN_ADSP,
                   .src_port=21,.dst_port=9,.token=123,.opcode=AR_OP_MODULE_EVENT};
    ArAnswer a;
    uint32_t payload[] = {AR_EVENT_DETECTION_INFO,28,24u<<16,0x2001,16,100,0,5000,0};
    uint32_t n = gpr_encode(packet,512,&p,payload,sizeof payload);
    assert(n == 60 && ar_parse(packet,n,&a)==ArDetectionReport && a.status==0);
    for (unsigned i=0;i<n;i++) assert(ar_parse(packet,i,&a)==ArBad);
    packet[32]=1;
    assert(ar_parse(packet,n,&a)==ArDetectionReport && a.status==1);
    packet[32]=2;
    assert(ar_parse(packet,n,&a)==ArBad);
    packet[32]=0;
    for (unsigned i=0;i<65536;i++) {
        packet[40]=i; packet[41]=i>>8;
        assert(ar_parse(packet,n,&a)==(i==16 ? ArDetectionReport:ArBad));
    }
    packet[40]=16;packet[41]=0;packet[43]=255;
    assert(ar_parse(packet,n,&a)==ArBad);
    packet[24]=0;
    assert(ar_parse(packet,n,&a)==ArModuleEvent);
    packet[28]=27;
    assert(ar_parse(packet,n,&a)==ArBad);
    packet[28]=28;packet[5]=GPR_DOMAIN_MODEM;
    assert(ar_parse(packet,n,&a)==ArBad);
    p.src_domain=GPR_DOMAIN_ADSP;
    p.opcode=GPR_OP_BASIC_RESULT;
    uint32_t ok[]={AR_OP_GRAPH_START,0};
    n=gpr_encode(packet,512,&p,ok,sizeof ok);
    assert(ar_parse(packet,n,&a)==ArBasicResult && a.result_opcode==AR_OP_GRAPH_START && a.status==0);
    p.opcode=AR_OP_READ_DONE;
    uint32_t read[]={0,12,1,5,960,0};
    n=gpr_encode(packet,512,&p,read,sizeof read);
    assert(ar_parse(packet,n,&a)==ArReadDone && a.data_bytes==960 && a.address==0x10000000cULL);
    puts("PASS module event framing, lengths, domains, command and capture replies");
}
