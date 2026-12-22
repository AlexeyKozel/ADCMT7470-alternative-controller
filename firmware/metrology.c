#define _GNU_SOURCE
#include "metrology.h"
#include "settings.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <mtd/mtd-user.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

// V1 manual observations remain readable. V2 stores a complete applied S9 bank.
enum { FIRST=2, BLOCKS=12, PER=CFG_BLOCK/(2*CFG_PAGE), MAX=BLOCKS*PER };
typedef struct {
    uint32_t magic,serial,seq,day,kind,previous;
    uint64_t profile,bank;
    double assigned,value,U,k,base;
    char standard[48];
} observation;
typedef union {
    unsigned char bytes[CFG_PAGE];
    struct { observation row; uint32_t crc,format; cal_bank bank; cal_scatter scatter; } data;
    struct { uint32_t magic,seq,crc,serial; } seal;
} frame;
_Static_assert(offsetof(cal_bank,relative)==1536,"S9 bank v2 prefix");
_Static_assert(offsetof(frame,data.scatter)==1888 && sizeof(cal_scatter)==160,"paired statistics v1");
_Static_assert(sizeof(observation)==128 && sizeof(frame)==CFG_PAGE,"journal ABI");
typedef struct {
    observation rows[MAX];
    uint32_t checks[MAX];
    double temperature[MAX];
    cal_scatter scatter[MAX];
    cal_bank latest;
    unsigned count,tail,crc,legacy,broken;
} book;
static book copies[2];
static unsigned char block[CFG_BLOCK];
static int loaded;
static uint32_t checksum(const void *src,size_t n)
{
    const unsigned char *p=src;
    uint32_t c=~0u;
    while (n--) {
        c^=*p++;
        for (int i=0;i<8;i++) c=(c>>1)^((0u-(c&1))&0xedb88320u);
    }
    return ~c;
}
static int blank(const unsigned char *p,size_t n)
{
    while (n--) if (*p++!=255) return 0;
    return 1;
}
// Linux MTD indices may change even if the partition map stays the same.
static int find_partition(const char *root,const char *name,unsigned expected)
{
    char path[512],label[32];
    int found=-1;
    for (int id=0;id<16;id++) {
        snprintf(path,sizeof path,"%s/mtd%d/name",root,id);
        FILE *f=fopen(path,"r");
        if (!f) continue;
        int match=fscanf(f,"%31s",label)==1 && !strcmp(label,name);
        fclose(f);
        if (!match) continue;
        if (found>=0) return -1;
        snprintf(path,sizeof path,"%s/mtd%d/offset",root,id);
        f=fopen(path,"r");
        if (!f) return -1;
        unsigned offset;
        int ok=fscanf(f,"%u",&offset)==1 && offset==expected;
        fclose(f);
        if (!ok) return -1;
        found=id;
    }
    return found;
}
static int open_copy(const met_context *ctx,int side)
{
    char path[512];
    const char *name=side?"cal_b":"cal_a";
    if (ctx->host) {
        if (!ctx->test_dir || snprintf(path,sizeof path,"%s/%s",ctx->test_dir,name)>=(int)sizeof path) return -1;
        int fd=open(path,O_RDWR|O_CLOEXEC|O_NOFOLLOW);
        struct stat st;
        if (fd>=0 && !fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size==16<<20) return fd;
        if (fd>=0) close(fd);
        return -1;
    }
    int id=find_partition("/sys/class/mtd",name,(42u+16u*side)<<20);
    if (id<0) return -1;
    snprintf(path,sizeof path,"/dev/mtd%d",id);
    int fd=open(path,O_RDWR|O_CLOEXEC|O_SYNC);
    if (fd<0) return -1;
    struct mtd_info_user m;
    if (!ioctl(fd,MEMGETINFO,&m) && m.type==MTD_NANDFLASH && m.size==16<<20 &&
        m.writesize==CFG_PAGE && m.erasesize==CFG_BLOCK && m.oobsize==64) return fd;
    close(fd);
    return -1;
}
static int legacy(int side,uint32_t serial)
{
    (void)side;
    (void)serial;
    return 0;
}
static off_t addr(unsigned slot)
{
    return FIRST*CFG_BLOCK+slot*2*CFG_PAGE;
}
static frame seal(const frame *p)
{
    frame x;
    memset(&x,255,sizeof x);
    x.seal.magic=0x31434d45;
    x.seal.seq=p->data.row.seq;
    x.seal.crc=p->data.crc;
    x.seal.serial=p->data.row.serial;
    return x;
}
enum { APPLIED=0x324f4d45 };
static uint32_t digest(frame p)
{
    if (p.data.row.magic!=APPLIED) return checksum(&p.data.row,sizeof(observation));
    p.data.crc=0;
    return checksum(&p,sizeof p);
}
static int standard_name(const char *);
static int valid_scatter(unsigned kind,const cal_scatter *s)
{
    if (s->magic!=CAL_SD_V1) return 0;
    if (kind>=2) {
        if (s->count!=CAL_ZERO_ROWS || s->kept<CAL_ZERO_MIN || s->kept>CAL_ZERO_MAX ||
            s->skip!=1 || (s->hz!=50 && s->hz!=60)) return 0;
    } else if (s->count!=(kind ? 4 : 2) || s->kept!=10 || s->skip || s->hz) return 0;
    for (unsigned i=0;i<s->count;i++) if (!isfinite(s->sd[i]) || s->sd[i]<0) return 0;
    return 1;
}
static void scan(book *b,int fd,int side,const met_context *ctx)
{
    memset(b,0,sizeof *b);
    if (fd<0) { b->broken=1; return; }
    for (unsigned j=0;j<BLOCKS;j++) {
        off64_t pos=addr(j*PER);
        if ((!ctx->host && ioctl(fd,MEMGETBADBLOCK,&pos)!=0) ||
            pread(fd,block,sizeof block,pos)!=sizeof block) { b->broken=1; return; }
        if (legacy(side,ctx->serial)) { b->legacy|=1u<<j; continue; }
        for (unsigned i=0;i<PER;i++) {
            const unsigned char *src=block+i*2*CFG_PAGE;
            if (blank(src,2*CFG_PAGE)) continue;
            b->tail=j*PER+i+1;
            frame p;
            memcpy(&p,src,sizeof p);
            observation *r=&p.data.row;
            if (r->magic!=0x314f4d45 && r->magic!=APPLIED) { b->broken=1; return; }
            if (blank(src+CFG_PAGE,CFG_PAGE)) continue;
            frame check=seal(&p);
            if (r->serial!=ctx->serial || r->seq!=b->count+1 || r->previous!=b->crc ||
                r->kind>3 || (r->kind>1 && r->magic!=APPLIED) || !memchr(r->standard,0,sizeof r->standard) ||
                !standard_name(r->standard) || p.data.crc!=digest(p) || memcmp(src+CFG_PAGE,&check,sizeof check)) {
                b->broken=1;
                return;
            }
            if (r->magic==APPLIED) {
                cal_bank *bank=&p.data.bank;
                // Legacy v2 snapshots left the extension erased. CRC was checked above.
                cal_relative blank;
                memset(&blank,255,sizeof blank);
                if (!memcmp(&bank->relative,&blank,sizeof blank)) bank->relative=(cal_relative){0};
                if (p.data.format!=2 || bank->generation!=r->bank+1 || bank->external!=bank->generation ||
                    bank->generation<=b->latest.generation ||
                    (r->kind<2 ? bank->factors.cid[r->kind]!=r->value :
                        bank->zero_generation[r->kind-2]!=bank->generation ||
                        bank->zero[r->kind-2][0][2]!=r->value)) {
                    b->broken=1;
                    return;
                }
                b->temperature[b->count]=r->kind<2 ? bank->factors.cid[19+r->kind] : bank->temperature[r->kind-2];
                // Earlier snapshots left this tail erased. The existing CRC
                // and seal cover all 2048 bytes, including the new extension.
                if (p.data.scatter.magic==CAL_SD_V1) {
                    if (!valid_scatter(r->kind,&p.data.scatter)) { b->broken=1; return; }
                    b->scatter[b->count]=p.data.scatter;
                }
                b->latest=*bank;
            }
            b->checks[b->count]=p.data.crc;
            b->rows[b->count++]=*r;
            b->crc=p.data.crc;
        }
    }
}
static int prepare(int fd,book *b,int side,const met_context *ctx)
{
    unsigned j=b->tail/PER;
    if (b->tail>=MAX) return 0;
    off_t pos=addr(b->tail);
    if (b->legacy&(1u<<j)) {
        if (b->tail%PER || pread(fd,block,sizeof block,pos)!=sizeof block || !legacy(side,ctx->serial)) return 0;
        struct erase_info_user range={(uint32_t)pos,CFG_BLOCK};
        if (ctx->host) {
            memset(block,255,sizeof block);
            if (pwrite(fd,block,sizeof block,pos)!=sizeof block) return 0;
        } else if (ioctl(fd,MEMERASE,&range)) return 0;
        if (pread(fd,block,sizeof block,pos)!=sizeof block || !blank(block,sizeof block)) return 0;
        b->legacy&=~(1u<<j);
    }
    return pread(fd,block,2*CFG_PAGE,pos)==2*CFG_PAGE && blank(block,2*CFG_PAGE);
}
static int program(int fd,const frame *p,off_t pos,int host)
{
    frame readback;
    return pwrite(fd,p,sizeof *p,pos)==sizeof *p && (!host || !fsync(fd)) &&
        pread(fd,&readback,sizeof readback,pos)==sizeof readback && !memcmp(p,&readback,sizeof readback);
}
static int standard_name(const char *s)
{
    const unsigned char *p=(const unsigned char *)s;
    if (!*p || strlen(s)>=48 || strspn(s," ")==strlen(s)) return 0;
    while (*p) {
        if (*p>=0x20 && *p<=0x7e && *p!=34 && *p!=92 && *p!=44) { p++; continue; }
        if ((*p==0xd0 || *p==0xd1) && (p[1]&0xc0)==0x80) { p+=2; continue; }
        return 0;
    }
    return 1;
}
static int parse(const met_context *c,const char *body,observation *r,int automatic)
{
    char buf[321],*p=buf;
    if (strlen(body)>=sizeof buf) return 400;
    strcpy(buf,body);
    // boot,serial,bank,count,UTC day,kind,standard,assigned,value,U ppm,k
    double v[11]={0};
    const char *standard=NULL;
    for (int i=0;i<11;i++) {
        char *s=strsep(&p,",");
        if (!s || !*s) return 400;
        if (automatic && i==8) {
            if (strcmp(s,v[5]>=2?"SHORT":"AUTO")) return 400;
            continue;
        }
        if (i==6) {
            if (!standard_name(s)) return 400;
            standard=s;
            continue;
        }
        if (s[strspn(s,"0123456789.eE+-")]) return 400;
        char *end;
        errno=0;
        v[i]=strtod(s,&end);
        if (errno || *end || !isfinite(v[i]) || (i<6 && trunc(v[i])!=v[i])) return 400;
    }
    int zero=automatic && (v[5]==2 || v[5]==3);
    if (zero && (v[7]!=0 || v[9]!=0 || v[10]!=0)) return 400;
    if (p || v[4]<0 || v[4]>47481 || v[5]<0 || (!zero && (v[5]>1 || v[7]<=0)) || v[7]>1e10 ||
        (!automatic && (v[8]<(v[5]?9000:6) || v[8]>(v[5]?11000:8))) ||
        v[9]<0 || v[9]>1e6 || (v[9]?v[10]<1 || v[10]>100:v[10]!=0)) return 400;
    if (!zero && (!isfinite(c->ref[(unsigned)v[5]]) || c->ref[(unsigned)v[5]]<=0)) return 409;
    if (v[0]!=c->boot || v[1]!=c->serial || v[2]!=c->bank || v[3]!=copies[0].count) return 409;
    *r=(observation){.magic=0x314f4d45,.serial=c->serial,.seq=copies[0].count+1,
        .day=v[4],.kind=v[5],.previous=copies[0].crc,.profile=c->profile,.bank=c->bank,
        .assigned=v[7],.value=v[8],.U=v[9],.k=v[10],.base=zero?0:c->ref[(unsigned)v[5]]};
    strcpy(r->standard,standard);
    return 200;
}

