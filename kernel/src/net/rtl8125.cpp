// SPDX-License-Identifier: GPL-2.0-only
// ЫвакОС - драйвер Realtek RTL8125B 2.5GbE: DMA с опросом, прошивка PHY, согласование линка.
// Последовательности регистров и PHY взяты из Linux v6.12 r8169_main.c,
// r8169_phy_config.c и r8169_firmware.c (Realtek и соавторы).
#include "internal.hpp"
#include "../drivers/pci.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/pit.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"

extern "C" const yvak::u8 yvak_rtl8125_fw[], yvak_rtl8125_fw_end[];
namespace yvak::net {
namespace {
constexpr int N = 128, BUF = 2048, DATA_PAGES = N*BUF/4096;
constexpr u32 OWN = 1u<<31, EOR = 1u<<30, FIRST = 1u<<29, LAST = 1u<<28;
struct Desc { u32 flags, vlan; u64 address; };
static_assert(sizeof(Desc) == 16);
struct Nic {
    Netif net;
    volatile u8* mmio = nullptr;
    u64 rxPhys = 0, txPhys = 0, rxData = 0, txData = 0;
    volatile Desc *rx = nullptr, *tx = nullptr;
    int rxHead = 0, txHead = 0;
    u32 phyBase = 0xa400;
    bool ioOk = true;
};
Nic cards[2]; int used = 0;
u8 r8(Nic& n, u32 reg) { return n.mmio[reg]; }
u16 r16(Nic& n, u32 reg) { return *reinterpret_cast<volatile u16*>(n.mmio+reg); }
u32 r32(Nic& n, u32 reg) { return *reinterpret_cast<volatile u32*>(n.mmio+reg); }
void w8(Nic& n, u32 reg, u8 v) { n.mmio[reg]=v; }
void w16(Nic& n, u32 reg, u16 v) { *reinterpret_cast<volatile u16*>(n.mmio+reg)=v; }
void w32(Nic& n, u32 reg, u32 v) { *reinterpret_cast<volatile u32*>(n.mmio+reg)=v; }
void pauseMs(u32 ms) {
    u64 start=pit::ticks(), hz=pit::hz() ? pit::hz() : 1000;
    while ((pit::ticks()-start)*1000/hz < ms) asm volatile("pause");
}
bool waitBit(Nic& n, u32 reg, u32 mask, bool set) {
    for (int i=0;i<10000;++i) {
        if (!!(r32(n,reg)&mask)==set) return true;
        for (int j=0;j<50;++j) asm volatile("pause");
    }
    n.ioOk=false; return false;
}
u16 macRead(Nic& n, u16 reg) { w32(n,0xb0,(u32)reg<<15); return (u16)r32(n,0xb0); }
void macWrite(Nic& n,u16 reg,u16 val) { w32(n,0xb0,0x80000000u|((u32)reg<<15)|val); }
void macMod(Nic& n,u16 reg,u16 clear,u16 set) { macWrite(n,reg,(macRead(n,reg)&~clear)|set); }
u16 phyRead(Nic& n,u16 reg) {
    w32(n,0xb8,(u32)reg<<15);
    return waitBit(n,0xb8,OWN,true) ? (u16)r32(n,0xb8) : 0xffff;
}
void phyWrite(Nic& n,u16 reg,u16 val) {
    w32(n,0xb8,OWN|((u32)reg<<15)|val); waitBit(n,0xb8,OWN,false);
}
u16 pageReg(u16 page, int reg) { return page ? (u16)(page*16+(reg-16)*2) : (u16)(0xa400+reg*2); }
void phyMod(Nic& n,u16 page,int reg,u16 clear,u16 set) {
    u16 addr=pageReg(page,reg); phyWrite(n,addr,(phyRead(n,addr)&~clear)|set);
}
void parameter(Nic& n,u16 address,u16 value) {
    phyWrite(n,pageReg(0xa43,0x13),address); phyWrite(n,pageReg(0xa43,0x14),value);
}
u32 le32(const u8* p) { return p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24); }
bool firmware(Nic& n) {
    const u8* fw=yvak_rtl8125_fw; u64 size=yvak_rtl8125_fw_end-fw;
    if (size<45 || le32(fw)!=0) return false;
    u8 sum=0; for (u64 i=0;i<size;++i) sum+=fw[i]; if (sum) return false;
    u32 start=le32(fw+36), count=le32(fw+40);
    if (start>size || count>(size-start)/4) return false;
    u16 data=0; u32 reads=0; bool mac=false; int pc=0;
    u64 deadline=nowMs()+10000;
    for (int steps=0;pc<(int)count && steps<1000000;++steps) {
        if (pc<0 || nowMs()>deadline || !n.ioOk) return false;
        u32 op=le32(fw+start+pc*4), reg=(op>>16)&0xfff; u16 val=(u16)op;
        int next=pc+1;
        u16 address=(u16)(n.phyBase+(mac ? reg : (n.phyBase==0xa400 ? reg : reg-16)*2));
        switch (op>>28) {
        case 0: data=mac ? macRead(n,address) : phyRead(n,address); ++reads; break;
        case 1: data|=val; break;
        case 2: data&=val; break;
        case 3: next=pc-(int)reg; break;
        case 4: if(val>1)return false; mac=val; break;
        case 7: reads=0; break;
        case 8: case 12:
            if ((op>>28)==12) val=data;
            if(reg==31) n.phyBase=(mac || val) ? (u32)val<<4 : 0xa400;
            else if(mac) macWrite(n,address,val); else phyWrite(n,address,val);
            break;
        case 9: if(reads==val) ++next; break;
        case 10: if(data==val) next+=(int)reg; break;
        case 11: if(data!=val) next+=(int)reg; break;
        case 13: next+=(int)reg; break;
        case 14: if(val>1000)return false; pauseMs(val); break;
        default: return false;
        }
        if(next<0 || next>(int)count)return false;
        pc=next;
    }
    n.phyBase=0xa400;
    if(pc!=(int)count || !n.ioOk)return false;
    for(int i=0;i<60;++i) { if(!(phyRead(n,0xa400)&0x8000))return n.ioOk; pauseMs(10); }
    return false;
}
void setupPhy(Nic& n) {
    phyMod(n,0xa44,0x11,0,0x0800); phyMod(n,0xac4,0x13,0xf0,0x90); phyMod(n,0xad3,0x10,3,1);
    phyWrite(n,pageReg(0xb87,0x16),0x80f5); phyWrite(n,pageReg(0xb87,0x17),0x760e);
    phyWrite(n,pageReg(0xb87,0x16),0x8107); phyWrite(n,pageReg(0xb87,0x17),0x360e);
    phyWrite(n,pageReg(0xb87,0x16),0x8551); phyMod(n,0xb87,0x17,0xff00,0x0800);
    phyMod(n,0xbf0,0x10,0xe000,0xa000); phyMod(n,0xbf4,0x13,0xf00,0x300);
    for(u16 reg=0x8044;reg<=0x807a;reg+=6)parameter(n,reg,0x2417);
    phyMod(n,0xa4c,0x15,0,0x40); phyMod(n,0xbf8,0x12,0xe000,0xa000);
    phyMod(n,0xa5b,0x12,0x8000,0); phyMod(n,0xa43,0x10,4,0);
    phyMod(n,0xa6d,0x12,1,0); phyMod(n,0xa6d,0x14,0x10,0);
    phyMod(n,0xa42,0x14,0x80,0); phyMod(n,0xa4a,0x11,0x200,0);
    // Объявляем 10/100/1000/2500 полный дуплекс и перезапускаем согласование.
    phyMod(n,0,4,0x0de0,0x0540); phyMod(n,0,9,0x0300,0x0200);
    phyMod(n,0xa5d,0x12,0,0x80);
    phyMod(n,0,0,0x2c00,0x1200);
}
void setupMac(Nic& n) {
    w8(n,0x50,0xc0); // открыть запись конфигурации
    w8(n,0x53,r8(n,0x53)&~0x80); w8(n,0x56,r8(n,0x56)&~1);
    macMod(n,0xe092,0xff,0);
    w8(n,0x54,r8(n,0x54)&~2); // не уходить в L2/L3
    w8(n,0x34,0); w16(n,0x7a,0);
    for(u32 r=0xa00;r<0xa80;r+=4)w32(n,r,0);
    const u16 ephy[][2]={{0x0b,0xa908},{0x1e,0x20eb},{0x4b,0xa908},{0x5e,0x20eb}};
    for(const auto& e:ephy) { w32(n,0x80,OWN|((u32)(e[0]&31)<<16)|e[1]); waitBit(n,0x80,OWN,false); }
    const u16 ephyRegs[] = {0x22,0x62};
    for(u16 reg:ephyRegs) {
        w32(n,0x80,(u32)(reg&31)<<16); waitBit(n,0x80,OWN,true);
        u16 v=(r32(n,0x80)&~0x30)|0x20;
        w32(n,0x80,OWN|((u32)(reg&31)<<16)|v); waitBit(n,0x80,OWN,false);
    }
    w16(n,0x382,0x221b); w8(n,0x4500,0); w16(n,0x4800,0);
    macMod(n,0xd40a,0x10,0); w8(n,0x52,r8(n,0x52)&~0x10);
    macWrite(n,0xc140,0xffff); macWrite(n,0xc142,0xffff);
    const u16 changes[][3]={
        {0xd3e2,0x0fff,0x03a9},{0xd3e4,0xff,0},{0xe860,0,0x80},{0xeb58,1,0},
        {0xe614,0x0700,0x0200},{0xe63e,0x0c30,0},{0xc0b4,0,0x0c},
        {0xeb6a,0xff,0x33},{0xeb50,0x3e0,0x40},{0xe056,0xf0,0x30},
        {0xe040,0x1000,0},{0xea1c,7,1},{0xe0c0,0x4f0f,0x4403},
        {0xe052,0x80,0x68},{0xd430,0xfff,0x47f}};
    for(const auto& c:changes)macMod(n,c[0],c[1],c[2]);
    macMod(n,0xeb54,0,1); pauseMs(1); macMod(n,0xeb54,1,0);
    w16(n,0x1880,r16(n,0x1880)&~0x30); macWrite(n,0xe098,0xc302);
    for(int i=0;i<10 && (macRead(n,0xe00e)&0x2000);++i)pauseMs(1);
    // EEE выключен, пока у сетевого стека нет политики питания линка.
    macMod(n,0xe040,3,0); w32(n,0xf0,r32(n,0xf0)&~(1u<<19));
    w16(n,0xe0,0); // без разгрузки, снятия VLAN и группировки прерываний
    w16(n,0xda,BUF); w16(n,0x6048,1546);
    w32(n,0x24,n.txPhys>>32); w32(n,0x20,(u32)n.txPhys);
    w32(n,0xe8,n.rxPhys>>32); w32(n,0xe4,(u32)n.rxPhys);
    w32(n,0x08,0xffffffff); w32(n,0x0c,0xffffffff);
    w8(n,0x50,0); w8(n,0x37,0x0c);
    w32(n,0x40,(3u<<24)|(7u<<8)|(1u<<7));
    w32(n,0x44,(8u<<27)|(7u<<8)|(1u<<11)|0x0e); // unicast, multicast, broadcast
}
bool send(Netif* f,const u8* data,int length) {
    auto& n=*static_cast<Nic*>(f->drv);
    if(length<14 || length>1518 || !f->link)return false;
    auto& d=n.tx[n.txHead]; if(d.flags&OWN)return false;
    auto* buffer=static_cast<u8*>(pmm::phys2virt(n.txData))+n.txHead*BUF;
    memcpy(buffer,data,length);
    int len=length<60 ? 60 : length; if(len>length)memset(buffer+length,0,len-length);
    d.vlan=0; asm volatile("sfence" ::: "memory");
    d.flags=OWN|FIRST|LAST|(n.txHead==N-1 ? EOR:0)|(u32)len;
    asm volatile("sfence" ::: "memory");
    n.txHead=(n.txHead+1)%N; w16(n,0x90,1); return true;
}
int poll(Netif* f,u8* buffer,int cap) {
    auto& n=*static_cast<Nic*>(f->drv);
    for(int guard=0;guard<N;++guard) {
        auto& d=n.rx[n.rxHead]; u32 flags=d.flags; if(flags&OWN)return 0;
        asm volatile("lfence" ::: "memory");
        int length=(flags&0x3fff)-4;
        bool valid=(flags&(FIRST|LAST))==(FIRST|LAST) && !(flags&(1u<<21)) && length>=14 && length<=cap && length<=BUF-4;
        if(valid)memcpy(buffer,static_cast<u8*>(pmm::phys2virt(n.rxData))+n.rxHead*BUF,length);
        else ++f->rxDrops;
        d.vlan=0; asm volatile("sfence" ::: "memory");
        d.flags=OWN|(n.rxHead==N-1 ? EOR:0)|BUF;
        n.rxHead=(n.rxHead+1)%N;
        if(valid)return length;
    }
    return 0;
}
void tick(Netif* f) {
    auto& n=*static_cast<Nic*>(f->drv);
    f->link=(r16(n,0x6c)&2)!=0;
    w32(n,0x3c,r32(n,0x3c)); // сбросить статус, прерывания остаются замаскированы
}
void release(Nic& n) {
    // Останавливаем DMA до того, как вернуть его страницы.
    w32(n,0x38,0); w8(n,0x37,0x10);
    bool stopped=false;
    for(int i=0;i<100;++i) { if(!(r8(n,0x37)&0x10)) {stopped=true;break;} pauseMs(1); }
    if(!stopped)return;
    if(n.rxPhys)pmm::free(n.rxPhys); if(n.txPhys)pmm::free(n.txPhys);
    if(n.rxData)for(int i=0;i<DATA_PAGES;++i)pmm::free(n.rxData+i*4096);
    if(n.txData)for(int i=0;i<DATA_PAGES;++i)pmm::free(n.txData+i*4096);
    n.rxPhys=n.txPhys=n.rxData=n.txData=0;
}
bool start(Nic& n,const pci::Device& d) {
    u32 barLow=pci::read32(d.bus,d.slot,d.func,0x18);
    if(barLow&1)return false;
    u64 base=pci::bar(d,2); if(!base)return false;
    pci::enableBusMaster(d);
    n.mmio=static_cast<volatile u8*>(vmm::mapMmio(base,0x10000)); if(!n.mmio)return false;
    u32 xid=(r32(n,0x40)>>20)&0xfcf;
    if((xid&0x7cf)!=0x641) { klog::f("rtl8125: XID %03x пока не поддержан\n",xid); return false; }
    w32(n,0x38,0); w8(n,0x37,0x10);
    bool reset=false;
    for(int i=0;i<100;++i) { if(!(r8(n,0x37)&0x10)) {reset=true;break;} pauseMs(1); }
    if(!reset)return false;
    for(int i=0;i<6;++i)n.net.mac[i]=r8(n,0x19e0+i);
    u8 any=0; for(u8 b:n.net.mac)any|=b;
    if(!any || (n.net.mac[0]&1))return false;
    w8(n,0x50,0xc0); w32(n,4,n.net.mac[4]|((u32)n.net.mac[5]<<8)); w32(n,0,le32(n.net.mac)); w8(n,0x50,0);
    w8(n,0x6f,r8(n,0x6f)|0xc0);
    phyMod(n,0,0,0x0800,0);
    if(!firmware(n)) {klog::f("rtl8125: ошибка прошивки PHY\n");release(n);return false;}
    setupPhy(n); if(!n.ioOk) {release(n);return false;}
    n.rxPhys=pmm::alloc(); n.txPhys=pmm::alloc();
    n.rxData=pmm::allocContiguous(DATA_PAGES); n.txData=pmm::allocContiguous(DATA_PAGES);
    if(!n.rxPhys || !n.txPhys || !n.rxData || !n.txData) {release(n);return false;}
    n.rx=static_cast<volatile Desc*>(pmm::phys2virt(n.rxPhys)); n.tx=static_cast<volatile Desc*>(pmm::phys2virt(n.txPhys));
    memset(const_cast<Desc*>(n.rx),0,4096); memset(const_cast<Desc*>(n.tx),0,4096);
    for(int i=0;i<N;++i) {
        n.rx[i].address=n.rxData+(u64)i*BUF; n.rx[i].flags=OWN|(i==N-1?EOR:0)|BUF;
        n.tx[i].address=n.txData+(u64)i*BUF; n.tx[i].flags=(i==N-1?EOR:0);
    }
    asm volatile("sfence" ::: "memory");
    setupMac(n); if(!n.ioOk) {release(n);return false;}
    memcpy(n.net.desc,"Realtek RTL8125B 2.5GbE",23);
    n.net.drv=&n; n.net.send=send; n.net.poll=poll; n.net.tick=tick;
    tick(&n.net);
    klog::f("rtl8125: %02x:%02x.%x, XID %03x, DMA готова\n",d.bus,d.slot,d.func,xid);
    return true;
}
}
void rtl8125Probe() {
    pci::Device devices[16]; int count=pci::findAll(2,0,0xff,devices,16);
    for(int i=0;i<count && used<2;++i) {
        const auto& d=devices[i]; if(d.vendor!=0x10ec || d.device!=0x8125)continue;
        Nic& n=cards[used]; n=Nic{};
        if(start(n,d)) {if(addIf(&n.net)>=0)++used;else release(n);}
        else klog::f("rtl8125: не удалось запустить %02x:%02x.%x\n",d.bus,d.slot,d.func);
    }
}
}
