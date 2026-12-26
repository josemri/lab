#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <poll.h>
#include <fcntl.h>
#include <errno.h>
#include <strings.h>

// gcc -O2 -s -Wall -o sonyctl sonyctl.c

#define ADDR {{0xCC,0xFC,0xD1,0x17,0x4E,0xF8}}
#define CH 9
#ifndef BTPROTO_RFCOMM
#define BTPROTO_RFCOMM 3
#endif
typedef struct { uint8_t b[6]; } __attribute__((packed)) bdaddr_t;
struct sockaddr_rc { sa_family_t rc_family; bdaddr_t rc_bdaddr; uint8_t rc_channel; };
typedef struct { int fd; uint8_t buf[1024]; size_t blen; uint8_t seq; } Conn;
typedef struct { int te,mo,am,lv,ok; } State;
typedef void (*Handler)(const uint8_t*,size_t,void*);

static long now_ms(void){ struct timeval t; gettimeofday(&t,NULL); return t.tv_sec*1000L+t.tv_usec/1000L; }
static size_t esc(const uint8_t *in,size_t n,uint8_t *o){
 size_t j=0; for(size_t i=0;i<n;i++){ uint8_t x=in[i]; if(x==0x3C||x==0x3D||x==0x3E){o[j++]=0x3D;o[j++]=x^0x10;}else o[j++]=x; } return j;
}
static size_t unesc(const uint8_t *in,size_t n,uint8_t *o){
 size_t j=0; for(size_t i=0;i<n;i++){ if(in[i]==0x3D&&i+1<n){o[j++]=in[i+1]^0x10;i++;}else o[j++]=in[i]; } return j;
}
static size_t frame(uint8_t type,uint8_t seq,const uint8_t *p,size_t n,uint8_t *o){
 uint8_t h[264]; size_t k=0; h[k++]=type; h[k++]=seq;
 h[k++]=(uint8_t)(n>>24); h[k++]=(uint8_t)(n>>16); h[k++]=(uint8_t)(n>>8); h[k++]=(uint8_t)n;
 for(size_t i=0;i<n;i++) h[k++]=p[i];
 unsigned s=0; for(size_t i=0;i<k;i++) s+=h[i]; h[k++]=(uint8_t)s;
 size_t j=0; o[j++]=0x3E; j+=esc(h,k,o+j); o[j++]=0x3C; return j;
}
static int connect_bt(Conn *c){
 for(int a=0;a<20;a++){
  c->fd=socket(AF_BLUETOOTH,SOCK_STREAM,BTPROTO_RFCOMM);
  if(c->fd<0) continue;
  struct sockaddr_rc sa; memset(&sa,0,sizeof(sa)); sa.rc_family=AF_BLUETOOTH; sa.rc_bdaddr=(bdaddr_t)ADDR; sa.rc_channel=CH;
  struct timeval tv={3,0}; setsockopt(c->fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv)); setsockopt(c->fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
  int fl=fcntl(c->fd,F_GETFL,0); fcntl(c->fd,F_SETFL,fl|O_NONBLOCK);
  int cr=connect(c->fd,(struct sockaddr*)&sa,sizeof(sa));
  if(cr<0 && (errno==EINPROGRESS || errno==EAGAIN)){
   struct pollfd p={c->fd,POLLOUT,0};
   if(poll(&p,1,200)<=0){ close(c->fd); c->fd=-1; usleep(60000); continue; }
   int err=0; socklen_t el=sizeof(err); getsockopt(c->fd,SOL_SOCKET,SO_ERROR,&err,&el);
   if(err){ close(c->fd); c->fd=-1; usleep(60000); continue; }
   cr=0;
  }
  fcntl(c->fd,F_SETFL,fl);
  if(cr==0){ tv.tv_sec=0; tv.tv_usec=200000; setsockopt(c->fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv)); c->blen=0; c->seq=0; return 0; }
  close(c->fd); c->fd=-1; usleep(60000);
 }
 return -1;
}
static void send_ack(Conn *c,uint8_t seq){ uint8_t p[32]; size_t n=frame(0x01,seq,NULL,0,p); send(c->fd,p,n,0); }
static void process(Conn *c,int want,int *got,Handler h,void *ctx){
 for(;;){
  uint8_t *s=memchr(c->buf,0x3E,c->blen); if(!s){ c->blen=0; break; }
  size_t si=(size_t)(s-c->buf); if(si){ memmove(c->buf,c->buf+si,c->blen-si); c->blen-=si; }
  uint8_t *e=memchr(c->buf+1,0x3C,c->blen-1); if(!e) break;
  size_t ei=(size_t)(e-c->buf); uint8_t raw[264]; size_t rn=unesc(c->buf+1,ei-1,raw);
  memmove(c->buf,c->buf+ei+1,c->blen-ei-1); c->blen-=ei+1;
  if(rn<7) continue;
  uint8_t type=raw[0], rq=raw[1]; uint32_t pl=(raw[2]<<24)|(raw[3]<<16)|(raw[4]<<8)|raw[5];
  if(6+pl>rn) continue;
  if(type==0x0C||type==0x0E){ send_ack(c,1-rq); if(h) h(raw+6,pl,ctx); }
  else if(type==0x01 && got && rq==(uint8_t)want) *got=1;
 }
}
static int tx(Conn *c,const uint8_t *p,size_t n,Handler h,void *ctx){
 int want=1-c->seq, got=0; uint8_t f[264]; size_t fl=frame(0x0C,c->seq,p,n,f);
 if(send(c->fd,f,fl,0)<0) return -1;
 long end=now_ms()+1500;
 while(now_ms()<end && !got){
  uint8_t tmp[256]; ssize_t r=recv(c->fd,tmp,sizeof(tmp),0);
  if(r>0){ if(c->blen+(size_t)r>sizeof(c->buf)) c->blen=0; memcpy(c->buf+c->blen,tmp,r); c->blen+=r; }
  process(c,want,&got,h,ctx);
 }
 if(!got) return -1;
 c->seq^=1;
 end=now_ms()+300;
 while(now_ms()<end){ uint8_t tmp[256]; ssize_t r=recv(c->fd,tmp,sizeof(tmp),0); if(r>0){ if(c->blen+(size_t)r>sizeof(c->buf)) c->blen=0; memcpy(c->buf+c->blen,tmp,r); c->blen+=r; } process(c,-1,NULL,h,ctx); }
 return 0;
}
static void h_nc(const uint8_t *p,size_t n,void *ctx){
 State *s=ctx; if(n>=7 && (p[0]==0x67||p[0]==0x69) && p[1]==0x17){ s->te=p[3]; s->mo=p[4]; s->am=p[5]; s->lv=p[6]; s->ok=1; }
}
static int get_state(Conn *c,State *s){ memset(s,0,sizeof(*s)); const uint8_t q[]={0x66,0x17}; return tx(c,q,2,h_nc,s)==0 && s->ok ? 0:-1; }
static int set_state(Conn *c,int te,int mo,int am,int lv){
 if(lv<1) lv=1;
 if(lv>20) lv=20;
 const uint8_t p[]={0x68,0x17,0x01,(uint8_t)te,(uint8_t)mo,(uint8_t)am,(uint8_t)lv};
 return tx(c,p,7,NULL,NULL);
}
int main(int argc,char **argv){
 if(argc<2){ fprintf(stderr,"usage: sony-wf-ctl {anc|ambient|off|level N|focus}\n"); return 2; }
 const char *cmd=argv[1];
 int mode=-1, level=-1, focus=0;
 if(!strcasecmp(cmd,"anc")) mode=0;
 else if(!strcasecmp(cmd,"ambient")) mode=1;
 else if(!strcasecmp(cmd,"off")) mode=2;
 else if(!strcasecmp(cmd,"level") && argc==3){ level=atoi(argv[2]); }
 else if(!strcasecmp(cmd,"focus")) focus=1;
 else { fprintf(stderr,"usage: sony-wf-ctl {anc|ambient|off|level N|focus}\n"); return 2; }
 Conn c; if(connect_bt(&c)<0) return 1;
 int rc=1; State s;
 if(get_state(&c,&s)<0) goto done;
 if(focus){ int am=s.am?0:1, te=s.te, mo=s.mo; if(!te){ te=1; mo=1; } if(set_state(&c,te,mo,am,s.lv)<0) goto done; printf("%s\n",am?"on":"off"); rc=0; }
 else if(level>=0){ if(set_state(&c,s.te,s.mo,s.am,level)<0) goto done; printf("%d\n",level<1?1:(level>20?20:level)); rc=0; }
 else { int te=mode==2?0:1, mo=(mode==1)?1:0; if(set_state(&c,te,mo,s.am,s.lv)<0) goto done; puts(cmd); rc=0; }
done:
 close(c.fd); return rc;
}
