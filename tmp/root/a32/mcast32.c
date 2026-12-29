typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;
static inline long sc6(long n,long a,long b,long c,long d,long e,long f){
    register long r0 __asm__("r0")=a; register long r1 __asm__("r1")=b;
    register long r2 __asm__("r2")=c; register long r3 __asm__("r3")=d;
    register long r4 __asm__("r4")=e; register long r5 __asm__("r5")=f;
    register long r7 __asm__("r7")=n;
    __asm__ volatile("svc #0":"+r"(r0):"r"(r1),"r"(r2),"r"(r3),"r"(r4),"r"(r5),"r"(r7):"memory");
    return r0; }
static long sc(long n,long a,long b,long c){ return sc6(n,a,b,c,0,0,0); }
void *memset(void *d,int c,unsigned n){ unsigned char *p=(unsigned char*)d; while(n--)*p++=(unsigned char)c; return d; }
static void put(const char*s,int n){ sc(4,1,(long)s,n); }
static void num(const char*tag,long v){ char m[32]; int n=0,i; while(*tag) m[n++]=*tag++;
    m[n++]='='; if(v<0){m[n++]='-';v=-v;} { char d[12]; int k=0; if(!v)d[k++]='0'; while(v){d[k++]=(char)('0'+v%10);v/=10;} for(i=k-1;i>=0;i--) m[n++]=d[i]; }
    m[n++]='\n'; put(m,n); }
#define SYS_write 4
#define SYS_exit 1
#define SYS_socket 281
#define SYS_setsockopt 294
void _start(void){
    unsigned char buf[264]; int i; long s, r;

    for(i=0;i<264;i++) buf[i]=0;
    *(u16*)(buf+8)=2;  *(u32*)(buf+0x0c)=0x0100FFEF;
    *(u16*)(buf+0x88)=2; *(u32*)(buf+0x8c)=0x0100007f;
    s = sc(SYS_socket,2,2,0); num("sock",s);
    { u32 mr[2]; mr[0]=0x0100FFEF; mr[1]=0; r=sc6(SYS_setsockopt,s,0,35,(long)mr,8,0); num("join",r); }
    r = sc6(SYS_setsockopt,s,0,43,(long)buf,264,0); num("blk_fam2src7f",r);
    /* 变体2：src=0 */
    *(u32*)(buf+0x8c)=0;
    r = sc6(SYS_setsockopt,s,0,43,(long)buf,264,0); num("blk_src0",r);
    /* 变体3：fam=0（用另一条连接避免"已在表里"） */
    { long s2 = sc(SYS_socket,2,2,0); u32 mr[2]; mr[0]=0x0100FFEF; mr[1]=0;
      sc6(SYS_setsockopt,s2,0,35,(long)mr,8,0);
      *(u16*)(buf+0x88)=0; *(u32*)(buf+0x8c)=0x0100007f;
      r = sc6(SYS_setsockopt,s2,0,43,(long)buf,264,0); num("blk_fam0",r); }
    /* 变体4：optlen=272（compat 下会不会 sizeof 不同） */
    { long s3 = sc(SYS_socket,2,2,0); u32 mr[2]; mr[0]=0x0100FFEF; mr[1]=0;
      sc6(SYS_setsockopt,s3,0,35,(long)mr,8,0);
      *(u16*)(buf+0x88)=2; *(u32*)(buf+0x8c)=0x0100007f;
      r = sc6(SYS_setsockopt,s3,0,43,(long)buf,272,0); num("blk_len272",r); }
    sc(SYS_exit,0,0,0); for(;;){}
}
