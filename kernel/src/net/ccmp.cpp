#include "ccmp.hpp"
#include "../lib/string.h"
#include <bearssl.h>
namespace yvak::net::ccmp {
namespace {
int header(const u8* f,int len) {
    if(len<24 || (f[0]&0x0c)!=8 || (f[1]&3)==3 || (f[1]&0x80))return 0;
    int n=(f[0]&0x80)?26:24; return len>=n?n:0;
}
void context(br_ccm_context& c,br_aes_ct_ctrcbc_keys& aes,const u8 key[16],const u8* f,int h,u64 pn,int len) {
    u8 aad[24],nonce[13];
    aad[0]=f[0]&0x8f;aad[1]=(f[1]&0xc7)|0x40;
    memcpy(aad+2,f+4,18);aad[20]=f[22]&15;aad[21]=0;
    int n=22;nonce[0]=0;
    if(h==26) {aad[22]=f[24]&15;aad[23]=0;nonce[0]=aad[22];n=24;}
    memcpy(nonce+1,f+10,6);
    for(int i=0;i<6;++i)nonce[7+i]=(u8)(pn>>(40-i*8));
    br_aes_ct_ctrcbc_init(&aes,key,16);br_ccm_init(&c,&aes.vtable);
    br_ccm_reset(&c,nonce,13,n,len,8);br_ccm_aad_inject(&c,aad,n);br_ccm_flip(&c);
}
}
int seal(const u8 key[16],u64 pn,int keyId,u8* f,int len,int cap) {
    int h=header(f,len);
    if(!h || len>cap-16 || !pn || pn>0xffffffffffffull || keyId<0 || keyId>3)return -1;
    memmove(f+h+8,f+h,len-h);f[1]|=0x40;
    u8* iv=f+h;iv[0]=pn;iv[1]=pn>>8;iv[2]=0;iv[3]=(keyId<<6)|0x20;
    for(int i=0;i<4;++i)iv[4+i]=pn>>(16+i*8);
    br_ccm_context c;br_aes_ct_ctrcbc_keys aes;context(c,aes,key,f,h,pn,len-h);
    br_ccm_run(&c,1,f+h+8,len-h);br_ccm_get_tag(&c,f+len+8);return len+16;
}
int open(const u8 key[16],u8* f,int len,u64& pn) {
    int h=header(f,len);if(!h || len<h+16 || !(f[1]&0x40))return -1;
    const u8* iv=f+h;if(iv[2] || (iv[3]&0x3f)!=0x20)return -1;
    u64 number=iv[0]|((u64)iv[1]<<8);for(int i=0;i<4;++i)number|=(u64)iv[4+i]<<(16+i*8);
    if(!number)return -1;
    br_ccm_context c;br_aes_ct_ctrcbc_keys aes;context(c,aes,key,f,h,number,len-h-16);
    br_ccm_run(&c,0,f+h+8,len-h-16);
    if(!br_ccm_check_tag(&c,f+len-8)) {memset(f+h+8,0,len-h-16);return -1;}
    memmove(f+h,f+h+8,len-h-16);f[1]&=~0x40;pn=number;return len-16;
}
}
