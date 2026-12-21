#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <mtd/mtd-user.h>
#include <errno.h>
int main(int argc,char **argv) {
    if (argc!=2) return 1;
    int fd=open(argv[1],O_RDONLY);
    struct mtd_info_user m;
    struct mtd_ecc_stats a,b;
    if(fd<0 || ioctl(fd,MEMGETINFO,&m) || m.writesize!=2048 || m.erasesize!=131072 ||
       m.oobsize!=64 || ioctl(fd,ECCGETSTATS,&a)) return 2;
    unsigned char buf[2048];
    printf("size=%u bad=%u bbt=%u\n",m.size,a.badblocks,a.bbtblocks);
    for(unsigned i=0;i<m.size;i+=2048) {
        if(!(i%m.erasesize)){
            off64_t p=i;
            int k=ioctl(fd,MEMGETBADBLOCK,&p);
            if(k<0)return 3;
            if(k) printf("bad=%08x\n",i);
        }
        int n=pread(fd,buf,sizeof buf,i);
        int e=n<0?errno:0;
        if(ioctl(fd,ECCGETSTATS,&b)) return 4;
        if(n!=2048 || b.corrected!=a.corrected || b.failed!=a.failed)
            printf("%08x page=%u n=%d errno=%d corrected=%u failed=%u\n",i,(i/2048)%64,n,e,b.corrected-a.corrected,b.failed-a.failed);
        a=b;
    }
    puts("SCAN_DONE");
    return 0;
}
