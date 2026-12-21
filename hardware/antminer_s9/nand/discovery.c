// Standalone S9 check. No arguments, only local responses from eth0 are returned.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <net/if.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static int64_t us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return 1000000LL*t.tv_sec+t.tv_nsec/1000;
}
static int64_t ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return 1000LL*t.tv_sec+t.tv_nsec/1000000;
}
static int ask(int fd,const struct sockaddr_in *group,const char *type)
{
    uint8_t q[64]={0,0,0,0,0,1};
    unsigned n=strlen(type);
    q[12]=n;
    memcpy(q+13,type,n);
    static const uint8_t tail[]={4,'_','t','c','p',5,'l','o','c','a','l',0,0,12,0,1};
    memcpy(q+13+n,tail,sizeof tail);
    return sendto(fd,q,13+n+sizeof tail,0,(const void *)group,sizeof *group)>0;
}
int main(void)
{
    int fd=socket(AF_INET,SOCK_DGRAM,0),rpc=socket(AF_INET,SOCK_DGRAM,0),one=1,ttl=255;
    struct ifreq r={.ifr_name="eth0"};
    struct sockaddr_in local={.sin_family=AF_INET,.sin_port=htons(5353)};
    struct sockaddr_in group=local,bcast={.sin_family=AF_INET,.sin_port=htons(111)};
    if (fd<0 || rpc<0 || ioctl(fd,SIOCGIFADDR,&r)) return 1;
    struct in_addr ip=((struct sockaddr_in *)&r.ifr_addr)->sin_addr;
    if (ioctl(fd,SIOCGIFBRDADDR,&r)) return 1;
    bcast.sin_addr=((struct sockaddr_in *)&r.ifr_broadaddr)->sin_addr;
    group.sin_addr.s_addr=htonl(0xe00000fb);
    struct ip_mreq membership={group.sin_addr,ip};
    if (setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one) ||
        bind(fd,(void *)&local,sizeof local) ||
        setsockopt(fd,IPPROTO_IP,IP_ADD_MEMBERSHIP,&membership,sizeof membership) ||
        setsockopt(fd,IPPROTO_IP,IP_MULTICAST_IF,&ip,sizeof ip) ||
        setsockopt(fd,IPPROTO_IP,IP_MULTICAST_TTL,&ttl,sizeof ttl) ||
        setsockopt(rpc,SOL_SOCKET,SO_BROADCAST,&one,sizeof one)) return 2;
    uint32_t call[]={0x74704d,0,2,100000,2,3,0,0,0,0,0x607af,1,6,0};
    for (unsigned j=0;j<sizeof call/4;j++) call[j]=htonl(call[j]);
    uint32_t core[]={0x74704e,0,2,100000,2,5,0,0,0,0,0x607af,1,0,0};
    uint32_t null[]={0x74704f,0,2,100000,2,0,0,0,0,0};
    for (unsigned j=0;j<sizeof core/4;j++) core[j]=htonl(core[j]);
    for (unsigned j=0;j<sizeof null/4;j++) null[j]=htonl(null[j]);
    int64_t t0=us();
    if (sendto(rpc,null,sizeof null,0,(void *)&bcast,sizeof bcast)<0) return 3;
    int64_t t1=us();
    if (sendto(rpc,core,sizeof core,0,(void *)&bcast,sizeof bcast)<0) return 3;
    int64_t t2=us();
    if (sendto(rpc,call,sizeof call,0,(void *)&bcast,sizeof bcast)<0) return 3;
    const char *names[]={"_http","_lxi","_hislip","_scpi-raw","_vxi-11"};
    for (unsigned j=0;j<5;j++) if (!ask(fd,&group,names[j])) return 4;
    struct pollfd f[]={{fd,POLLIN,0},{rpc,POLLIN,0}};
    int64_t deadline=ms()+3000;
    unsigned seen=0,timed=0;
    while (ms()<deadline && (seen!=63 || timed!=7)) {
        if (poll(f,2,100)<=0) continue;
        for (int i=0;i<2;i++) if (f[i].revents&POLLIN) {
            uint8_t b[1500];
            struct sockaddr_in src;
            socklen_t sl=sizeof src;
            int n=recvfrom(f[i].fd,b,sizeof b,0,(void *)&src,&sl);
            if (n<12 || src.sin_addr.s_addr!=ip.s_addr) continue;
            if (i) {
                uint32_t ok[]={0,htonl(1),0,0,0,0,htonl(3950),0};
                if (src.sin_port!=htons(111) || n<24 || memcmp(b+4,ok+1,20)) continue;
                int64_t end=us();
                if (n==24 && !memcmp(b,null,4) && !(timed&1)) {
                    printf("PMAP_NULL_US %lld\n",(long long)(end-t0));
                    if (end-t0<=1000000) timed|=1;
                }
                if (n==32 && !memcmp(b,core,4) && !memcmp(b+24,ok+6,8) && !(timed&2)) {
                    printf("CORE_NULL_US %lld\n",(long long)(end-t1));
                    if (end-t1<=1000000) timed|=2;
                }
                if (n==28 && !memcmp(b+24,ok+6,4) && !(timed&4) && !memcmp(b,call,4) &&
                    b[7]==1 && !b[23] && (b[26]||b[27])) {
                    printf("RPC %u\n",256*b[26]+b[27]);
                    printf("GETPORT_US %lld\n",(long long)(end-t2));
                    if (end-t2<=1000000) timed|=4;
                    seen|=32;
                }
            } else if (src.sin_port==htons(5353) && b[2]==0x84) {
                for (unsigned j=0;j<5;j++) {
                    unsigned len=strlen(names[j]);
                    if ((seen&(1u<<j)) || n<13+(int)len || b[12]!=len ||
                        memcmp(b+13,names[j],len)) continue;
                    printf("DNS %s ",names[j]);
                    for (int k=0;k<n;k++) printf("%02x",b[k]);
                    puts("");
                    seen|=1u<<j;
                }
            }
        }
    }
    printf("mask=%u\n",seen);
    return seen==63 && timed==7?0:5;
}
