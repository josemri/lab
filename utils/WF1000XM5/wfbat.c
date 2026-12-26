#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif
#define BTPROTO_RFCOMM 3

// intended use: i3 status bar

typedef struct { uint8_t b[6]; } __attribute__((packed)) bdaddr_t;
struct sockaddr_rc { sa_family_t rc_family; bdaddr_t rc_bdaddr; uint8_t rc_channel; };
static int parse_mac(const char *s, bdaddr_t *out){
    unsigned int b[6];
    if(sscanf(s,"%x:%x:%x:%x:%x:%x",&b[5],&b[4],&b[3],&b[2],&b[1],&b[0])!=6) return -1;
    for(int i=0;i<6;i++) out->b[i]=(uint8_t)b[i];
    return 0;
}
static size_t esc(const uint8_t *in,size_t n,uint8_t *out){
    size_t j=0; for(size_t i=0;i<n;i++){ uint8_t x=in[i]; if(x==0x3C||x==0x3D||x==0x3E){out[j++]=0x3D; out[j++]=x^0x10;} else out[j++]=x; } return j;
}
static size_t unesc(const uint8_t *in,size_t n,uint8_t *out){
    size_t j=0; for(size_t i=0;i<n;i++){ if(in[i]==0x3D && i+1<n){ out[j++]=in[i+1]^0x10; i++; } else out[j++]=in[i]; } return j;
}
static size_t mkframe(uint8_t type,uint8_t seq,const uint8_t *pl,size_t plen,uint8_t *out){
    uint8_t hdr[260]; size_t h=0;
    hdr[h++]=type; hdr[h++]=seq;
    hdr[h++]=(uint8_t)((plen>>24)&0xff); hdr[h++]=(uint8_t)((plen>>16)&0xff); hdr[h++]=(uint8_t)((plen>>8)&0xff); hdr[h++]=(uint8_t)(plen&0xff);
    for(size_t i=0;i<plen;i++) hdr[h++]=pl[i];
    unsigned sum=0; for(size_t i=0;i<h;i++) sum+=hdr[i]; hdr[h++]=(uint8_t)(sum&0xff);
    size_t j=0; out[j++]=0x3E; j+=esc(hdr,h,out+j); out[j++]=0x3C; return j;
}
static long msnow(void){ struct timeval tv; gettimeofday(&tv,NULL); return tv.tv_sec*1000L + tv.tv_usec/1000L; }
static void handle(const uint8_t *pl,size_t n,int *L,int *R,int *C){
    if(n<4) return;
    uint8_t cmd=pl[0]; if(cmd!=0x23 && cmd!=0x25) return;
    uint8_t t=pl[1];
    if((t==0x09||t==0x01) && n>=6){ *L=pl[2]; *R=pl[4]; }
    else if((t==0x0A||t==0x02) && n>=4){ *C=pl[2]; }
}
int main(int argc,char **argv){
    const char *addr = (argc>1)?argv[1]:"F8:4E:17:D1:FC:CC";
    int L=-1,R=-1,Cv=-1;
    int fd = socket(AF_BLUETOOTH, SOCK_STREAM, BTPROTO_RFCOMM);
    if(fd<0) return 0;
    struct sockaddr_rc sa; memset(&sa,0,sizeof(sa)); sa.rc_family=AF_BLUETOOTH; sa.rc_channel=9;
    if(parse_mac(addr,&sa.rc_bdaddr)<0){ close(fd); return 0; }
    struct timeval tv; tv.tv_sec=3; tv.tv_usec=0; setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
    if(connect(fd,(struct sockaddr*)&sa,sizeof(sa))<0){ close(fd); return 0; }
    tv.tv_sec=0; tv.tv_usec=200000; setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
    uint8_t buf[1024]; size_t blen=0; uint8_t seq=0;
    const uint8_t reqs[2][2]={{0x22,0x09},{0x22,0x0A}};
    for(int qi=0;qi<2;qi++){
        uint8_t pkt[64]; size_t plen=mkframe(0x0C,seq,reqs[qi],2,pkt);
        if(send(fd,pkt,plen,0)<0) break;
        int acked=0; long end=msnow()+1500;
        while(msnow()<end && !acked){
            uint8_t tmp[256]; ssize_t n=recv(fd,tmp,sizeof(tmp),0);
            if(n>0){ if(blen+(size_t)n>sizeof(buf)) blen=0; memcpy(buf+blen,tmp,n); blen+=n; }
            for(;;){
                uint8_t *st=memchr(buf,0x3E,blen); if(!st) { blen=0; break; }
                size_t si=(size_t)(st-buf); if(si>0){ memmove(buf,buf+si,blen-si); blen-=si; }
                uint8_t *e=memchr(buf+1,0x3C,blen-1); if(!e) break;
                size_t ei=(size_t)(e-buf); uint8_t raw[256]; size_t rlen=unesc(buf+1,ei-1,raw);
                memmove(buf,buf+ei+1,blen-(ei+1)); blen-= (ei+1);
                if(rlen<7) continue;
                uint8_t ptype=raw[0], rseq=raw[1]; uint32_t paylen=((uint32_t)raw[2]<<24)|((uint32_t)raw[3]<<16)|((uint32_t)raw[4]<<8)|raw[5];
                if(6+paylen > rlen) continue;
                uint8_t *pl=raw+6;
                if(ptype==0x0C||ptype==0x0E){
                    uint8_t ack[32]; size_t al=mkframe(0x01,(uint8_t)(1-rseq),NULL,0,ack); send(fd,ack,al,0);
                    handle(pl,paylen,&L,&R,&Cv);
                } else if(ptype==0x01 && rseq==(uint8_t)(1-seq)){ acked=1; seq^=1; }
            }
        }
        long end2=msnow()+400;
        while(msnow()<end2 && ((qi==0 && (L<0||R<0)) || (qi==1 && Cv<0))){
            uint8_t tmp[256]; ssize_t n=recv(fd,tmp,sizeof(tmp),0);
            if(n>0){ if(blen+(size_t)n>sizeof(buf)) blen=0; memcpy(buf+blen,tmp,n); blen+=n; }
            for(;;){
                uint8_t *st=memchr(buf,0x3E,blen); if(!st) { blen=0; break; }
                size_t si=(size_t)(st-buf); if(si>0){ memmove(buf,buf+si,blen-si); blen-=si; }
                uint8_t *e=memchr(buf+1,0x3C,blen-1); if(!e) break;
                size_t ei=(size_t)(e-buf); uint8_t raw[256]; size_t rlen=unesc(buf+1,ei-1,raw);
                memmove(buf,buf+ei+1,blen-(ei+1)); blen-= (ei+1);
                if(rlen<7) continue;
                uint8_t ptype=raw[0], rseq=raw[1]; uint32_t paylen=((uint32_t)raw[2]<<24)|((uint32_t)raw[3]<<16)|((uint32_t)raw[4]<<8)|raw[5];
                if(6+paylen > rlen) continue;
                uint8_t *pl=raw+6;
                if(ptype==0x0C||ptype==0x0E){ uint8_t ack[32]; size_t al=mkframe(0x01,(uint8_t)(1-rseq),NULL,0,ack); send(fd,ack,al,0); handle(pl,paylen,&L,&R,&Cv); }
            }
        }
    }
    close(fd);
    char out[64]; int o=0;
    if(L>0) o+=snprintf(out+o,sizeof(out)-o,"L:%d ",L);
    if(R>0) o+=snprintf(out+o,sizeof(out)-o,"R:%d ",R);
    if(Cv>0) o+=snprintf(out+o,sizeof(out)-o,"C:%d",Cv);
    while(o>0 && out[o-1]==' ') o--;
    if(o>0){ out[o]='\n'; fwrite(out,1,(size_t)o+1,stdout); }
    return 0;
}
