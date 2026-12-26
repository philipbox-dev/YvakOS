// ЫвакОС - драйвер USB Wi-Fi Ralink RT3070 (1T1R, 2.4 ГГц): пассивный поиск, открытые сети и WPA2-PSK CCMP.
// Инициализация регистров по OpenBSD run(4) (Damien Bergamini, Kevin Lo).
// Исходные определения регистров и лицензия лежат в kernel/third_party/rt3070.
#include "rt3070.hpp"
#include "internal.hpp"
#include "wifi.hpp"
#include "wpa.hpp"
#include "ccmp.hpp"
#include "../drivers/hwinfo.hpp"
#include "../cpu/pit.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
namespace {
using uint8_t=yvak::u8;using uint16_t=yvak::u16;using uint32_t=yvak::u32;
enum ieee80211_phytype {IEEE80211_T_DS,IEEE80211_T_OFDM};
#define __packed __attribute__((packed))
#include "../../third_party/rt3070/rt2860reg.h"
#undef __packed
}
extern "C" const yvak::u8 yvak_rt3070_fw[],yvak_rt3070_fw_end[];
namespace yvak::net::rt3070 {
namespace {
Transport io{};bool found=false,ok=false,radio=true,efuse=false;
const char* state="Не подключён";
Netif nif;Lock queueLock;
struct Packet {int length=0;u32 flags=0;int rssi=0;u8 data[2048];};
Packet rxq[32],txq[32];int rxHead=0,rxCount=0,txHead=0,txCount=0;
int command=0;wifi::Ap requested,ap;u8 requestedPmk[32];
int phase=0,scanChannel=0,currentChannel=1;u64 deadline=0,lastRx=0;
u16 sequence=0,revision=0;u8 eeprom[512],frequency=0,lna=0,filter=0x1f;bool extLna=false;
wpa::Handshake handshake;bool keys=false;u8 pairKey[16],groupKeys[4][16];bool haveGroup[4]={};
u64 txPn=0,rxPn[17]={},groupPn[4][17]={};
const u8 rates[]={0x82,0x84,0x8b,0x96,12,18,24,36,48,72,96,108};
u16 le16(const u8* p){return p[0]|((u16)p[1]<<8);}
u32 le32(const u8* p){return p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
void put16(u8* p,u16 v){p[0]=v;p[1]=v>>8;}
void put32(u8* p,u32 v){for(int i=0;i<4;++i)p[i]=v>>(8*i);}
void delay(u32 ms){u64 t=nowMs();while(nowMs()-t<ms)asm volatile("pause");}
bool ctl(u8 type,u8 req,u16 value,u16 index,void* data,u16 length){
    if(!ok)return false;
    if(!io.control(io.context,type,req,value,index,data,length))ok=false;
    return ok;
}
u32 read(u16 reg){u8 b[4];return ctl(0xc0,RT2870_READ_REGION_1,0,reg,b,4)?le32(b):0xffffffff;}
void write(u16 reg,u32 val){ctl(0x40,RT2870_WRITE_2,(u16)val,reg,nullptr,0);ctl(0x40,RT2870_WRITE_2,val>>16,reg+2,nullptr,0);}
void region(u16 reg,const u8* data,int length){
    for(int i=0;i<length && ok;i+=2)ctl(0x40,RT2870_WRITE_2,data[i]|((u16)(i+1<length?data[i+1]:0)<<8),reg+i,nullptr,0);
}
bool idle(u16 reg,u32 mask,int tries=100){
    for(int i=0;i<tries && ok;++i)if(!(read(reg)&mask))return true;
    ok=false;return false;
}
u8 rfRead(u8 reg){if(!idle(RT3070_RF_CSR_CFG,RT3070_RF_KICK))return 0;write(RT3070_RF_CSR_CFG,RT3070_RF_KICK|(reg<<8));idle(RT3070_RF_CSR_CFG,RT3070_RF_KICK);return read(RT3070_RF_CSR_CFG);}
void rfWrite(u8 reg,u8 val){if(idle(RT3070_RF_CSR_CFG,RT3070_RF_KICK))write(RT3070_RF_CSR_CFG,RT3070_RF_WRITE|RT3070_RF_KICK|(reg<<8)|val);}
u8 bbpRead(u8 reg){if(!idle(RT2860_BBP_CSR_CFG,RT2860_BBP_CSR_KICK))return 0;write(RT2860_BBP_CSR_CFG,RT2860_BBP_CSR_READ|RT2860_BBP_CSR_KICK|(reg<<8));idle(RT2860_BBP_CSR_CFG,RT2860_BBP_CSR_KICK);return read(RT2860_BBP_CSR_CFG);}
void bbpWrite(u8 reg,u8 val){if(idle(RT2860_BBP_CSR_CFG,RT2860_BBP_CSR_KICK))write(RT2860_BBP_CSR_CFG,RT2860_BBP_CSR_KICK|(reg<<8)|val);}
void mcu(u8 cmd,u16 value){if(idle(RT2860_H2M_MAILBOX,RT2860_H2M_BUSY)) {write(RT2860_H2M_MAILBOX,RT2860_H2M_BUSY|(0xff<<16)|value);write(RT2860_HOST_CMD,cmd);}}
u16 rom(int word){return le16(eeprom+word*2);}
bool readRom(){
    efuse=(read(RT3070_EFUSE_CTRL)&RT3070_SEL_EFUSE)!=0;
    if(!efuse)return ctl(0xc0,RT2870_EEPROM_READ,0,0,eeprom,sizeof(eeprom));
    for(int address=0;address<512 && ok;address+=16){
        u32 v=read(RT3070_EFUSE_CTRL)&~(RT3070_EFSROM_MODE_MASK|RT3070_EFSROM_AIN_MASK);
        write(RT3070_EFUSE_CTRL,v|(address<<16)|RT3070_EFSROM_KICK);
        if(!idle(RT3070_EFUSE_CTRL,RT3070_EFSROM_KICK))return false;
        if((read(RT3070_EFUSE_CTRL)&0x3f)==0x3f)memset(eeprom+address,0xff,16);
        else for(int j=0;j<16;j+=4)put32(eeprom+address+j,read(RT3070_EFUSE_DATA3-j));
    }
    return ok;
}
void channel(int ch){
    if(ch<1 || ch>13)return;
    rfWrite(2,241+(ch-1)/2);rfWrite(3,(rfRead(3)&~15)|((ch&1)?2:7));rfWrite(6,(rfRead(6)&~3)|2);
    for(int i=0;i<2;++i){int power=eeprom[(i?RT2860_EEPROM_PWR2GHZ_BASE2:RT2860_EEPROM_PWR2GHZ_BASE1)*2+ch-1];if(power>31)power=5;rfWrite(12+i,(rfRead(12+i)&~31)|power);}
    rfWrite(1,(rfRead(1)&~0xfc)|0xf0);rfWrite(23,(rfRead(23)&0x80)|(frequency&0x7f));
    rfWrite(24,(rfRead(24)&0xc0)|filter);rfWrite(31,(rfRead(31)&0xc0)|filter);rfWrite(7,rfRead(7)|1);
    for(int r=62;r<=64;++r)bbpWrite(r,0x37-lna);
    bbpWrite(86,0);bbpWrite(82,extLna?0x62:0x84);bbpWrite(75,extLna?0x46:0x50);bbpWrite(66,0x1c+2*lna);
    write(RT2860_TX_BAND_CFG,(read(RT2860_TX_BAND_CFG)&~6)|4);
    write(RT2860_TX_PIN_CFG,RT2860_RFTR_EN|RT2860_TRSW_EN|RT2860_LNA_PE0_EN|RT2860_PA_PE_G0_EN);
    delay(1);currentChannel=ch;
}
void calibrate(){
    u8 old=rfRead(22),value=(rfRead(24)&0xc0)|7;rfWrite(24,value);rfWrite(22,old|1);bbpWrite(24,0);
    u8 pass=0;for(int i=0;i<100 && ok;++i){bbpWrite(25,0x90);delay(1);pass=bbpRead(55);if(pass)break;}
    if(pass){bbpWrite(24,6);for(int i=0;i<56 && ok;++i){bbpWrite(25,0x90);delay(1);int diff=(int)pass-bbpRead(55);if(diff>0x16){filter=(value&0x3f)>7?(value&0x3f)-1:7;break;}rfWrite(24,++value);}}
    bbpWrite(24,0);rfWrite(22,old&~1);rfWrite(24,(rfRead(24)&0xc0)|filter);
}
bool hardware(){
    u32 version=read(RT2860_ASIC_VER_ID);revision=version;
    if((version>>16)!=0x3070 || !readRom())return false;
    u16 ant=rom(RT2860_EEPROM_ANTENNA);
    if(((ant>>4)&15)!=1 || (ant&15)!=1){state="Нужен RT3070 1T1R";return false;}
    memcpy(nif.mac,eeprom+4,6);u8 any=0;for(u8 b:nif.mac)any|=b;
    if(!any || (nif.mac[0]&1))return false;
    frequency=rom(RT2860_EEPROM_FREQ_LEDS);if(frequency==255)frequency=0;
    lna=rom(RT2860_EEPROM_LNA);if(lna>0x37)lna=0;
    extLna=(rom(RT2860_EEPROM_CONFIG)&4)!=0;
    if(yvak_rt3070_fw_end-yvak_rt3070_fw<4096)return false;
    region(RT2870_FW_BASE,yvak_rt3070_fw,4096);
    write(RT2860_H2M_MAILBOX_CID,0xffffffff);write(RT2860_H2M_MAILBOX_STATUS,0xffffffff);
    ctl(0x40,RT2870_RESET,8,0,nullptr,0);delay(10);
    write(RT2860_H2M_BBPAGENT,0);write(RT2860_H2M_MAILBOX,0);write(RT2860_H2M_INTSRC,0);mcu(RT2860_MCU_CMD_RFRESET,0);
    bool ready=false;for(int i=0;i<1000 && ok;++i){if(read(RT2860_SYS_CTRL)&RT2860_MCU_READY){ready=true;break;}delay(1);}if(!ready)return false;
    idle(RT2860_WPDMA_GLO_CFG,RT2860_TX_DMA_BUSY|RT2860_RX_DMA_BUSY);
    write(RT2860_WPDMA_GLO_CFG,(read(RT2860_WPDMA_GLO_CFG)&0xff0)|RT2860_TX_WB_DDONE);
    write(RT2860_SYS_CTRL,read(RT2860_SYS_CTRL)&~RT2860_PME_OEN);
    write(RT2860_MAC_SYS_CTRL,RT2860_BBP_HRST|RT2860_MAC_SRST);write(RT2860_USB_DMA_CFG,0);
    ctl(0x40,RT2870_RESET,1,0,nullptr,0);write(RT2860_MAC_SYS_CTRL,0);
    for(int i=0;i<5;++i){u32 p=le32(eeprom+RT2860_EEPROM_RPWR*2+i*4);if(p!=0xffffffff)write(RT2860_TX_PWR_CFG(i),p);}
    static const struct {u16 reg;u32 value;} mac[]={RT2870_DEF_MAC};for(const auto& v:mac)write(v.reg,v.value);
    write(RT2860_MAC_ADDR_DW0,le32(nif.mac));write(RT2860_MAC_ADDR_DW1,le16(nif.mac+4)|(0xffu<<16));
    write(RT2860_TX_SW_CFG0,4<<RT2860_DLY_PAPE_EN_SHIFT);
    idle(RT2860_MAC_STATUS_REG,RT2860_RX_STATUS_BUSY|RT2860_TX_STATUS_BUSY);
    write(RT2860_H2M_BBPAGENT,0);write(RT2860_H2M_MAILBOX,0);delay(1);
    ready=false;for(int i=0;i<20 && ok;++i){u8 v=bbpRead(0);if(v && v!=255){ready=true;break;}delay(1);}if(!ready)return false;
    static const u8 bbp[][2]={RT2860_DEF_BBP};for(const auto& v:bbp)bbpWrite(v[0],v[1]);
    bbpWrite(79,0x13);bbpWrite(80,5);bbpWrite(81,0x33);
    write(RT2860_BCN_TIME_CFG,0);
    // Таблицы ключей пустые: шифротекст приходит как есть, CCMP и защиту от повторов считаем сами.
    for(int i=0;i<256;++i){write(RT2860_WCID_ENTRY(i),0);write(RT2860_WCID_ENTRY(i)+4,0);write(RT2860_WCID_ATTR(i),0);}
    for(int i=0;i<4;++i)write(RT2860_SKEY_MODE_0_7+i*4,0);
    write(RT2860_US_CYC_CNT,(read(RT2860_US_CYC_CNT)&~255)|0x1e);
    for(int i=0;i<8;++i){u16 v=rom(RT2860_EEPROM_BBP_BASE+i);if((v>>8) && (v>>8)!=255)bbpWrite(v>>8,v);}
    mcu(RT2860_MCU_CMD_ANTSEL,0);write(RT2860_GPIO_CTRL,(read(RT2860_GPIO_CTRL)&~0x0808));
    u8 rf=rfRead(30);rfWrite(30,rf|0x80);delay(1);rfWrite(30,rf&~0x80);
    static const u8 rfDefaults[][2]={RT3070_DEF_RF};for(const auto& v:rfDefaults)rfWrite(v[0],v[1]);
    if(revision<0x0201)write(RT3070_LDO_CFG0,(read(RT3070_LDO_CFG0)&~0x0f000000)|0x0d000000);
    bbpWrite(4,bbpRead(4)&~0x18);rfWrite(31,rfRead(31)&~0x20);calibrate();
    if(revision<0x0211)rfWrite(27,3);write(RT3070_OPT_14,read(RT3070_OPT_14)|1);
    rf=rfRead(17)&~RT3070_TX_LO1;if(!extLna)rf|=0x20;rfWrite(17,rf);
    bbpWrite(3,bbpRead(3)&~0x18);bbpWrite(1,bbpRead(1)&~0x18);
    if(revision>=0x0201){bbpWrite(103,0xc0);bbpWrite(31,bbpRead(31)&~3);}
    write(RT2860_TX_SW_CFG1,0);write(RT2860_TX_SW_CFG2,revision<0x0201?0x2c:0);
    channel(1);
    write(RT2860_MAC_SYS_CTRL,RT2860_MAC_TX_EN);
    idle(RT2860_WPDMA_GLO_CFG,RT2860_TX_DMA_BUSY|RT2860_RX_DMA_BUSY);
    write(RT2860_WPDMA_GLO_CFG,read(RT2860_WPDMA_GLO_CFG)|RT2860_RX_DMA_EN|RT2860_TX_DMA_EN|RT2860_TX_WB_DDONE);
    write(RT2860_USB_DMA_CFG,RT2860_USB_TX_EN|RT2860_USB_RX_EN|RT2860_USB_RX_AGG_TO(128));
    write(RT2860_RX_FILTR_CFG,RT2860_DROP_CRC_ERR|RT2860_DROP_PHY_ERR|RT2860_DROP_UC_NOME|RT2860_DROP_VER_ERR);
    write(RT2860_MAC_SYS_CTRL,RT2860_MAC_TX_EN|RT2860_MAC_RX_EN);
    return ok;
}
void clearKeys(){keys=false;txPn=0;memset(pairKey,0,16);memset(groupKeys,0,sizeof(groupKeys));memset(haveGroup,0,sizeof(haveGroup));memset(rxPn,0,sizeof(rxPn));memset(groupPn,0,sizeof(groupPn));handshake=wpa::Handshake{};}
void down(const char* error=nullptr){nif.link=false;phase=0;scanChannel=0;clearKeys();state=error?error:"Не подключён";wifi::reportState(error?wifi::ST_FAILED:radio?wifi::ST_IDLE:wifi::ST_OFF,error);}
bool randomNonce(u8* out){
    if(!hw::cpu().rdrand)return false;
    for(int i=0;i<4;++i){u64 v=0;u8 success=0;for(int j=0;j<10 && !success;++j)asm volatile("rdrand %0; setc %1":"=r"(v),"=qm"(success));if(!success)return false;memcpy(out+i*8,&v,8);}return true;
}
bool transmit(u8* frame,int length,bool data=false){
    if(length<24 || length>2000 || !ok)return false;
    u8 usb[2048]={};int padded=(16+length+3)&~3;
    put16(usb,padded);usb[3]=RT2860_TX_QSEL_EDCA|RT2860_TX_WIV;
    usb[5]=RT2860_TX_TXOP_BACKOFF;put16(usb+6,data?RT2860_PHY_OFDM:RT2860_PHY_CCK);
    usb[8]=RT2860_TX_NSEQ|((frame[4]&1)?0:RT2860_TX_ACK);usb[9]=0xff;put16(usb+10,length);
    put16(frame+2,(frame[4]&1)?0:data?60:314);memcpy(usb+20,frame,length);
    return io.send(io.context,usb,padded+8);
}
void header(u8* f,u16 fc,const u8* receiver,const u8* third){
    memset(f,0,24);put16(f,fc);memcpy(f+4,receiver,6);memcpy(f+10,nif.mac,6);memcpy(f+16,third,6);put16(f+22,(sequence++&0xfff)<<4);
}
void auth(){u8 f[32];header(f,0x00b0,ap.bssid,ap.bssid);put16(f+24,0);put16(f+26,1);put16(f+28,0);transmit(f,30);}
void associate(){
    u8 f[256];header(f,0,ap.bssid,ap.bssid);put16(f+24,ap.secure?0x11:1);put16(f+26,3);
    int n=28;int ssid=(int)strlen(ap.ssid);f[n++]=0;f[n++]=ssid;memcpy(f+n,ap.ssid,ssid);n+=ssid;
    f[n++]=1;f[n++]=8;memcpy(f+n,rates,8);n+=8;f[n++]=50;f[n++]=4;memcpy(f+n,rates+8,4);n+=4;
    if(ap.secure)n+=wpa::rsnIe(f+n,4);transmit(f,n);
}
bool dataFrame(const u8* ethernet,int length,bool protect){
    if(length<14 || length>1518)return false;u8 f[1664];header(f,0x0108,ap.bssid,ethernet);
    const u8 llc[]={0xaa,0xaa,3,0,0,0};memcpy(f+24,llc,6);memcpy(f+30,ethernet+12,2);memcpy(f+32,ethernet+14,length-14);
    int n=length+18;if(protect){if(!keys)return false;n=ccmp::seal(pairKey,++txPn,0,f,n,sizeof(f));if(n<0)return false;}
    return transmit(f,n,true);
}
bool rsn(const u8* p,int n){
    if(n<8 || le16(p)!=1 || memcmp(p+2,"\x00\x0f\xac\x04",4))return false;
    int count=le16(p+6),off=8;bool cipher=false,psk=false;
    if(count<1 || count>(n-off)/4)return false;
    for(int i=0;i<count;++i,off+=4)if(!memcmp(p+off,"\x00\x0f\xac\x04",4))cipher=true;
    if(off+2>n)return false;count=le16(p+off);off+=2;if(count<1 || count>(n-off)/4)return false;
    for(int i=0;i<count;++i,off+=4)if(!memcmp(p+off,"\x00\x0f\xac\x02",4))psk=true;
    if(off+2<=n && (le16(p+off)&0x40))return false;return cipher&&psk;
}
void beacon(const u8* f,int len,int rssi){
    if(len<36)return;wifi::Ap a;memcpy(a.bssid,f+16,6);a.channel=currentChannel;a.rssi=rssi;a.secure=(le16(f+34)&0x10)!=0;
    for(int off=36;off+2<=len;){int id=f[off++],n=f[off++];if(n>len-off)return;
        if(id==0 && n<=32){memcpy(a.ssid,f+off,n);a.ssid[n]=0;}
        else if(id==3 && n==1)a.channel=f[off];
        else if(id==48)a.wpa2=rsn(f+off,n);
        off+=n;
    }
    if(a.channel>=1 && a.channel<=13 && a.ssid[0])wifi::reportAp(a);
    if(phase>=2 && !memcmp(f+16,ap.bssid,6))lastRx=nowMs();
}
void receiveFrame(Packet& packet){
    u8* f=packet.data;int len=packet.length;if(len<24 || (f[0]&3))return;
    u16 fc=le16(f);int type=fc&0xfc;
    if(type==0x80 || type==0x50){beacon(f,len,packet.rssi);return;}
    if(memcmp(f+10,ap.bssid,6) || (memcmp(f+4,nif.mac,6) && !(f[4]&1)))return;
    if(type==0xb0 && phase==1 && len>=30){if(le16(f+24)||le16(f+26)!=2||le16(f+28)){down("Отказ авторизации");return;}phase=2;associate();deadline=nowMs()+3000;return;}
    if(type==0x10 && phase==2 && len>=30){
        if(le16(f+26)){down("Отказ подключения");return;}
        phase=3;lastRx=nowMs();deadline=nowMs()+10000;
        write(RT2860_BCN_TIME_CFG,100*16|RT2860_TSF_TIMER_EN|RT2860_TBTT_TIMER_EN|(1<<RT2860_TSF_SYNC_MODE_SHIFT));
        if(!ap.secure){phase=4;nif.link=true;state="Подключён";wifi::reportState(wifi::ST_CONNECTED);}return;
    }
    if((type==0xc0 || type==0xa0) && phase>=2){down("Соединение прервано");return;}
    if((fc&0xc)!=8 || (fc&0x300)!=0x200 || (fc&0x0400) || (le16(f+22)&15))return;
    int h=(fc&0x80)?26:24;if(len<h)return;
    if(h==26 && (f[24]&0x80))return; // A-MSDU не согласуем.
    bool encrypted=(fc&0x4000)!=0;
    if(encrypted){
        if(!keys || len<h+16)return;
        int id=f[h+3]>>6,tid=h==26?(f[24]&15):16;bool group=(f[4]&1)!=0;
        if(group && !haveGroup[id])return;
        u64 pn=0;len=ccmp::open(group?groupKeys[id]:pairKey,f,len,pn);if(len<0)return;
        u64& previous=group?groupPn[id][tid]:rxPn[tid];if(pn<=previous)return;previous=pn;
    }
    if(len<h+8 || memcmp(f+h,"\xaa\xaa\x03\x00\x00\x00",6))return;
    const u8* payload=f+h+8;int size=len-h-8;u16 protocol=rd16(f+h+6);
    if(protocol==0x888e && ap.secure && phase>=3){
        u8 response[512],eth[540];bool wasKeys=keys;
        int n=wpa::onEapol(handshake,payload,size,response,sizeof(response));
        if(n<0){down("Ошибка WPA2");return;}if(!n)return;
        memcpy(eth,ap.bssid,6);memcpy(eth+6,nif.mac,6);wr16(eth+12,0x888e);memcpy(eth+14,response,n);
        // M4 уходит до смены парного ключа, ответы на GTK уже шифруются им.
        if(!dataFrame(eth,n+14,wasKeys && encrypted)){down("Ошибка передачи WPA2");return;}
        if(handshake.state==wpa::S_DONE){
            if(!keys || memcmp(pairKey,handshake.ptk+32,16)){memcpy(pairKey,handshake.ptk+32,16);txPn=0;memset(rxPn,0,sizeof(rxPn));}
            if(handshake.installGtk && handshake.gtkLen==16){int id=handshake.gtkIdx&3;if(!haveGroup[id] || memcmp(groupKeys[id],handshake.gtk,16)){memcpy(groupKeys[id],handshake.gtk,16);memset(groupPn[id],0,sizeof(groupPn[id]));}haveGroup[id]=true;}
            keys=true;phase=4;nif.link=true;state="Подключён";wifi::reportState(wifi::ST_CONNECTED);
        }
        return;
    }
    if(phase!=4 || (ap.secure&&!encrypted) || size>1500)return;
    Packet ethernet;ethernet.length=size+14;memcpy(ethernet.data,f+4,6);memcpy(ethernet.data+6,f+16,6);wr16(ethernet.data+12,protocol);memcpy(ethernet.data+14,payload,size);
    // Отдельная очередь Ethernet: сырые кадры 802.11 в IP-стек не попадают.
    extern void deliver(const Packet&);
    deliver(ethernet);lastRx=nowMs();wifi::reportSignal(packet.rssi);
}
Packet ethq[32];int ethHead=0,ethCount=0;
void deliver(const Packet& p){Guard g(queueLock);if(ethCount==32){++nif.rxDrops;return;}ethq[(ethHead+ethCount++)%32]=p;}
bool send(Netif*,const u8* f,int len){Guard g(queueLock);if(!found||!nif.link||len<14||len>1518||txCount==32)return false;auto& p=txq[(txHead+txCount++)%32];p.length=len;memcpy(p.data,f,len);return true;}
int poll(Netif*,u8* f,int cap){Guard g(queueLock);if(!ethCount)return 0;auto& p=ethq[ethHead];int n=p.length<=cap?p.length:0;if(n)memcpy(f,p.data,n);ethHead=(ethHead+1)%32;--ethCount;return n;}
bool setRadio(bool on){Guard g(queueLock);radio=on;command=on?1:3;return found;}
bool scan(){Guard g(queueLock);if(!found||!radio||nif.link)return false;command=1;return true;}
bool connect(const wifi::Ap& a,const u8 pmk[32]){Guard g(queueLock);if(!found||!radio||a.channel<1||a.channel>13|| (a.secure && (!a.wpa2 || a.groupCipher!=4)))return false;requested=a;memcpy(requestedPmk,pmk,32);command=2;return true;}
void disconnect(){Guard g(queueLock);command=3;}
}
bool attach(const Transport& transport){
    if(found)return false;io=transport;ok=true;nif=Netif{};state="Инициализация";
    if(!hardware()){state="Ошибка инициализации";klog::f("rt3070: %s, rev %04x\n",state,revision);return false;}
    nif.kind=2;nif.send=send;nif.poll=poll;memcpy(nif.desc,"Ralink RT3070",14);
    if(addIf(&nif)<0)return false;
    found=true;radio=wifi::radioOn();state="Не подключён";command=radio?1:3;
    wifi::registerDriver({"Ralink RT3070",setRadio,scan,connect,disconnect});
    klog::f("rt3070: rev %04x, firmware готова, MAC %02x:%02x:%02x:%02x:%02x:%02x\n",revision,nif.mac[0],nif.mac[1],nif.mac[2],nif.mac[3],nif.mac[4],nif.mac[5]);return true;
}
void detach(){if(!found)return;found=false;nif.link=false;removeIf(&nif);clearKeys();wifi::unregisterDriver("Ralink RT3070");Guard g(queueLock);rxCount=txCount=ethCount=0;rxHead=txHead=ethHead=0;command=phase=scanChannel=0;state="Отключён";memset(requestedPmk,0,32);}
void receive(const u8* data,int length){
    for(int off=0;off+8<=length;){int dma=le32(data+off)&0xffff;if(dma<16 || (dma&3) || dma>length-off-8)return;
        const u8* wi=data+off+4;u32 flags=le32(wi+dma);int len=le16(wi+2)&0xfff;const u8* frame=wi+16;
        int h=len>=24?((frame[0]&0x80)&&((frame[0]&0xc)==8)?26:24):0;int pad=(flags&RT2860_RX_L2PAD)?2:0;
        if(h && len>=h && len<=2048 && len+16+pad<=dma && !(flags&RT2860_RX_CRCERR)){
            Guard g(queueLock);if(rxCount<32){auto& p=rxq[(rxHead+rxCount++)%32];p.length=len;p.flags=flags;p.rssi=-12-(int)wi[8]-(int)(i8)eeprom[RT2860_EEPROM_RSSI1_2GHZ*2]-lna;memcpy(p.data,frame,h);memcpy(p.data+h,frame+h+pad,len-h);}else ++nif.rxDrops;
        }
        off+=dma+8;
    }
}
void service(){
    if(!found)return;
    int cmd;{Guard g(queueLock);cmd=command;command=0;}
    if(cmd){
        if(cmd==2){nif.link=false;phase=scanChannel=0;clearKeys();}else down();
        {Guard g(queueLock);txCount=ethCount=0;txHead=ethHead=0;}
        write(RT2860_MAC_SYS_CTRL,radio?RT2860_MAC_TX_EN|RT2860_MAC_RX_EN:0);
        if(cmd==1&&radio){scanChannel=1;channel(1);wifi::reportScanStart();deadline=nowMs()+220;state="Поиск сетей";}
        else if(cmd==2&&radio){
            u8 pmk[32];{Guard g(queueLock);ap=requested;memcpy(pmk,requestedPmk,32);memset(requestedPmk,0,32);}
            channel(ap.channel);write(RT2860_MAC_BSSID_DW0,le32(ap.bssid));write(RT2860_MAC_BSSID_DW1,le16(ap.bssid+4));
            if(ap.secure){u8 nonce[32];if(!randomNonce(nonce)){memset(pmk,0,32);down("Нет источника случайных чисел");return;}wpa::start(handshake,pmk,ap.bssid,nif.mac,nonce,4);memset(nonce,0,32);}
            memset(pmk,0,32);phase=1;auth();deadline=nowMs()+3000;state="Подключение";
            // SSID и пароль уже сохранил wifi::connect, здесь их не трогаем.
        }
    }
    for(int i=0;i<32;++i){Packet p;{Guard g(queueLock);if(!rxCount)break;p=rxq[rxHead];rxHead=(rxHead+1)%32;--rxCount;}receiveFrame(p);}
    if(scanChannel && nowMs()>=deadline){if(++scanChannel>13){scanChannel=0;wifi::reportScanDone();state="Не подключён";}else{channel(scanChannel);deadline=nowMs()+220;}}
    if(phase>0 && phase<4 && nowMs()>deadline)down("Нет ответа от сети");
    if(phase==4 && nowMs()-lastRx>30000)down("Сеть недоступна");
    for(int i=0;i<8 && phase==4;++i){Packet p;{Guard g(queueLock);if(!txCount)break;p=txq[txHead];txHead=(txHead+1)%32;--txCount;}if(!dataFrame(p.data,p.length,ap.secure))++nif.txErrors;}
    if(!ok){down("Ошибка USB");found=false;removeIf(&nif);wifi::unregisterDriver("Ralink RT3070");}
}
bool present(){return found;}
const char* status(){return state;}
}
