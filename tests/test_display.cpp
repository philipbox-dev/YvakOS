// Проверка настоящего компоновщика экранов на хосте, буферы с защитными зонами.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../kernel/src/framebuffer.hpp"
#include "../kernel/src/limine.h"
#include "../kernel/src/mem/pmm.hpp"
#include "../kernel/src/cpu/pit.hpp"
using namespace yvak;
namespace yvak::pit { u64 ticks() { return 0; } }
namespace {
int failures=0;
bool failAllocation=false;
struct Allocation { void* base=nullptr; u64 pages=0, remaining=0; } allocations[64];
}
#define CHECK(x) do { if(!(x)) { std::printf("FAIL line %d: %s\n",__LINE__,#x); ++failures; } } while(0)
namespace yvak::pmm {
u64 allocContiguous(u64 pages) {
    if(failAllocation)return 0;
    for(auto& a:allocations) if(!a.base) {
        a.base=std::aligned_alloc(4096,pages*4096); a.pages=a.remaining=pages; return (u64)a.base;
    }
    return 0;
}
void* phys2virt(u64 p) {return (void*)p;}
void free(u64 p) {
    for(auto& a:allocations) if(a.base && p>=(u64)a.base && p<(u64)a.base+a.pages*4096) {
        if(!--a.remaining) {std::free(a.base);a={};} return;
    }
    CHECK(false);
}
}
int main() {
    constexpr int W=64,H=48,STRIDE=68;
    u32 a[STRIDE*H+2],b[STRIDE*H+2];
    for(auto& p:a)p=0xcafebabe;
    for(auto& p:b)p=0xcafebabe;
    limine_framebuffer f{}; f.address=a+1; f.width=W; f.height=H; f.pitch=STRIDE*4; f.bpp=32;
    f.red_mask_size=f.green_mask_size=f.blue_mask_size=8; f.red_mask_shift=16; f.green_mask_shift=8;
    limine_framebuffer g=f; g.address=b+1; g.red_mask_shift=0; g.blue_mask_shift=16;
    limine_framebuffer* list[]={&f,&g}; limine_framebuffer_response r{};r.framebuffer_count=2;r.framebuffers=list;
    CHECK(fb::init(&f)); fb::initOutputs(&r); fb::enableDoubleBuffer();
    CHECK(fb::outputCount()==2); CHECK(fb::get().width==W*2);
    fb::fillRect(0,0,W,H,0x112233); fb::fillRect(W,0,W,H,0x445566); fb::present();
    CHECK(a[1]==0x112233); CHECK(b[1]==0x665544);
    fb::OutputConfig c[2]={fb::output(0)->config,fb::output(1)->config};
    c[0].x=-W; c[1].x=0; CHECK(fb::configureOutputs(c,2));
    CHECK(fb::output(0)->config.x==0); CHECK(fb::output(1)->config.x==W);
    c[0]=fb::output(0)->config;c[1]=fb::output(1)->config;
    auto* previous=fb::get().base; failAllocation=true;
    CHECK(!fb::configureOutputs(c,2)); CHECK(previous==fb::get().base); failAllocation=false;
    c[0].enabled=c[1].enabled=false; CHECK(!fb::configureOutputs(c,2)); CHECK(previous==fb::get().base);
    c[0]=fb::output(0)->config; c[1]=fb::output(1)->config;
    c[1].primary=true; CHECK(!fb::configureOutputs(c,2)); c[1].primary=false;
    c[0].width=0; CHECK(!fb::configureOutputs(c,2)); c[0].width=W;
    c[0].rotation=4; CHECK(!fb::configureOutputs(c,2)); c[0].rotation=0;
    c[0].x=2000000000; CHECK(!fb::configureOutputs(c,2)); c[0].x=0;
    // Зеркало и поля по краям с сохранением пропорций, затем поворот.
    c[0].width=c[1].width=32;c[0].height=c[1].height=32;c[1].x=0;
    CHECK(fb::configureOutputs(c,2));
    // Логический экран меньше настоящего: кадр рисуется в двойной подробности.
    CHECK(fb::uiScale()==2);CHECK(fb::get().width==64);
    fb::fillRect(0,0,64,64,0x123456);fb::present();
    CHECK(a[1]==0);CHECK(a[1+8]==0x123456);CHECK(a[1+W-1]==0);CHECK(b[1+8]==0x563412);
    c[0].fit=c[1].fit=1;CHECK(fb::configureOutputs(c,2));fb::fillRect(0,0,64,64,0x123456);fb::present();
    CHECK(a[1]==0x123456);CHECK(a[W]==0x123456);
    c[1].enabled=false;c[0].width=H;c[0].height=W;c[0].rotation=1;
    CHECK(fb::configureOutputs(c,2));fb::putPixel(0,0,0xaabbcc);fb::presentRect(0,0,1,1);
    CHECK(a[W]==0xaabbcc);CHECK(b[1]==0);
    c[0].rotation=2;c[0].width=W;c[0].height=H;
    CHECK(fb::configureOutputs(c,2));fb::putPixel(0,0,0xaabbcc);fb::presentRect(0,0,1,1);
    CHECK(a[1+(H-1)*STRIDE+W-1]==0xaabbcc);
    c[0].rotation=3;c[0].width=H;c[0].height=W;
    CHECK(fb::configureOutputs(c,2));fb::putPixel(0,0,0xaabbcc);fb::presentRect(0,0,1,1);
    CHECK(a[1+(H-1)*STRIDE]==0xaabbcc);
    c[0].rotation=0;c[0].width=W;c[0].height=H;c[1].enabled=true;c[1].x=W;c[1].y=H/2;
    CHECK(fb::configureOutputs(c,2));int x=2*W-1,y=0;fb::constrainPointer(x,y);CHECK(fb::outputAt(x,y)>=0);
    CHECK(a[0]==0xcafebabe && a[STRIDE*H+1]==0xcafebabe);
    CHECK(b[0]==0xcafebabe && b[STRIDE*H+1]==0xcafebabe);
    for(int j=0;j<H;++j) for(int i=W;i<STRIDE;++i) {CHECK(a[1+j*STRIDE+i]==0xcafebabe);CHECK(b[1+j*STRIDE+i]==0xcafebabe);}
    // После перенастройки живым остаётся ровно один буфер.
    int live=0;for(auto& alloc:allocations)if(alloc.base)++live;CHECK(live==1);
    for(auto& alloc:allocations)if(alloc.base)std::free(alloc.base);
    std::printf("display: %s\n",failures?"FAILED":"OK");return failures?1:0;
}
