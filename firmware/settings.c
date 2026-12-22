#define _GNU_SOURCE
#include "settings.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <mtd/mtd-user.h>
#include <unistd.h>

// Little-endian v2, accepts the 27-field v1 layout, two separate page programs per publication.
enum { PER_BLOCK=CFG_BLOCK/(2*CFG_PAGE), SLOTS=PER_BLOCK*CFG_BLOCKS };
typedef struct {
    uint32_t magic,serial;
    uint64_t generation;
    uint32_t slot,crc;
} header;
typedef struct { uint64_t value; uint32_t index,crc; } field;
typedef union {
    unsigned char bytes[CFG_PAGE];
    struct { header h; field f[CFG_MAX_FIELDS]; } record;
} page;
_Static_assert(sizeof(header)==24 && sizeof(field)==16 && sizeof(page)==CFG_PAGE,"format");
_Static_assert(2*sizeof(header)+sizeof(cfg_attachment)==CFG_PAGE,"ACAL attachment");
typedef struct { uint32_t tag,check; } seal;
enum { EXT_TAG=0x314c4e49 };

static uint32_t crc(const void *p,size_t n)
{
    const unsigned char *b=p;
    uint32_t v=~0u;
    while (n--) {
        v^=*b++;
        for (int j=0;j<8;j++) v=(v>>1)^((0u-(v&1))&0xedb88320u);
    }
    return ~v;
}

static uint32_t field_crc(header h,field f)
{
    unsigned char b[36];
    memcpy(b,&h,24); memcpy(b+24,&f,12);
    return crc(b,sizeof b);
}

static long attr(int i,const char *name)
{
    char path[128];
    snprintf(path,sizeof path,"/sys/class/mtd/mtd%d/%s",i,name);
    FILE *f=fopen(path,"r");
    long n;
    if (!f) return -1;
    int ok=fscanf(f,"%ld",&n)==1;
    fclose(f);
    return ok ? n : -1;
}

static int device(int net)
{
    unsigned bytes=(net ? CFG_NET_BLOCKS : CFG_BLOCKS)*CFG_BLOCK;
    for (int i=0;i<16;i++) {
        char path[128],name[32];
        snprintf(path,sizeof path,"/sys/class/mtd/mtd%d/name",i);
        FILE *f=fopen(path,"r");
        if (!f) continue;
        int ok=fscanf(f,"%31s",name)==1 && !strcmp(name,net ? "network" : "settings");
        fclose(f);
        if (!ok || attr(i,"offset")!=(net ? 221 : 222)*1048576L ||
            attr(i,"size")!=(long)bytes || attr(i,"bbt_blocks")!=0) continue;
        snprintf(path,sizeof path,"/dev/mtd%d",i);
        int fd=open(path,O_RDWR|O_SYNC|O_CLOEXEC);
        if (fd<0) return -1;
        struct mtd_info_user m;
        if (!ioctl(fd,MEMGETINFO,&m) && m.type==MTD_NANDFLASH &&
            m.size==bytes && m.writesize==CFG_PAGE &&
            m.erasesize==CFG_BLOCK && m.oobsize==64) return fd;
        close(fd);
    }
    return -1;
}

static int good(cfg_store *s,int block)
{
    off64_t pos=(off64_t)block*CFG_BLOCK;
    return s->emulated || ioctl(s->fd,MEMGETBADBLOCK,&pos)==0;
}

static int erase(cfg_store *s,int block)
{
    struct erase_info_user e={block*CFG_BLOCK,CFG_BLOCK};
    if (!s->emulated) return !ioctl(s->fd,MEMERASE,&e);
    page p;
    memset(&p,255,sizeof p);
    for (int i=0;i<CFG_BLOCK;i+=CFG_PAGE)
        if (pwrite(s->fd,&p,sizeof p,e.start+i)!=sizeof p) return 0;
    return 1;
}

static int valid(header h,unsigned serial,unsigned slot)
{
    return (h.magic==0x31474643 || h.magic==0x32474643) && h.serial==serial && h.generation &&
           h.slot==slot && h.crc==crc(&h,20);
}

static int attachment(const page *p,const page *c,cfg_attachment *out)
{
    seal mark;
    memcpy(&mark,p->bytes+CFG_PAGE-sizeof mark,sizeof mark);
    if (mark.tag==UINT32_MAX && mark.check==UINT32_MAX) {
        for (size_t i=sizeof(header);i<CFG_PAGE-sizeof(header);i++)
            if (c->bytes[i]!=255) return 0;
        *out=(cfg_attachment){0};
        return 1;
    }
    if (mark.tag!=EXT_TAG || mark.check!=crc(c->bytes,CFG_PAGE-sizeof(header))) return 0;
    memcpy(out,c->bytes+sizeof(header),sizeof *out);
    return out->length && out->length<=sizeof out->bytes;
}

