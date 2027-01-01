// STC8G2K32S2 model for the keyboard controller of the OneChipBook-12: the
// key matrix (without diodes), the battery, the display link, the USB serial
// port, data flash, timer 0 and the watchdog. Instruction times come from the
// STC8G table and are approximate. stc8.h has the interface.
#include "stc8.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint64_t u64;
static u8 code[65536], ir[256], sfr[256], xr[2048], ee[32768];
static u16 pc; static u64 cyc; static const double HZ=STC8_HZ;
static int bgv=1188;
u8 stc8_keys[128]; int stc8_battery=3900, stc8_supply=3300, stc8_charging=1, stc8_link_in=1, stc8_ended, stc8_quiet;
double stc8_interrupt_us; int stc8_stack;
#define keys stc8_keys
#define ended stc8_ended
#define say(...) (stc8_quiet?0:printf(__VA_ARGS__))
enum{P0=0x80,SP=0x81,DPL=0x82,DPH=0x83,P1=0x90,S2CON=0x9a,S2BUF=0x9b,P2=0xa0,IE=0xa8,IE2=0xaf,P3=0xb0,P_SW2=0xba,ADCC=0xbc,ADCR=0xbd,ADCL=0xbe,P4=0xc0,ID=0xc2,IH=0xc3,IL=0xc4,ICMD=0xc5,ITRG=0xc6,ICON=0xc7,P5=0xc8,PSW=0xd0,ACC=0xe0,B=0xf0};
#define MS (cyc*1000.0/HZ)
static u64 tx2done, tx1done, t0next, wdt; static int trig, isr, tf0, t0rl=65536; static u64 isrstart;
static char ser[200]; static int sern;
static u8 osd[300]; static int osdn=-1;
static void osdbyte(u8 v){
  if(osdn>=0){ osd[osdn++]=v; if(osdn==257){ // 256 cells + checksum
      unsigned s=0xF1; for(int i=0;i<256;i++) s+=osd[i];
      say("%10.2f  OSD screen, checksum %s\n",MS,(u8)s==osd[256]?"ok":"BAD");
      for(int r=0;r<8;r++){ say("              |"); for(int c=0;c<32;c++){u8 q=osd[r*32+c]; say("%c",q==0x5f?' ':q<0x5f?q+0x20:'?');} say("|\n"); }
      osdn=-1; } return; }
  if(v==0xF1){osdn=0;return;}
  say("%10.2f  OSD cmd %02X\n",MS,v);
}
static u8 rsfr(u8 a,int rmw){
  switch(a){
  case P0: case P4: { if(rmw) return sfr[a]; u8 rows=~sfr[P2]; u16 lines=0; for(int again=1;again;){ again=0; for(int k=0;k<128;k++) if(keys[k]){ int l=k>>3,c=k&7; int on=(rows>>c&1)|(lines>>l&1); if(on&&!((rows>>c&1)&&(lines>>l&1))){rows|=1<<c;lines|=1<<l;again=1;} } }
    return (a==P0?~lines:~(lines>>8))&sfr[a]; }
  case P1: { if(rmw) return sfr[a]; u8 v=sfr[a]; if(!stc8_link_in) v&=~16; if(!stc8_charging)v&=~4; else v|=4; return v; }
  case PSW: { u8 v=sfr[PSW]&0xfe; return v|(__builtin_popcount(sfr[ACC])&1);} 
  } return sfr[a]; }
