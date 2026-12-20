#define ngb_guest_scalar_fallback ngb_gate_ngb_guest_scalar_fallback
#define ngb_poll_due ngb_gate_ngb_poll_due
#define ngb_checkpoint ngb_reg_checkpoint
#include "game_regs.h"
#undef eax
#undef ecx
#undef edx
#undef esp
#undef ebx
#undef esi
#undef edi
#define eax rx_a
#define ecx rx_c
#define edx rx_d
#define esp rx_sp
#define ebx rx_b
#define esi rx_si
#define edi rx_di

static inline int32_t clamp_sample(int32_t sample){
    return sample > 32767 ? 32767 : sample < -32768 ? -32768 : sample;
}

static inline int32_t predict(uint32_t a,uint32_t b,uint32_t last,uint32_t prev,uint32_t symbol,uint32_t scale) {
    int32_t accum=(int32_t)(a*last+b*prev);
    return (int32_t)((uint32_t)(accum>>12)+symbol*scale);
}

static __attribute__((noinline)) int advance_audio(uint32_t* input) {
    if(!can_advance(2) || (rx_sp&3))return 0;
    uint32_t* f=(uint32_t*)ordinary(rx_sp,104);
    if(!f)return 0;
    unsigned count=f[10];
    if(!count||count>16)return 0;
    const int8_t *data=(const int8_t*)ordinary(*input,count+18);
    uint8_t *left=ordinary(f[17],4*count),*right=ordinary(f[19],4*count);
    const uint8_t* base=(const uint8_t*)f;
    const uint8_t* bytes=(const uint8_t*)data;
    const uint8_t* table=rx_ram+0x3e5ac8;
    if(!left||!right||!data||overlaps(left,count*4,right,count*4)||
        overlaps(bytes,count+18,base,104)||overlaps(left,count*4,base,104)||overlaps(right,count*4,base,104)||
        overlaps(bytes,count+18,left,count*4)||overlaps(bytes,count+18,right,count*4)||
        overlaps(left,count*4,table,64)||overlaps(right,count*4,table,64)||overlaps(base,104,table,64))return 0;
    unsigned remain=ngb_poll_mask&~(uint32_t)ngb_guest_polls;
    unsigned available=remain;
    uint32_t scale0=f[8],scale1=f[9];
    uint32_t a=rx_a,b=rx_b,coeff=(uint32_t)(int32_t)(int16_t)f[21];
    uint32_t x=rx_c,y=f[15],xprev=f[4],yprev=f[5],xhist=f[7],last_code=0;
    unsigned i=0;
    for(;i<count&&remain>=2;i++){
       int l=data[i],r=data[i+18];
       uint32_t xh=clamp_sample(predict(a,b,x,xprev,l>>4,scale0));
       int32_t yh_raw=predict(a,b,y,yprev,r>>4,scale1);
       uint32_t yh=clamp_sample(yh_raw);
       uint32_t lc,rc;
       memcpy(&lc,table+(l&15)*4,4);
       memcpy(&rc,table+(r&15)*4,4);
       uint32_t xl=clamp_sample(predict(coeff,b,xh,xhist,lc,scale0));
       int32_t yl_raw=predict(coeff,b,yh,y,rc,scale1);
       uint32_t yl=clamp_sample(yl_raw);
       unsigned used=2+(yh_raw < -32768)+2*(yl_raw>32767);
       if(used>remain)break;
       remain-=used;
       uint32_t ls=(xl<<16)|(uint16_t)xh,rs=(yl<<16)|(uint16_t)yh;
       memcpy(left+4*i,&ls,4);memcpy(right+4*i,&rs,4);
       x=xl;y=yl;xprev=xh;yprev=yh;xhist=x;
       a=coeff;last_code=rc;
    }
    if(!i)return 0;
    ngb_guest_polls+=available-remain;
    *input+=i;
    f[4]=xprev;f[5]=yprev;f[7]=x;f[10]=count-i;f[11]=*input;f[12]=last_code;
    f[15]=y;f[17]+=4*i;f[19]+=4*i;
    rx_a=a;rx_c=x;rx_d=count-i;rx_di=yprev;rx_si=f[19];
    return i==count;
}