static int commit(cfg_store *s,const cfg_values *v,int slot)
{
    page p,c,r;
    memset(&p,255,sizeof p);
    header h={0x32474643,s->serial,s->generation+1,(unsigned)slot,0};
    h.crc=crc(&h,20);
    p.record.h=h;
    // v24 LAN prefix occupies 246 bytes. Word 31 flags the extended CRC set.
    unsigned fields=s->serial==0x4e455431u && v->value[31] ? CFG_LAN_FIELDS : CFG_FIELDS;
    if (fields==CFG_LAN_FIELDS && (v->value[31]&255)==2) fields=CFG_WEB_FIELDS;
    // Keep the 40/46-word LAN prefix (including the password version)
    // readable by older slots. No NTP override leaves its suffix erased.
    if (s->serial==0x4e455431u && v->value[CFG_WEB_FIELDS]) fields=CFG_NTP_FIELDS;
    if (s->first==24 && v->value[CFG_FIELDS]) fields=CFG_ACAL_FIELDS;
    for (unsigned j=0;j<fields;j++) {
        field f={v->value[j],j,0};
        f.crc=field_crc(h,f);
        p.record.f[j]=f;
    }
    memset(&c,255,sizeof c);
    c.record.h=h;
    // Publication marker is on a different NAND page, written exactly once.
    memcpy(c.bytes+CFG_PAGE-24,&h,24);
    if (s->first==24 && s->attachment.length) {
        memcpy(c.bytes+sizeof h,&s->attachment,sizeof s->attachment);
        seal mark={EXT_TAG,crc(c.bytes,CFG_PAGE-sizeof h)};
        memcpy(p.bytes+CFG_PAGE-sizeof mark,&mark,sizeof mark);
    }
    int pos=slot*2*CFG_PAGE;
    for (int i=0;i<2;i++,pos+=CFG_PAGE) {
        const page *q=i ? &c : &p;
        if (pwrite(s->fd,q,sizeof p,pos)!=sizeof p ||
            pread(s->fd,&r,sizeof r,pos)!=sizeof r || memcmp(&r,q,sizeof r)) return 0;
        if (!i) p=r;
        else if (s->first==24 && !attachment(&p,&r,&s->attachment)) return 0;
    }
    // The verified data page is the only source for readback fields.
    for (unsigned j=0;j<fields;j++) s->saved.value[j]=p.record.f[j].value;
    if (s->serial==0x4e455431u && fields<CFG_NTP_FIELDS)
        memset(s->saved.value+CFG_WEB_FIELDS,0,(CFG_NTP_FIELDS-CFG_WEB_FIELDS)*sizeof(uint64_t));
    s->generation=h.generation;
    s->slot=slot;
    s->damaged=0;
    return 1;
}

static int rotate(cfg_store *s,const cfg_values *v)
{
    unsigned last=s->slot<0 ? 3 : (unsigned)s->slot/PER_BLOCK-s->first;
    for (unsigned i=1;i<s->blocks;i++) {
        int b=s->first+(last+i)%s->blocks;
        if (!good(s,b) || !erase(s,b)) continue;
        if (commit(s,v,b*PER_BLOCK)) return 1;
        break; // ambiguous program, rescan before writing anything else
    }
    s->failed=1;
    return 0;
}