static void wsfr(u8 a,u8 v){
  u8 o=sfr[a]; sfr[a]=v;
  switch(a){
  case P3: if((o^v)&0x10) say("%10.2f  P3.4=%d\n",MS,v>>4&1); break;
  case P5: for(int b=0;b<8;b++) if((o^v)>>b&1) say("%10.2f  P5.%d=%d\n",MS,b,v>>b&1); break;
  case 0x8a: case 0x8c: t0rl=65536-(sfr[0x8c]<<8|sfr[0x8a]); break;
  case 0x88: if((v&0x10)&&!(o&0x10)) t0next=cyc+t0rl; if(!(v&0x10)) t0next=0; break;
  case 0x99: sfr[a]=o; tx1done=cyc+40*(65536-(sfr[0x8d]<<8|sfr[0x8b])); if(v!='\n'&&v!='\r') ser[sern++]=v; if(v=='\n'||sern>190){ser[sern]=0;say("%10.2f  USB: %s\n",MS,ser);sern=0;} break;
  case 0xc1: if(v&0x20) wdt=cyc+(u64)32768*12*(2<<(v&7)); break;
  case ICON: if((v&0x60)==0x60){ say("%10.2f  RESET into the boot ROM\n",MS); ended=1; } break;
  case S2BUF: if(tx2done) say("%10.2f  OSD byte %02X overwritten\n",MS,v); tx2done=cyc+(u64)(HZ/960); osdbyte(v); break;
  case ADCC: if(v&0x40){ int ch=v&15; double r=ch==15?1024.0*bgv/stc8_supply:ch==7?1024.0*stc8_battery*0.75/stc8_supply:0; int n=r+.5; if(n>1023)n=1023; sfr[ADCR]=n>>8; sfr[ADCL]=n; sfr[ADCC]=(v&~0x40)|0x20; } break;
  case ITRG: if(v==0x5a) trig=1; else if(v==0xa5&&trig){ trig=0; u16 ad=(sfr[IH]<<8|sfr[IL])&0x7fff;
      if(sfr[ICMD]==1) sfr[ID]=ee[ad]; else if(sfr[ICMD]==2){ee[ad]&=sfr[ID];say("%10.2f  EEPROM[%04X]=%02X\n",MS,ad,sfr[ID]);cyc+=HZ*40e-6;} else if(sfr[ICMD]==3){memset(ee+(ad&~511),0xff,512);say("%10.2f  EEPROM erase %04X\n",MS,ad&~511);cyc+=HZ*5e-3;} } else trig=0; break;
  } }
