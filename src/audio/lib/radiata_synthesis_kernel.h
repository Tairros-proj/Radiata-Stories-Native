#pragma once
// Numeric workspace for the statically translated SLUS_212.62 synthesis
// routines. No instruction stream is read at runtime; the generated C++ has
// fixed operations and branches. This is not a general VU execution backend.
#include "runtime/radiata_audio_rotation.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace radiata::audio::detail {
struct SynthesisKernel {
    std::array<Quad,32> vf{};
    std::array<int32_t,16> vi{};
    Quad acc{};
    std::array<Quad,1024> data{};
    float q=1, immediate=0, pendingQ=0;
    unsigned qCycles=0, backupCycles=0, backupRegister=0;
    int32_t backupValue=0;
    unsigned mac=0, visibleMac=0;
    std::array<unsigned,4> macPipe{};
    std::array<bool,4> macValid{};
    unsigned steps=0,endOffset=0;
    SynthesisKernel(){vf[0][3]=1;}
    void run(unsigned entry);
    void tick() {
        if(++steps>100000)throw std::runtime_error("Native synthesis work limit");
        if(backupCycles)--backupCycles;
        if(qCycles && !--qCycles)q=pendingQ;
        if(macValid[0])visibleMac=macPipe[0];
        for(unsigned n=0;n<3;++n){macPipe[n]=macPipe[n+1];macValid[n]=macValid[n+1];}
        macValid[3]=false;
    }
    void put(unsigned reg,int32_t value,bool backup=true) {
        if(!reg)return;
        if(backup){
            if(!(backupCycles && backupRegister==reg)){
                backupRegister=reg;backupValue=vi[reg];
            }
            backupCycles=2;
        }
        vi[reg]=int16_t(value);
    }
    int32_t branch(unsigned reg) const {return backupCycles&&reg==backupRegister?int16_t(backupValue):int16_t(vi[reg]);}
    static void copy(Quad& to,const Quad& from,unsigned mask){for(unsigned c=0;c<4;++c)if(mask&(8>>c))to[c]=from[c];}
    void finish(Quad& values,unsigned mask) {
        unsigned next=0;
        for(unsigned c=0;c<4;++c)if(mask&(8>>c)){
            auto bits=std::bit_cast<uint32_t>(values[c]);const unsigned shift=3-c;
            if(bits>>31)next|=0x10<<shift;
            auto exponent=(bits>>23)&255;
            if(!(bits&0x7fffffff))next|=1<<shift;
            else if(!exponent)next|=0x101<<shift;
            else if(exponent==255)next|=0x1000<<shift;
            values[c]=codecFinite(values[c]);
        }
        if(std::none_of(macValid.begin(),macValid.end(),[](bool b){return b;}))visibleMac=mac;
        macPipe[3]=next;macValid[3]=true;mac=next;
    }
    template<uint32_t I> void upper() {
        constexpr unsigned op=I&63, special=(I&3)|((I>>4)&124), mask=(I>>21)&15;
        constexpr unsigned s=(I>>11)&31,t=(I>>16)&31,d=(I>>6)&31;
        if constexpr(op>=60 && special==47)return;
        Quad result{};
        if constexpr(op>=60 && (special==16 || special==20 || special==29)) {
            for(unsigned c=0;c<4;++c){
                if constexpr(special==16)result[c]=float(std::bit_cast<int32_t>(vf[s][c]));
                if constexpr(special==20)result[c]=std::bit_cast<float>(_mm_cvttss_si32(_mm_set_ss(vf[s][c])));
                if constexpr(special==29)result[c]=std::fabs(vf[s][c]);
            }
            if constexpr(t!=0)copy(vf[t],result,mask);
        } else {
            constexpr bool toAcc=op>=60;
            constexpr unsigned code=toAcc?special:op;
            for(unsigned c=0;c<4;++c){
                float b=0;
                if constexpr(code<=15 || (code>=24&&code<=27))b=vf[t][code&3];
                else if constexpr(code==29 || code==30 || code==34)b=immediate;
                else if constexpr(code==32)b=q;
                else b=vf[t][c];
                if constexpr(code<=3 || code==32 || code==40)result[c]=roundedSum(vf[s][c],b);
                else if constexpr((code>=4&&code<=7)||code==44)result[c]=roundedDifference(vf[s][c],b);
                else if constexpr((code>=8&&code<=11)||code==41)result[c]=roundedSum(acc[c],roundedProduct(vf[s][c],b));
                else if constexpr(code>=12&&code<=15)result[c]=roundedDifference(acc[c],roundedProduct(vf[s][c],b));
                else if constexpr((code>=24&&code<=27)||code==30||code==42)result[c]=roundedProduct(vf[s][c],b);
                else if constexpr(code==29)result[c]=vf[s][c]>b?vf[s][c]:b;
                else if constexpr(code==47)result[c]=vf[s][c]<b?vf[s][c]:b;
                else if constexpr(code==34){
                    auto aBits=std::bit_cast<uint32_t>(vf[s][c]),bBits=std::bit_cast<uint32_t>(b);
                    int diff=int((aBits>>23)&255)-int((bBits>>23)&255);
                    if(diff>=25)bBits&=0x80000000;if(diff<=-25)aBits&=0x80000000;
                    result[c]=roundedSum(std::bit_cast<float>(aBits),std::bit_cast<float>(bBits));
                } else static_assert(code==999,"Unsupported synthesis upper operation");
            }
            if constexpr(code!=29 && code!=47)finish(result,mask);
            if constexpr(toAcc)copy(acc,result,mask);
            else if constexpr(d!=0)copy(vf[d],result,mask);
        }
    }
    template<uint32_t I> void lower() {
        constexpr unsigned op=I>>25,fn=I&63,sp=(I&3)|((I>>4)&124),mask=(I>>21)&15;
        constexpr unsigned s=(I>>11)&31,t=(I>>16)&31,d=(I>>6)&15,is=s&15,it=t&15;
        constexpr int imm=int(I&2047)-((I&1024)?2048:0);
        constexpr unsigned imm15=(I&2047)|((I>>10)&0x7800);
        if constexpr(op==0){if constexpr(t!=0)copy(vf[t],data[(vi[is]+imm)&1023],mask);}
        else if constexpr(op==1)copy(data[(vi[it]+imm)&1023],vf[s],mask);
        else if constexpr(op==4){
            constexpr unsigned c=mask&8?0:mask&4?1:mask&2?2:3;
            put(it,int16_t(std::bit_cast<uint32_t>(data[(vi[is]+imm)&1023][c])),false);
        }
        else if constexpr(op==8)put(it,vi[is]+imm15);
        else if constexpr(op==9)put(it,vi[is]-imm15);
        else if constexpr(op==26){
            const auto flags=std::any_of(macValid.begin(),macValid.end(),[](bool b){return b;})?visibleMac:mac;
            put(it,flags&uint16_t(vi[is]),false);
        }
        else if constexpr(op==64){
            if constexpr(fn==48)put(d,vi[is]+vi[it]);
            else if constexpr(fn==50){constexpr int n=int((I>>6)&31)-((I&1024)?32:0);put(it,vi[is]+n);}
            else if constexpr(fn==52)put(d,vi[is]&vi[it]);
            else if constexpr(fn>=60){
                if constexpr(sp==48){if constexpr(t!=0)copy(vf[t],vf[s],mask);}
                else if constexpr(sp==49){auto v=vf[s];std::rotate(v.begin(),v.begin()+1,v.end());if constexpr(t!=0)copy(vf[t],v,mask);}
                else if constexpr(sp==52 || sp==54){
                    const auto at=(vi[is]-(sp==54?1:0))&1023;
                    put(is,vi[is]+(sp==54?-1:1));
                    if constexpr(t!=0)copy(vf[t],data[at],mask);
                } else if constexpr(sp==53 || sp==55){
                    const auto at=(vi[it]-(sp==55?1:0))&1023;
                    put(it,vi[it]+(sp==55?-1:1));copy(data[at],vf[s],mask);
                } else if constexpr(sp==56){
                    if(qCycles)q=pendingQ;
                    const auto num=vf[s][(I>>21)&3],den=vf[t][(I>>23)&3];
                    pendingQ=den!=0?num/den:(num>=0?std::numeric_limits<float>::max():-std::numeric_limits<float>::max());qCycles=7;
                } else if constexpr(sp==60)put(it,int16_t(std::bit_cast<uint32_t>(vf[s][(I>>21)&3])));
                else static_assert(sp==999,"Unsupported synthesis lower special");
            } else static_assert(fn==999,"Unsupported synthesis integer operation");
        } else static_assert(op==999,"Unsupported synthesis lower operation");
    }
};
}
