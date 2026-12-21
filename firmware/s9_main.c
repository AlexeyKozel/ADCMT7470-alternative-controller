#define _GNU_SOURCE
#include "s9_report.h"
#include "cpu0.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <string.h>
#include <sys/eventfd.h>
#include <termios.h>
#include <unistd.h>

static volatile sig_atomic_t stop_fd=-1;
static void interrupt(int sig)
{
    (void)sig;
    int saved=errno;
    uint64_t one=1;
    if (stop_fd>=0) while (write(stop_fd,&one,sizeof one)<0 && errno==EINTR) {}
    errno=saved;
}

static uint64_t big(const unsigned char *p,unsigned n)
{
    uint64_t u=0;
    while (n--) u=(u<<8)|*p++;
    return u;
}

static int load(const char *file,const char *serial,const char *hz,boot_config *cfg)
{
    _Static_assert(sizeof(double)==8,"binary64 required");
    unsigned char data[369];
    uint32_t crc=0xffffffff;
    if (strlen(serial)!=9 || (strcmp(hz,"50") && strcmp(hz,"60"))) return 0;
    for (unsigned i=0;i<9;i++) {
        if (serial[i]<'0' || serial[i]>'9') return 0;
        cfg->serial=10*cfg->serial+serial[i]-'0';
    }
    FILE *f=fopen(file,"rb");
    if (!f) return 0;
    size_t n=fread(data,1,sizeof data,f);
    int ok=!ferror(f) && (n==64 || n==368) && feof(f);
    fclose(f);
    cfg->initial_setup=ok && n==64 && !memcmp(data,"S9D7470",7) &&
        (data[7]=='I' || data[7]=='V' || data[7]=='R' || data[7]=='N');
    if (cfg->initial_setup)
        cfg->nominal_mask=data[7]=='I'?0:data[7]=='V'?1:data[7]=='R'?2:3;
    if (!ok || (!cfg->initial_setup && memcmp(data,n==64?"S9D7470B":"S9D7470Z",8))) return 0;
    for (unsigned i=0;i<n-4;i++) {
        crc^=data[i];
        for (int j=0;j<8;j++) crc=(crc>>1)^((crc&1)?0xedb88320u:0);
    }
    if (~crc!=big(data+n-4,4)) return 0;
    cfg->has_zeros=n==368;
    if (cfg->has_zeros) {
        unsigned off=60;
        for (unsigned side=0;side<2;side++) for (unsigned mode=0;mode<3;mode++)
            for (unsigned i=0;i<(mode?7u:5u);i++,off+=8) {
                uint64_t bits=big(data+off,8);
                double *z=&cfg->zero[side][mode][i];
                memcpy(z,&bits,8);
                if (!isfinite(*z)) return 0;
            }
        if (off!=n-4) return 0;
    }
    cfg->reference_serial=big(data+8,4);
    cfg->mains=*hz=='5'?50:60;
    uint64_t v=big(data+44,8),r=big(data+52,8);
    memcpy(&cfg->vref,&v,8);
    memcpy(&cfg->ohm_ref,&r,8);
    if ((cfg->nominal_mask&1 && cfg->vref!=7.2) || (cfg->nominal_mask&2 && cfg->ohm_ref!=10000)) return 0;
    if (!cfg->serial || cfg->serial!=cfg->reference_serial ||
        !(cfg->vref>6 && cfg->vref<8 && cfg->ohm_ref>9000 && cfg->ohm_ref<11000)) return 0;
    if (cfg->has_zeros) printf("U17 zeros=38 DCV10 FRONT=%.17g REAR=%.17g\n",
                               cfg->zero[0][0][2],cfg->zero[1][0][2]);
    if (cfg->nominal_mask) puts("Initial profile: UNCALIBRATED before journal restore");
    printf("ADCMT 7470M s9d SN=%09u manual=%uHz %s Vref=%.17g Rref=%.17g %s=",
           cfg->serial,cfg->mains,cfg->initial_setup?"Initial Setup":"bank=B",cfg->vref,cfg->ohm_ref,
           cfg->initial_setup?"profile":"U17");
    for (unsigned i=12;i<44;i++) printf("%02x",data[i]);
    return puts("")>=0 && !fflush(stdout);
}