static u8 rd(u8 a){return a<0x80?ir[a]:rsfr(a,0);} static u8 rdm(u8 a){return a<0x80?ir[a]:rsfr(a,1);}
static void wr(u8 a,u8 v){if(a<0x80)ir[a]=v;else wsfr(a,v);}
static int rb(u8 b){u8 a=b<0x80?0x20+b/8:b&0xf8; return rd(a)>>(b&7)&1;}
static void wb(u8 b,int v){u8 a=b<0x80?0x20+b/8:b&0xf8; u8 x=rdm(a); wr(a,v?x|1<<(b&7):x&~(1<<(b&7)));}
static u8 rx(u16 a){ if(a<2048) return xr[a]; if(a>=0xfe00&&sfr[P_SW2]&0x80) return 0; say("%10.2f  bad xdata read %04X at %04X\n",MS,a,pc); return 0xff; }
static void wx(u16 a,u8 v){ if(a<2048){xr[a]=v;return;} if(a>=0xfe00&&sfr[P_SW2]&0x80) return; say("%10.2f  bad xdata write %04X at %04X\n",MS,a,pc); }
#define A sfr[ACC]
#define R(n) ir[(sfr[PSW]&0x18)+(n)]
#define CY (sfr[PSW]>>7)
static void cy(int c){sfr[PSW]=(sfr[PSW]&0x7f)|(c?0x80:0);}
static void push(u8 v){ir[++sfr[SP]]=v;} static u8 pop(void){return ir[sfr[SP]--];}
static void add(u8 v,int c){int r=A+v+c; int h=(A&15)+(v&15)+c; int o=(~(A^v)&(A^r))&0x80; sfr[PSW]=(sfr[PSW]&0x3b)|(r>255?0x80:0)|(h>15?0x40:0)|(o?4:0); A=r;}
static void sub(u8 v){int c=CY; int r=A-v-c; int h=(A&15)-(v&15)-c; int o=((A^v)&(A^r))&0x80; sfr[PSW]=(sfr[PSW]&0x3b)|(r<0?0x80:0)|(h<0?0x40:0)|(o?4:0); A=r;}
static u64 hits[65536]; static int levels[4], depth;
void stc8_step(void){
  hits[pc]++; u8 o=code[pc++]; int l=o&15,h=o>>4; int n=1; u8 a,b,v; u16 t;
#define F code[pc++]
#define REL(c) {int8_t d=F; if(c){pc+=d;n=3;}}
  if(l==1){ a=F; t=(pc&0xf800)|((o>>5)<<8)|a; if(o&0x10){push(pc);push(pc>>8);} pc=t;n=3; }
  else if(l>=4 && !(o==0x84||o==0xa4||o==0xa5||o==0xc4||o==0xd4||o==0xd5||o==0xe4||o==0xf4||o==0x04||o==0x14||h==0xb||h==7||h==8||h==0xa||(h==0xd&&l>=8)||h==0xf||h==0||h==1||h==0xc||h==0xd)){
    v= l==4?F: l==5?rd(F): l<8?ir[R(l-6)]:R(l-8);
    switch(h){case 2:add(v,0);break;case 3:add(v,CY);break;case 4:A|=v;break;case 5:A&=v;break;case 6:A^=v;break;case 9:sub(v);break;case 0xe:A=v;break;default:fprintf(stderr,"bad op %02X at %04X\n",o,pc-1);exit(1);} }
  else switch(o){
  case 0: break;
  case 2: t=F<<8;t|=F;pc=t;n=3;break; case 0x12: t=F<<8;t|=F;push(pc);push(pc>>8);pc=t;n=3;break;
  case 0x22: pc=pop()<<8;pc|=pop();n=3;break; case 0x32: pc=pop()<<8;pc|=pop(); { if(isrstart&&(cyc-isrstart)*1e6/HZ>stc8_interrupt_us) stc8_interrupt_us=(cyc-isrstart)*1e6/HZ; isrstart=0; } isr=levels[--depth]; n=3;break;
  case 3: A=A>>1|A<<7;break; case 0x23: A=A<<1|A>>7;break;
  case 0x13: b=A&1;A=A>>1|CY<<7;cy(b);break; case 0x33: b=A>>7;A=A<<1|CY;cy(b);break;
  case 4: A++;break; case 0x14: A--;break; case 0xe4: A=0;break; case 0xf4:A=~A;break; case 0xc4:A=A<<4|A>>4;break;
  case 0x10: a=F; b=rb(a); if(b)wb(a,0); REL(b) break; case 0x20: b=rb(F); REL(b) break; case 0x30: b=!rb(F); REL(b) break;
  case 0x40: REL(CY) break; case 0x50: REL(!CY) break; case 0x60: REL(!A) break; case 0x70: REL(A) break; case 0x80: REL(1) break;
  case 0x42: a=F;wr(a,rdm(a)|A);break; case 0x52: a=F;wr(a,rdm(a)&A);break; case 0x62:a=F;wr(a,rdm(a)^A);break;
  case 0x43: a=F;wr(a,rdm(a)|code[pc]);pc++;break; case 0x53:a=F;wr(a,rdm(a)&code[pc]);pc++;break; case 0x63:a=F;wr(a,rdm(a)^code[pc]);pc++;break;
  case 0x72: cy(CY|rb(F));break; case 0xa0: cy(CY|!rb(F));break; case 0x82: cy(CY&rb(F));break; case 0xb0: cy(CY&!rb(F));break;
  case 0xa2: cy(rb(F));break; case 0x92: wb(F,CY);break; case 0xb2: {a=F; u8 s=a<0x80?0x20+a/8:a&0xf8; wr(s,rdm(s)^(1<<(a&7)));}break; case 0xc2: wb(F,0);break; case 0xd2: wb(F,1);break;
  case 0xb3: cy(!CY);break; case 0xc3: cy(0);break; case 0xd3: cy(1);break;
  case 0x73: pc=A+(sfr[DPH]<<8|sfr[DPL]);n=4;break; case 0x83: A=code[(u16)(A+pc)];n=3;break; case 0x93: A=code[(u16)(A+(sfr[DPH]<<8|sfr[DPL]))];n=4;break;
  case 0x90: sfr[DPH]=F;sfr[DPL]=F;break; case 0xa3: if(!++sfr[DPL])sfr[DPH]++;break;
  case 0xe0: A=rx(sfr[DPH]<<8|sfr[DPL]);n=2;break; case 0xf0: wx(sfr[DPH]<<8|sfr[DPL],A);n=2;break;
  case 0xe2: case 0xe3: A=rx(R(o&1));n=2;break; case 0xf2: case 0xf3: wx(R(o&1),A);n=2;break;
  case 0xa4: t=A*sfr[B];A=t;sfr[B]=t>>8;sfr[PSW]=(sfr[PSW]&0x7b)|(t>255?4:0);n=2;break;
  case 0x84: if(sfr[B]){b=A/sfr[B];sfr[B]=A%sfr[B];A=b;sfr[PSW]&=0x7b;}else sfr[PSW]=(sfr[PSW]&0x7b)|4;n=6;break;
  case 0xc0: push(rd(F));break; case 0xd0: {v=pop(); wr(F,v);}break;
  case 0x85: a=F;b=F;wr(b,rd(a));break; case 0x75: a=F;v=F;wr(a,v);break;
  case 0xd5: a=F;v=rdm(a)-1;wr(a,v);REL(v) break;
  case 0xb4: v=F;cy(A<v);REL(A!=v) break; case 0xb5: v=rd(F);cy(A<v);REL(A!=v) break;
  case 0x05: a=F;wr(a,rdm(a)+1);break; case 0x15:a=F;wr(a,rdm(a)-1);break;
  case 0x74: A=F;break; case 0xc5: a=F;v=rdm(a);wr(a,A);A=v;break; case 0xf5: wr(F,A);break; case 0xd4: {int x=A;if((x&15)>9||sfr[PSW]&0x40)x+=6;if(x>0x99||CY){x+=0x60;cy(1);}A=x;}break;
  default: { u8*p= l<8?&ir[R(l-6)]:&R(l-8);
    switch(h){ case 0:(*p)++;break;case 1:(*p)--;break;case 7:*p=F;break;case 8:wr(F,*p);break;case 0xa:*p=rd(F);break;
    case 0xb: v=F;cy(*p<v);REL(*p!=v) break; case 0xc: v=A;A=*p;*p=v;break; case 0xd: if(l>=8){--*p;REL(*p)}else{v=A;A=(A&0xf0)|(*p&15);*p=(*p&0xf0)|(v&15);}break; case 0xf:*p=A;break;
    default: fprintf(stderr,"bad op %02X at %04X\n",o,pc-1);exit(1);} } }
  cyc+=n;
  if(tx2done&&cyc>=tx2done){tx2done=0;sfr[S2CON]|=2;}
  if(tx1done&&cyc>=tx1done){tx1done=0;sfr[0x98]|=2;}
  while(t0next&&cyc>=t0next){ if(tf0) say("%10.2f  timer 0 overrun\n",MS); tf0=1; t0next+=t0rl; }
  if(wdt&&cyc>=wdt){ say("%10.2f  WATCHDOG reset\n",MS); ended=1; }
  if(sfr[SP]>stc8_stack) stc8_stack=sfr[SP];
  if(sfr[IE]&0x80){ // one priority
    if(tf0&&(sfr[IE]&2)&&isr==0){ tf0=0; levels[depth++]=isr; isr=1; isrstart=cyc; push(pc);push(pc>>8);pc=0x0b;cyc+=4; }
    else if(isr==0&&(sfr[IE]&0x10)&&(sfr[0x98]&3)){ levels[depth++]=isr; isr=1;isrstart=cyc;push(pc);push(pc>>8);pc=0x23;cyc+=4; }
    else if(isr==0&&(sfr[IE2]&1)&&(sfr[S2CON]&3)){ levels[depth++]=isr; isr=1;isrstart=cyc;push(pc);push(pc>>8);pc=0x43;cyc+=4; } }
}
int stc8_load(const char*path){
  FILE*f=fopen(path,"rb"); if(!f) return 0; int n=fread(code,1,65536,f); fclose(f);
  memset(ee,0xff,sizeof ee); memset(ir,0,256); ir[0xef]=bgv>>8; ir[0xf0]=bgv&255;
  sfr[P0]=sfr[P1]=sfr[P2]=sfr[P3]=sfr[P4]=sfr[P5]=0xff; sfr[SP]=7; return n>0; }
u64 stc8_cycles(void){return cyc;}
int stc8_link_clock(void){return sfr[P1]>>3&1;}
int stc8_link_out(void){return sfr[P1]>>4&1;}
void stc8_flash(int address,u8 v){ee[address]=v;}
// A byte on the USB serial port. Without its stop bit it is a break.
void stc8_serial(u8 v,int stop){ if(sfr[0x98]&1) say("%10.2f  USB overrun\n",MS);
  sfr[0x99]=v; sfr[0x98]=(sfr[0x98]&~4)|1|(stop?4:0); }
