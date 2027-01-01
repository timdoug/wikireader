// STC8G2K32S2 model for the keyboard controller of the OneChipBook-12: the
// key matrix (without diodes), a PS/2 host, the battery, the display link, the
// USB serial port, data flash, timer 0 and the watchdog. Instruction times come
// from the STC8G table and are approximate.
//
// usage: emu image.bin scenario [coverage]
// Each scenario line is "<ms> <command> [arguments]", numbers in hex unless
// marked:
//   down K | up K | tap K [ms, decimal]   a key of the matrix
//   batt MV | chg 0/1                     battery (decimal), charge line
//   host XX [bad]                         a byte from the PS/2 host
//   inhibit 0/1                           the host holds the clock low
//   ser XX                                a byte on the USB serial port
//   ee ADDRESS XX                         preset a byte of data flash
//   end
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint64_t u64;
static u8 code[65536], ir[256], sfr[256], xr[2048], ee[32768];
static u16 pc; static u64 cyc; static double HZ=11059200.0;
static int keys[128], batt=3900, vcc=3300, chg=1, bgv=1188, trace;
static int hclk=1,hdat=1; // host side of the open-drain lines
enum{P0=0x80,SP=0x81,DPL=0x82,DPH=0x83,P1=0x90,S2CON=0x9a,S2BUF=0x9b,P2=0xa0,IE=0xa8,IE2=0xaf,P3=0xb0,P_SW2=0xba,ADCC=0xbc,ADCR=0xbd,ADCL=0xbe,P4=0xc0,ID=0xc2,IH=0xc3,IL=0xc4,ICMD=0xc5,ITRG=0xc6,ICON=0xc7,P5=0xc8,PSW=0xd0,ACC=0xe0,B=0xf0};
#define MS (cyc*1000.0/HZ)
static u64 tx2done, tx1done, t0next, wdt; static int trig, isr, tf0, t0rl=65536, ended; static u64 isrstart, isrmax; static int spmax;
static char ser[200]; static int sern;
static u8 osd[300]; static int osdn=-1;
static int inhibit; static int clkline(void){return hclk && !inhibit && ((sfr[P1]>>3&1) || (sfr[0x91]>>3&1));}
static int datline(void){return hdat && ((sfr[P1]>>4&1) || (sfr[0x91]>>4&1));}
static int inhibit; static int lastclk=1; static int bitn; static unsigned sh; static u64 lastfall; static double fallmin=1e9,fallmax;
static int hs=-1; static unsigned hsh; static u64 hst; static u8 hb; // host send state
static void ps2edge(void){
  int c=clkline(); if(c==lastclk) return; lastclk=c;
  if(c) return;
  if(hs==-2||hs>=0){ // device clocks host byte: change data after falling edge
    if(hs<0) hs=0;
    if(hs<10){ hdat=(hsh>>hs)&1; hs++; } else { printf("%10.2f  PS2 host byte %02X acknowledged, data line %d\n",MS,hb,datline()); hs=-1; hdat=1; bitn=0; }
    return; }
  if(inhibit||hs!=-1) { bitn=0; }
  if(bitn && cyc-lastfall>HZ*0.0001){ printf("%10.2f  PS2 framing gap after %d bits\n",MS,bitn); bitn=0; }
  if(bitn){ double us=(cyc-lastfall)*1e6/HZ; if(us<fallmin)fallmin=us; if(us>fallmax)fallmax=us; }
  lastfall=cyc; if(!bitn) sh=0; sh|=datline()<<bitn; if(++bitn==11){ u8 v=sh>>1; int par=__builtin_popcount(v)&1;
    printf("%10.2f  PS2 -> %02X%s%s\n",MS,v,(sh&1)?" BADSTART":"",((sh>>9&1)==par||!(sh>>10&1))?" BADPARITY/STOP":""); bitn=0; }
}
static void osdbyte(u8 v){
  if(osdn>=0){ osd[osdn++]=v; if(osdn==257){ // 256 cells + checksum
      unsigned s=0xF1; for(int i=0;i<256;i++) s+=osd[i];
      printf("%10.2f  OSD screen, checksum %s\n",MS,(u8)s==osd[256]?"ok":"BAD");
      for(int r=0;r<8;r++){ printf("              |"); for(int c=0;c<32;c++){u8 q=osd[r*32+c]; putchar(q==0x5f?' ':q<0x5f?q+0x20:'?');} puts("|"); }
      osdn=-1; } return; }
  if(v==0xF1){osdn=0;return;}
  printf("%10.2f  OSD cmd %02X\n",MS,v);
}
static u8 rsfr(u8 a,int rmw){
  switch(a){
  case P0: case P4: { if(rmw) return sfr[a]; u8 rows=~sfr[P2]; u16 lines=0; for(int again=1;again;){ again=0; for(int k=0;k<128;k++) if(keys[k]){ int l=k>>3,c=k&7; int on=(rows>>c&1)|(lines>>l&1); if(on&&!((rows>>c&1)&&(lines>>l&1))){rows|=1<<c;lines|=1<<l;again=1;} } }
    return (a==P0?~lines:~(lines>>8))&sfr[a]; }
  case P1: { if(rmw) return sfr[a]; u8 v=sfr[a]; if(!clkline())v&=~8; else v|=8; if(!datline())v&=~16; else v|=16; if(!chg)v&=~4; else v|=4; return v; }
  case PSW: { u8 v=sfr[PSW]&0xfe; return v|(__builtin_popcount(sfr[ACC])&1);} 
  } return sfr[a]; }