static int uart(const char *path)
{
    struct termios t;
    int fd=open(path,O_WRONLY|O_NOCTTY|O_CLOEXEC|O_NONBLOCK);
    if (fd<0 || tcgetattr(fd,&t)) return 0;
    t.c_cflag&=~(PARENB|CSTOPB|CSIZE|CRTSCTS);
    t.c_cflag|=CS8|CLOCAL|CREAD;
    t.c_iflag&=~(IXON|IXOFF|IXANY);
    t.c_oflag|=OPOST|ONLCR;
    if (cfsetispeed(&t,B115200) || cfsetospeed(&t,B115200) ||
        tcsetattr(fd,TCSANOW,&t) || fcntl(fd,F_SETFL,0) ||
        dup2(fd,STDOUT_FILENO)<0 || dup2(fd,STDERR_FILENO)<0) return 0;
    if (fd>2) close(fd);
    return 1;
}

int main(int argc,char **argv)
{
    static cpu1_boot boot;
    static cpu1 worker;
    static c1_shared shared;
    static s9_board board;
    static c1_gp0 gp;
    c1_hal hal={0};
    int lan=argc>1 && !strcmp(argv[1],"--serve");
    boot_config cfg={0};
    if ((argc!=5 && argc!=6) || (!lan && strcmp(argv[1],"--check") && strcmp(argv[1],"--run"))) {
        fputs("s9-post --check|--run|--serve FILE.s9p SERIAL 50|60 [UART_DEVICE]\n",stderr);
        return 2;
    }
    if (argc==6 && !uart(argv[5])) { perror("UART"); return 2; }
    if (!load(argv[2],argv[3],argv[4],&cfg)) {
        fputs("PROFILE rejected before device open\n",stderr); return 2;
    }
    if (!strcmp(argv[1],"--check")) return 0;
    c1_linux p={.core=1,.command=eventfd(0,EFD_NONBLOCK),.reply=eventfd(0,EFD_NONBLOCK),
                .stop=eventfd(0,EFD_NONBLOCK)};
    if (p.command<0 || p.reply<0 || p.stop<0) { perror("eventfd"); return 3; }
    stop_fd=lan ? eventfd(0,EFD_NONBLOCK):p.stop;
    if (stop_fd<0) return 3;
    struct sigaction action={.sa_handler=interrupt};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT,&action,NULL) || sigaction(SIGTERM,&action,NULL)) return 3;
    gp.fd=open("/dev/adc7470-afe",O_RDWR|O_CLOEXEC);
    int issue=gp.fd<0 ? errno:0;
    gp.use_dma=1;
    if (!issue && !s9_bind(&board,&gp,&hal,&p)) issue=EINVAL;
    if (lan) {
        cpu0_app app={&worker,&boot,&shared,&p,&board,hal,cfg,issue,stop_fd,0};
        int rc=cpu0_serve(&app,"0.0.0.0",5025);
        if (gp.fd>=0) close(gp.fd);
        stop_fd=-1;
        close(app.stop); close(p.stop); close(p.reply); close(p.command);
        return rc;
    }
    if (issue) { errno=issue; perror("GP0 open"); return 3; }
    puts("CPU1 cold POST + ACAL + DCV, S2MM enabled");
    if (fflush(stdout)) { close(gp.fd); return 3; }
    int rc=cpu1_boot_run(&boot,&worker,&shared,hal,cfg,&p);
    // One-shot diagnostic. Disarm only after verified digital OFF.
    int disabled=boot.off_confirmed && s9_disable(&board);
    int closed=close(gp.fd)==0;
    stop_fd=-1;
    close(p.stop); close(p.reply); close(p.command);
    if (!boot.enabled) {
        fprintf(stderr,"CPU1 preflight failed stage=%u GP0=%d (check affinity, reset and ABI)\n",
                boot.stage,gp.last_error);
        return 3;
    }
    s9_report(stdout,&boot,&board);
    printf("EXIT disabled=%d closed=%d\n",disabled,closed);
    if (fflush(stdout) || ferror(stdout)) return 6;
    if (rc!=1) return boot.error==BOOT_NO_STDT ? 4:5;
    return disabled && closed ? 0:5;
}
