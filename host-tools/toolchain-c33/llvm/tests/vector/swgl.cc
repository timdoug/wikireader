// Loops in the style of SWGL, the software renderer in Firefox, four pixels at a
// time.
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned u32;
typedef u8 U8x16 __attribute__((ext_vector_type(16)));
typedef u8 U8x8 __attribute__((ext_vector_type(8)));
typedef u8 U8x4 __attribute__((ext_vector_type(4)));
typedef u16 U16x16 __attribute__((ext_vector_type(16)));
typedef u16 U16x8 __attribute__((ext_vector_type(8)));
typedef u16 U16x4 __attribute__((ext_vector_type(4)));
typedef int I32x4 __attribute__((ext_vector_type(4)));
typedef u32 U32x4 __attribute__((ext_vector_type(4)));
typedef float F32x4 __attribute__((ext_vector_type(4)));
#define CV __builtin_convertvector
template<class T> static inline T ld(const void *p){T t;__builtin_memcpy(&t,p,sizeof t);return t;}
template<class T> static inline void st(void *p,T t){__builtin_memcpy(p,&t,sizeof t);}
static inline U16x16 md(U16x16 x,U16x16 y){return (x*y+x)>>8;}
static inline U16x16 alphas(U16x16 c){return __builtin_shufflevector(c,c,3,3,3,3,7,7,7,7,11,11,11,11,15,15,15,15);}
static inline U16x16 over(U16x16 s,U16x16 d){return s+d-md(d,alphas(s));}
extern "C" {
void solid_over(u32 *d,int n,const u8 *c){
  U16x16 s=CV(ld<U8x16>(c),U16x16);
  for(;n>0;n-=4,d+=4) st(d,CV(over(s,CV(ld<U8x16>(d),U16x16)),U8x16));
}
void image_over(u32 *d,const u32 *p,int n){
  for(;n>0;n-=4,d+=4,p+=4) st(d,CV(over(CV(ld<U8x16>(p),U16x16),CV(ld<U8x16>(d),U16x16)),U8x16));
}
void text_a8(u32 *d,const u8 *m,int n,const u8 *c){
  U16x16 col=CV(ld<U8x16>(c),U16x16);
  for(;n>0;n-=4,d+=4,m+=4){
    U8x4 a=ld<U8x4>(m);
    U16x16 k=CV(__builtin_shufflevector(a,a,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3),U16x16);
    st(d,CV(over(md(col,k),CV(ld<U8x16>(d),U16x16)),U8x16));
  }
}
// textureLinearRGBA8 for a row: four fetches of two rows, 7-bit fractions.
void linear_fast(u32 *d,const u8 *tex,int stride,int n,I32x4 *pu,I32x4 *pdu,int fy){
  I32x4 u=*pu,du=*pdu;
  for(;n>0;n-=4,d+=4,u+=du){
    I32x4 col=u>>7; U16x8 fx=CV(u&0x7f,U16x4).xxxxyyyy; U16x8 fx2=CV(u&0x7f,U16x4).zzzzwwww;
    const u8 *r0=tex+col.x*4,*r1=tex+col.y*4,*r2=tex+col.z*4,*r3=tex+col.w*4;
    typedef short S16x8 __attribute__((ext_vector_type(8)));
    #define TWO(r) CV(ld<U8x8>(r),S16x8)
    S16x8 a0=TWO(r0),a1=TWO(r1),a2=TWO(r2),a3=TWO(r3);
    S16x8 v=(S16x8)(U16x8)fy;
    a0+=((TWO(r0+stride)-a0)*v)>>7; a1+=((TWO(r1+stride)-a1)*v)>>7;
    a2+=((TWO(r2+stride)-a2)*v)>>7; a3+=((TWO(r3+stride)-a3)*v)>>7;
    S16x8 lo=__builtin_shufflevector(a0,a1,0,1,2,3,8,9,10,11),hi=__builtin_shufflevector(a0,a1,4,5,6,7,12,13,14,15);
    S16x8 lo2=__builtin_shufflevector(a2,a3,0,1,2,3,8,9,10,11),hi2=__builtin_shufflevector(a2,a3,4,5,6,7,12,13,14,15);
    lo+=((hi-lo)*(S16x8)fx)>>7; lo2+=((hi2-lo2)*(S16x8)fx2)>>7;
    st(d,CV(__builtin_shufflevector((U16x8)lo,(U16x8)lo2,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15),U8x16));
  }
}
void gradient(u32 *d,int n,const F32x4 *c){
  F32x4 r=c[0],g=c[1],b=c[2],a=c[3],dr=c[4],dg=c[5],db=c[6],da=c[7];
  for(;n>0;n-=4,d+=4){
    I32x4 R=CV(r*255.0f+0.5f,I32x4),G=CV(g*255.0f+0.5f,I32x4),B=CV(b*255.0f+0.5f,I32x4),A=CV(a*255.0f+0.5f,I32x4);
    st(d,B|G<<8|R<<16|A<<24);
    r+=dr;g+=dg;b+=db;a+=da;
  }
}
static inline F32x4 sel(I32x4 c,F32x4 t,F32x4 e){return (F32x4)((c&(I32x4)t)|(~c&(I32x4)e));}
static inline F32x4 mx(F32x4 a,F32x4 b){return sel(a>b,a,b);}
static inline F32x4 mn(F32x4 a,F32x4 b){return sel(a<b,a,b);}
void clip_dist(F32x4 *o,int n,F32x4 *in,const float *k){
  F32x4 x=in[0],dx=in[1],y=in[2],dy=in[3];
  for(;n>0;n-=4,o++){
    F32x4 d=mx(mx(k[0]-x,x-k[1]),mx(k[2]-y,y-k[3]));
    *o=mn(mx(0.5f-d,(F32x4)0.0f),(F32x4)1.0f);
    x+=dx;y+=dy;
  }
}
}