static void wsfr(u8 a,u8 v){
  u8 o=sfr[a]; sfr[a]=v;
  switch(a){
  case P1: case 0x91: ps2edge(); break;
  case P3: if((o^v)&0x10) printf("%10.2f  P3.4=%d\n",MS,v>>4&1); break;
  case P5: for(int b=0;b<8;b++) if((o^v)>>b&1) printf("%10.2f  P5.%d=%d\n",MS,b,v>>b&1); break;
  case 0x8a: case 0x8c: t0rl=65536-(sfr[0x8c]<<8|sfr[0x8a]); break;
  case 0x88: if((v&0x10)&&!(o&0x10)) t0next=cyc+t0rl; if(!(v&0x10)) t0next=0; break;
  case 0x99: tx1done=cyc+(u64)(HZ/240); if(v=='\n'||sern>190){ser[sern]=0;printf("%10.2f  USB: %s\n",MS,ser);sern=0;} else if(v!='\r') ser[sern++]=v; break;
  case 0xc1: if(v&0x20) wdt=cyc+(u64)32768*12*(2<<(v&7)); break;
  case ICON: if((v&0x60)==0x60){ printf("%10.2f  RESET into the boot ROM\n",MS); ended=1; } break;
  case S2BUF: if(tx2done) printf("%10.2f  OSD byte %02X overwritten\n",MS,v); tx2done=cyc+(u64)(HZ/960); osdbyte(v); break;
  case ADCC: if(v&0x40){ int ch=v&15; double r=ch==15?1024.0*bgv/vcc:ch==7?1024.0*batt*0.75/vcc:0; int n=r+.5; if(n>1023)n=1023; sfr[ADCR]=n>>8; sfr[ADCL]=n; sfr[ADCC]=(v&~0x40)|0x20; } break;
  case ITRG: if(v==0x5a) trig=1; else if(v==0xa5&&trig){ trig=0; u16 ad=(sfr[IH]<<8|sfr[IL])&0x7fff;
      if(sfr[ICMD]==1) sfr[ID]=ee[ad]; else if(sfr[ICMD]==2){ee[ad]&=sfr[ID];printf("%10.2f  EEPROM[%04X]=%02X\n",MS,ad,sfr[ID]);cyc+=HZ*40e-6;} else if(sfr[ICMD]==3){memset(ee+(ad&~511),0xff,512);printf("%10.2f  EEPROM erase %04X\n",MS,ad&~511);cyc+=HZ*5e-3;} } else trig=0; break;
  } }