static int load_store(cfg_store *s,unsigned serial,const char *path,const cfg_values *defaults,int kind)
{
    int acal=kind==1 || kind==3,net=kind==2;
    *s=(cfg_store){.fd=-1,.slot=-1,.serial=serial,.saved=*defaults,.failed=1};
    s->first=acal ? 24 : 0;
    s->blocks=net ? CFG_NET_BLOCKS : acal ? 8 : 24;
    if (path) {
        struct stat st;
        s->fd=open(path,O_RDWR|O_CLOEXEC);
        if (s->fd<0 || fstat(s->fd,&st) || !S_ISREG(st.st_mode) ||
            st.st_size!=(net ? CFG_NET_BLOCKS : CFG_BLOCKS)*CFG_BLOCK) return 0;
        s->emulated=1;
    } else s->fd=device(net);
    if (s->fd<0) return 0;
    page p,c;
    unsigned usable=0;
    uint64_t damaged_attachment=0;
    for (unsigned b=s->first;b<s->first+s->blocks;b++) {
        if (!good(s,b)) continue;
        usable++;
        for (int j=0;j<PER_BLOCK;j++) {
            int k=b*PER_BLOCK+j,pos=k*2*CFG_PAGE;
            if (pread(s->fd,&c,sizeof c,pos+CFG_PAGE)!=sizeof c) return 0;
            header h=c.record.h;
            if (!valid(h,serial,k) || h.generation<=s->generation ||
                memcmp(&h,c.bytes+CFG_PAGE-24,24)) continue;
            if (pread(s->fd,&p,sizeof p,pos)!=sizeof p) return 0;
            cfg_attachment extra={0};
            if (acal && !attachment(&p,&c,&extra)) {
                if (damaged_attachment<h.generation) damaged_attachment=h.generation;
                continue;
            }
            if (memcmp(&p.record.h,&h,24)) {
                if (extra.length && damaged_attachment<h.generation) damaged_attachment=h.generation;
                continue;
            }
            unsigned fields=h.magic==0x31474643 ? CFG_V1_FIELDS:CFG_FIELDS;
            if (net && fields!=CFG_FIELDS) continue;
            if (net && p.record.f[31].value) fields=CFG_LAN_FIELDS;
            if (net && (p.record.f[31].value&255)==2) fields=CFG_WEB_FIELDS;
            if (net) {
                for (unsigned i=sizeof(header)+CFG_WEB_FIELDS*sizeof(field);
                     i<sizeof(header)+CFG_NTP_FIELDS*sizeof(field);i++)
                    if (p.bytes[i]!=255) { fields=CFG_NTP_FIELDS; break; }
            }
            if (acal && fields==CFG_FIELDS) {
                // v2 pages left this entire suffix erased. Keep the v2 prefix for rollback.
                for (unsigned i=sizeof(header)+CFG_FIELDS*sizeof(field);
                     i<sizeof(header)+CFG_ACAL_FIELDS*sizeof(field);i++)
                    if (p.bytes[i]!=255) { fields=CFG_ACAL_FIELDS; break; }
            }
            if (acal || net) {
                unsigned i=0;
                for (;i<fields;i++) {
                    field f=p.record.f[i];
                    if (f.index!=i || f.crc!=field_crc(h,f)) break;
                }
                if (i!=fields) {
                    if (extra.length && damaged_attachment<h.generation) damaged_attachment=h.generation;
                    continue;
                }
            }
            if (acal) s->attachment=extra;
            s->generation=h.generation;
            s->slot=k;
            s->damaged=0;
            s->saved=*defaults;
            for (unsigned i=0;i<fields;i++) {
                field f=p.record.f[i];
                if (f.index==i && f.crc==field_crc(h,f)) s->saved.value[i]=f.value;
                else s->damaged++;
            }
        }
    }
    // An incomplete commit has no double marker. A committed, damaged
    // profile must not quietly revert a selected ON bank to BYPASS.
    if (usable<2 || damaged_attachment>s->generation) return 0;
    if (kind==3) {
        // Never initialise a foreign, corrupt or interrupted bank as blank.
        if (!s->generation) {
            page erased;
            memset(&erased,255,sizeof erased);
            for (unsigned b=s->first;b<s->first+s->blocks;b++) if (good(s,b))
                for (unsigned j=0;j<CFG_BLOCK;j+=CFG_PAGE)
                    if (pread(s->fd,&p,sizeof p,b*CFG_BLOCK+j)!=sizeof p ||
                        memcmp(&erased,&p,sizeof p)) return 0;
        }
        s->failed=0;
        return 1;
    }
    s->failed=0;
    if (!s->generation && !rotate(s,defaults)) return 0;
    // Initial copies replace the two legacy UBI volume tables in blocks 4/5.
    if (s->generation==1 && !rotate(s,&s->saved)) return 0;
    return 1;
}

int cfg_open(cfg_store *s,unsigned serial,const char *path,const cfg_values *defaults)
{
    return load_store(s,serial,path,defaults,0);
}

int cfg_scan_acal(cfg_store *s,unsigned serial,const char *path)
{
    return load_store(s,serial|0x80000000u,path,&(cfg_values){0},3);
}

int cfg_open_acal(cfg_store *s,unsigned serial,const char *path,const cfg_values *defaults)
{
    return load_store(s,serial|0x80000000u,path,defaults,1);
}

int cfg_open_net(cfg_store *s,const char *path,const cfg_values *defaults)
{
    // Board identity survives user changes of the instrument serial number.
    return load_store(s,0x4e455431u,path,defaults,2);
}

static int write_store(cfg_store *s,const cfg_values *v,int changed)
{
    if (s->failed || s->fd<0 || s->generation==UINT64_MAX) return 0;
    if (!s->generation) return s->first==24 && rotate(s,v) && rotate(s,v);
    if (!changed && !memcmp(v,&s->saved,sizeof *v)) return 1;
    int k=s->slot+1;
    if (k%PER_BLOCK) {
        page p,blank;
        memset(&blank,255,sizeof blank);
        for (int i=0;i<2;i++) {
            if (pread(s->fd,&p,sizeof p,(2*k+i)*CFG_PAGE)!=sizeof p) {
                s->failed=1;
                return 0;
            }
            if (memcmp(&p,&blank,sizeof p)) return rotate(s,v);
        }
        if (commit(s,v,k)) return 1;
        s->failed=1;
        return 0;
    }
    return rotate(s,v);
}

int cfg_write(cfg_store *s,const cfg_values *v)
{
    return write_store(s,v,0);
}

int cfg_write_attached(cfg_store *s,const cfg_values *v,const void *data,size_t length)
{
    if (s->first!=24 || !data || !length || length>sizeof s->attachment.bytes) return 0;
    cfg_store next=*s;
    next.attachment.length=length;
    memset(next.attachment.bytes,255,sizeof next.attachment.bytes);
    memcpy(next.attachment.bytes,data,length);
    if (!write_store(&next,v,1)) { s->failed=1; return 0; }
    *s=next;
    return 1;
}