static unsigned common(void)
{
    unsigned n=0;
    while (n<copies[0].count && n<copies[1].count &&
           copies[0].checks[n]==copies[1].checks[n] && !memcmp(&copies[0].rows[n],&copies[1].rows[n],sizeof(observation))) n++;
    return n;
}
static int healthy(unsigned n)
{
    for (int i=0;i<2;i++) if (copies[i].broken || copies[i].count!=n) return 0;
    return 1;
}
static int access_books(const met_context *c,const char *body,const cal_bank *bank,const cal_scatter *stats)
{
    int fd[2]={open_copy(c,0),open_copy(c,1)};
    for (int i=0;i<2;i++) scan(&copies[i],fd[i],i,c);
    int rc=200;
    if (body) {
        frame p;
        memset(&p,255,sizeof p);
        observation r={0};
        unsigned n=common();
        if (!healthy(n)) { rc=409; goto done; }
        rc=parse(c,body,&r,bank!=NULL);
        if (rc!=200) goto done;
        if (bank) {
            double value=r.kind<2 ? bank->factors.cid[r.kind] : bank->zero[r.kind-2][0][2];
            if (!isfinite(value) || bank->generation!=r.bank+1 || bank->external!=bank->generation ||
                (r.kind<2 ? (value<=(r.kind?9000:6) || value>=(r.kind?11000:8) ||
                 bank->factors.cid[23+r.kind]!=r.assigned) :
                 (bank->zero_generation[r.kind-2]!=bank->generation ||
                  !isfinite(bank->temperature[r.kind-2]) ||
                  (r.kind==2 && bank->factors.cid[25]!=value)))) { rc=409; goto done; }
            r.magic=APPLIED;
            r.value=value;
            p.data.bank=*bank;
            p.data.format=2;
            if (stats && stats->magic) {
                if (!valid_scatter(r.kind,stats)) { rc=409; goto done; }
                p.data.scatter=*stats;
            } else if (r.kind<2) { rc=409; goto done; }
        }
        p.data.row=r;
        p.data.crc=digest(p);
        frame marker=seal(&p);
        rc=500;
        if (copies[0].tail>=MAX || copies[1].tail>=MAX) { rc=507; goto done; }
        for (int i=0;i<2;i++) if (!prepare(fd[i],&copies[i],i,c)) goto done;
        for (int i=0;i<2;i++) if (!program(fd[i],&p,addr(copies[i].tail),c->host)) goto done;
        for (int i=0;i<2;i++) if (!program(fd[i],&marker,addr(copies[i].tail)+CFG_PAGE,c->host)) goto done;
        for (int i=0;i<2;i++) scan(&copies[i],fd[i],i,c);
        if (healthy(n+1) && common()==n+1) rc=200;
    }
done:
    for (int i=0;i<2;i++) if (fd[i]>=0) close(fd[i]);
    return rc;
}
// AUTO is a distinct wire format, forbidden for manual entries.
// The measured result always comes from CPU1, never from the browser.
int met_begin(const met_context *c,const char *body,unsigned *kind,double *ref)
{
    loaded=0;
    access_books(c,NULL,NULL,NULL);
    if (!healthy(common())) return 409;
    if (copies[0].tail>=MAX || copies[1].tail>=MAX) return 507;
    observation r={0};
    int rc=parse(c,body,&r,1);
    if (rc!=200) return rc;
    *kind=r.kind;
    *ref=r.assigned;
    if (r.kind>=2) return 200;
    return *ref>=(r.kind?9000:9) && *ref<=(r.kind?11000:11) ? 200:400;
}
int met_commit(const met_context *c,const char *body,const cal_bank *bank,cal_bank *check,const cal_scatter *stats)
{
    if (!bank || bank->factors.inl.count) return 0;
    loaded=0;
    if (access_books(c,body,bank,stats)!=200 || memcmp(&copies[0].latest,&copies[1].latest,sizeof *check))
        return 0;
    if (stats && stats->magic)
        for (int i=0;i<2;i++)
            if (!copies[i].count || memcmp(&copies[i].scatter[copies[i].count-1],stats,sizeof *stats))
                return 0;
    *check=copies[0].latest;
    return !memcmp(check,bank,sizeof *check);
}
int met_restore(const met_context *c,cal_bank *bank,unsigned *calibrated)
{
    loaded=0;
    access_books(c,NULL,NULL,NULL);
    unsigned n=common();
    // Only applied external transfers in the verified common prefix count.
    // Manual observations, ZCAL and unpaired writes cannot qualify a reference.
    *calibrated=0;
    for (unsigned i=0;i<n;i++) {
        const observation *r=&copies[0].rows[i];
        if (r->magic==APPLIED && r->kind<2) *calibrated|=1u<<r->kind;
    }
    // Loss of power between the two markers leaves only A one record ahead.
    // B still holds the complete previous snapshot. Keep the journal read-only.
    if (!copies[0].broken && !copies[1].broken && copies[0].count==n+1 && copies[1].count==n) {
        *bank=copies[1].latest;
        return 1;
    }
    if (!healthy(n) || memcmp(&copies[0].latest,&copies[1].latest,sizeof *bank)) return 0;
    *bank=copies[0].latest;
    return 1;
}
static int load_books(const met_context *c,const char *body)
{
    static unsigned serial;
    if (!loaded || body || serial!=c->serial || c->host) {
        int rc=access_books(c,body,NULL,NULL);
        loaded=rc==200;
        serial=c->serial;
        if (!loaded) return rc;
    }
    return 200;
}