static u8 rd(u8 a){return a<0x80?ir[a]:rsfr(a,0);} static u8 rdm(u8 a){return a<0x80?ir[a]:rsfr(a,1);}
static void wr(u8 a,u8 v){if(a<0x80)ir[a]=v;else wsfr(a,v);}
static int rb(u8 b){u8 a=b<0x80?0x20+b/8:b&0xf8; return rd(a)>>(b&7)&1;}
static void wb(u8 b,int v){u8 a=b<0x80?0x20+b/8:b&0xf8; u8 x=rdm(a); wr(a,v?x|1<<(b&7):x&~(1<<(b&7)));}
static u8 rx(u16 a){ if(a<2048) return xr[a]; if(a>=0xfe00&&sfr[P_SW2]&0x80) return 0; printf("%10.2f  bad xdata read %04X at %04X\n",MS,a,pc); return 0xff; }
static void wx(u16 a,u8 v){ if(a<2048){xr[a]=v;return;} if(a>=0xfe00&&sfr[P_SW2]&0x80) return; printf("%10.2f  bad xdata write %04X at %04X\n",MS,a,pc); }
#define A sfr[ACC]
#define R(n) ir[(sfr[PSW]&0x18)+(n)]
#define CY (sfr[PSW]>>7)
static void cy(int c){sfr[PSW]=(sfr[PSW]&0x7f)|(c?0x80:0);}
static void push(u8 v){ir[++sfr[SP]]=v;} static u8 pop(void){return ir[sfr[SP]--];}
static void add(u8 v,int c){int r=A+v+c; int h=(A&15)+(v&15)+c; int o=(~(A^v)&(A^r))&0x80; sfr[PSW]=(sfr[PSW]&0x3b)|(r>255?0x80:0)|(h>15?0x40:0)|(o?4:0); A=r;}
static void sub(u8 v){int c=CY; int r=A-v-c; int h=(A&15)-(v&15)-c; int o=((A^v)&(A^r))&0x80; sfr[PSW]=(sfr[PSW]&0x3b)|(r<0?0x80:0)|(h<0?0x40:0)|(o?4:0); A=r;}
static u64 hits[65536]; static int levels[4], depth;
static void step(void){
  hits[pc]++; u8 o=code[pc++]; int l=o&15,h=o>>4; int n=1; u8 a,b,v; u16 t;
#define F code[pc++]
#define REL(c) {int8_t d=F; if(c){pc+=d;n=3;}}
  if(l==1){ a=F; t=(pc&0xf800)|((o>>5)<<8)|a; if(o&0x10){push(pc);push(pc>>8);} pc=t;n=3; }
  else if(l>=4 && !(o==0x84||o==0xa4||o==0xa5||o==0xc4||o==0xd4||o==0xd5||o==0xe4||o==0xf4||o==0x04||o==0x14||h==0xb||h==7||h==8||h==0xa||(h==0xd&&l>=8)||h==0xf||h==0||h==1||h==0xc||h==0xd)){
    v= l==4?F: l==5?rd(F): l<8?ir[R(l-6)]:R(l-8);
    switch(h){case 2:add(v,0);break;case 3:add(v,CY);break;case 4:A|=v;break;case 5:A&=v;break;case 6:A^=v;break;case 9:sub(v);break;case 0xe:A=v;break;default:printf("bad op %02X at %04X\n",o,pc-1);exit(1);} }
  else switch(o){
  case 0: break;
  case 2: t=F<<8;t|=F;pc=t;n=3;break; case 0x12: t=F<<8;t|=F;push(pc);push(pc>>8);pc=t;n=3;break;
  case 0x22: pc=pop()<<8;pc|=pop();n=3;break; case 0x32: pc=pop()<<8;pc|=pop(); if(isr==2||!(sfr[0xb8]&2)){ if(isrstart&&cyc-isrstart>isrmax) isrmax=cyc-isrstart; isrstart=0; } isr=levels[--depth]; n=3;break;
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
    default: printf("bad op %02X at %04X\n",o,pc-1);exit(1);} } }
  cyc+=n;
  if(tx2done&&cyc>=tx2done){tx2done=0;sfr[S2CON]|=2;}
  if(tx1done&&cyc>=tx1done){tx1done=0;sfr[0x98]|=2;}
  while(t0next&&cyc>=t0next){ if(tf0) printf("%10.2f  timer 0 overrun\n",MS); tf0=1; t0next+=t0rl; }
  if(wdt&&cyc>=wdt){ printf("%10.2f  WATCHDOG reset\n",MS); ended=1; }
  if(sfr[SP]>spmax) spmax=sfr[SP];
  if(sfr[IE]&0x80){ // isr: 0 main, 1 low, 2 high priority; bit 1 of IP raises timer 0
    int hi=sfr[0xb8]&2;
    if(tf0&&(sfr[IE]&2)&&(isr==0||(hi&&isr==1))){ tf0=0; levels[depth++]=isr; isr=hi?2:1; isrstart=cyc; push(pc);push(pc>>8);pc=0x0b;cyc+=4; }
    else if(isr==0&&(sfr[IE]&0x10)&&(sfr[0x98]&3)){ levels[depth++]=isr; isr=1;push(pc);push(pc>>8);pc=0x23;cyc+=4; }
    else if(isr==0&&(sfr[IE2]&1)&&(sfr[S2CON]&3)){ levels[depth++]=isr; isr=1;push(pc);push(pc>>8);pc=0x43;cyc+=4; } }
}
int main(int c,char**v){
  FILE*f=fopen(v[1],"rb"); fread(code,1,65536,f); fclose(f);
  memset(ee,0xff,sizeof ee); memset(ir,0,256); ir[0xef]=bgv>>8; ir[0xf0]=bgv&255;
  for(int p=0;p<1;p++){sfr[P0]=sfr[P1]=sfr[P2]=sfr[P3]=sfr[P4]=sfr[P5]=0xff;} sfr[SP]=7;
  f=fopen(v[2],"r"); char ln[200]; double upat[128]={0};
  while(fgets(ln,200,f)){ double t; char cmd[20]; unsigned a=0; double d=0; if(ln[0]=='#'||sscanf(ln,"%lf %19s",&t,cmd)<2) continue; char*q=strstr(ln,cmd)+strlen(cmd);
    while(MS<t&&!ended){ step(); for(int k=0;k<128;k++) if(upat[k]&&MS>=upat[k]){upat[k]=0;keys[k]=0;printf("%10.2f  key %02X up\n",MS,k);}
      if(hst&&cyc>=hst){ if(hs==-3){hdat=0;hs=-4;hst=cyc+HZ*20e-6;} else {hclk=1;lastclk=clkline();hs=-2;hst=0;} } }
    if(ended) break;
    sscanf(q,"%x %lf",&a,&d); printf("%10.2f  ## %s",MS,ln);
    if(!strcmp(cmd,"down"))keys[a]=1; else if(!strcmp(cmd,"up"))keys[a]=0; else if(!strcmp(cmd,"tap")){keys[a]=1;upat[a]=MS+(d?d:60);} 
    else if(!strcmp(cmd,"batt"))sscanf(q,"%d",&batt); else if(!strcmp(cmd,"vcc"))sscanf(q,"%d",&vcc); else if(!strcmp(cmd,"chg"))chg=a; else if(!strcmp(cmd,"ser")){sfr[0x99]=a;sfr[0x98]|=1;} else if(!strcmp(cmd,"inhibit")){inhibit=a;lastclk=clkline();}
    else if(!strcmp(cmd,"ee")){unsigned x;sscanf(q,"%x %x",&a,&x);ee[a]=x;}
    else if(!strcmp(cmd,"host")){hb=a;hsh=a|(((~__builtin_popcount(a)&1)^(strstr(q,"bad")!=0))<<8)|1<<9;hclk=0;lastclk=0;hs=-3;hst=cyc+HZ*100e-6;bitn=0;}
    else if(!strcmp(cmd,"x")){printf("              x[%04X]=%02X\n",a,xr[a]);}
    else if(!strcmp(cmd,"end"))break; fflush(stdout); }
  printf("PS2 bit period %.1f..%.1f us; timer interrupt up to %.1f us; stack up to %02X\n",fallmax?fallmin:0,fallmax,isrmax*1e6/HZ,spmax);
  if(c>3){f=fopen(v[3],"w");for(int i=0;i<65536;i++)if(hits[i])fprintf(f,"%04X %llu\n",i,(unsigned long long)hits[i]);fclose(f);}
}