// Bound each response even when all journal records contain 19 values.
int met_statistics(const met_context *c,unsigned seq,char *out,unsigned size)
{
    int rc=load_books(c,NULL);
    if (rc!=200) return rc;
    if (!seq || seq>common()) return 404;
    const cal_scatter *s=&copies[0].scatter[seq-1];
    const observation *r=&copies[0].rows[seq-1];
    FILE *f=fmemopen(out,size,"w");
    if (!f) return 500;
    fprintf(f,"{\"seq\":%u,\"kind\":%u,\"statistics\":",seq,r->kind);
    if (!s->magic) fputs("null",f);
    else {
        fprintf(f,"{\"version\":1,\"kept\":%u,\"skip\":%u,\"ticks3MHz\":%u,\"sd\":[",
                s->kept,s->skip,s->hz ? 30000000u/s->hz : 600000u);
        for (unsigned i=0;i<s->count;i++) fprintf(f,"%s%.17g",i?",":"",s->sd[i]);
        fputs("]}",f);
    }
    fputc('}',f);
    int error=fflush(f) || ferror(f) || ftell(f)>=(long)size;
    return fclose(f) || error ? 500 : 200;
}

int met_request(const met_context *c,const char *body,char *out,unsigned size)
{
    int rc=load_books(c,body);
    if (rc!=200) return rc;
    unsigned n=common();
    int ok=healthy(n);
    unsigned used=copies[0].tail>copies[1].tail?copies[0].tail:copies[1].tail;
    FILE *f=fmemopen(out,size,"w");
    if (!f) return 500;
    fprintf(f,"{\"serial\":\"%09u\",\"healthy\":%d,\"free\":%u,\"rows\":[",c->serial,ok,ok?MAX-used:0);
    for (unsigned i=0;i<n;i++) {
        const observation *r=&copies[0].rows[i];
        fprintf(f,"%s[%u,%u,%u,\"%s\",%.17g,%.17g,",i?",":"",r->seq,r->day,r->kind,r->standard,r->assigned,r->value);
        if (r->U) fprintf(f,"%.17g,%.17g",r->U,r->k);
        else fputs("null,null",f);
        fprintf(f,",%.17g,%"PRIu64",%"PRIu64",%"PRIu64",",r->base,r->profile,r->bank,r->magic==APPLIED?r->bank+1:UINT64_C(0));
        if (r->magic==APPLIED) fprintf(f,"%.17g]",copies[0].temperature[i]);
        else fputs("null]",f);
    }
    fputs("]}",f);
    int error=fflush(f) || ferror(f) || ftell(f)>=(long)size;
    return fclose(f) || error ? 500 : 200;
}
