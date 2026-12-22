// Public HTTP(S) front end. One bounded request per connection. Never forward
// client headers, credentials, or arbitrary paths to the loopback instrument.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <openssl/ssl.h>
#include <openssl/rand.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { BACKEND=18080, MAX_WORKERS=8, SESSION_SECONDS=1800 };
static SSL_CTX *ctx;
static atomic_int workers;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static char token[65];
static unsigned char initial[48];
static time_t expires,retry,blink;
static int testing;
typedef struct { int fd; SSL *tls; char ip[16]; } client;

static time_t now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec;
}

static void timeout(int fd)
{
    struct timeval t={.tv_sec=6};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof t);
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof t);
}

static int output(client *c,const char *p,int n)
{
    while (n>0) {
        int k=c->tls?SSL_write(c->tls,p,n):(int)send(c->fd,p,n,MSG_NOSIGNAL);
        if (k<=0) return 0;
        p+=k; n-=k;
    }
    return 1;
}

static void reply(client *c,int code,const char *headers,const char *body)
{
    char line[1024];
    int n=snprintf(line,sizeof line,"HTTP/1.1 %d %s\r\nConnection: close\r\nCache-Control: no-store\r\n"
        "Content-Type: application/json\r\nContent-Length: %zu\r\n%s\r\n%s",
        code,code==200?"OK":code==303?"See Other":"Error",strlen(body),headers,body);
    if (n>0 && n<(int)sizeof line) output(c,line,n);
}
static void error(client *c,int code) { reply(c,code,"","{}"); }

static int request(const char *path,const char *body)
{
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(BACKEND),.sin_addr={htonl(INADDR_LOOPBACK)}};
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
    if (fd<0) return -1;
    timeout(fd);
    if (!connect(fd,(void *)&addr,sizeof addr) &&
        dprintf(fd,"%s %s HTTP/1.1\r\nHost: 127.0.0.1:18080\r\nOrigin: http://127.0.0.1:18080\r\n"
                   "X-7470-Panel: 1\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n%s",
                   body?"POST":"GET",path,body?strlen(body):0,body?body:"")>0) return fd;
    close(fd);
    return -1;
}

static void hex(char *dest,const unsigned char *src,int n)
{
    for (int i=0;i<n;i++) sprintf(dest+2*i,"%02x",src[i]);
}

static int verifier(unsigned char data[48],int write_mode)
{
    char encoded[97],buf[1024];
    if (write_mode) hex(encoded,data,48);
    int fd=request("/internal/verifier",write_mode?encoded:NULL);
    if (fd<0) return 0;
    int n=recv(fd,buf,sizeof buf-1,MSG_WAITALL);
    close(fd);
    if (n<16) return 0;
    buf[n]=0;
    if (!write_mode && !strncmp(buf,"HTTP/1.1 204 ",13)) {
        memcpy(data,initial,48);
        return 1;
    }
    if (strncmp(buf,"HTTP/1.1 200 ",13)) return 0;
    if (write_mode) return 1;
    char *end=strstr(buf,"\r\n\r\n");
    if (!end || end+4+48!=buf+n) return 0;
    memcpy(data,end+4,48);
    return 1;
}

static int derive(const char *password,unsigned char out[48])
{
    return PKCS5_PBKDF2_HMAC(password,-1,out,16,600000,EVP_sha256(),32,out+16);
}

static int valid(const char *cookie)
{
    if (!cookie || !token[0] || now()>=expires) return 0;
    const char *p=cookie;
    while (*p) {
        while (*p==' ') p++;
        size_t n=strcspn(p,";");
        if (n==76 && !memcmp(p,"__Host-7470=",12) && !CRYPTO_memcmp(p+12,token,64)) return 1;
        p+=n;
        if (*p) p++;
    }
    return 0;
}

static void access_request(client *c,const char *path,char *body,const char *cookie)
{
    int change=!strcmp(path,"/api/password"),code=401;
    unsigned char hash[48],check[48],bytes[32];
    char headers[256]="";
    if (pthread_mutex_trylock(&lock)) { error(c,429); return; }
    if (change && !valid(cookie)) goto done;
    if (now()<retry) { code=429; goto done; }
    char *next=strchr(body,'\n');
    if (change) {
        if (!next || strlen(next+1)>128 || strchr(next+1,'\n')) { code=400; goto done; }
        *next++=0;
        if (strspn(next," \t\r")==strlen(next)) { code=400; goto done; }
    }
    if (!*body || strlen(body)>128) goto done;
    if (!verifier(hash,0)) { code=503; goto done; }
    memcpy(check,hash,16);
    if (!derive(body,check) || CRYPTO_memcmp(hash,check,48)) { retry=now()+2; goto done; }
    if (!RAND_bytes(bytes,32)) { code=503; goto done; }
    if (change && (!RAND_bytes(hash,16) || !derive(next,hash) || !verifier(hash,1))) {
        code=503; goto done;
    }
    hex(token,bytes,32);
    expires=now()+SESSION_SECONDS;
    snprintf(headers,sizeof headers,"Set-Cookie: __Host-7470=%s; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=%d\r\n",token,SESSION_SECONDS);
    code=200;
done:
    pthread_mutex_unlock(&lock);
    OPENSSL_cleanse(hash,sizeof hash);
    OPENSSL_cleanse(check,sizeof check);
    OPENSSL_cleanse(bytes,sizeof bytes);
    reply(c,code,headers,code==200?"{\"edit\":true}":"{}");
}

static int led(const char *key,const char *value)
{
    if (testing) return 1;
    char path[96];
    snprintf(path,sizeof path,"/sys/class/leds/d2/%s",key);
    FILE *f=fopen(path,"w");
    if (!f) return 0;
    int ok=fputs(value,f)>=0;
    return !fclose(f) && ok;
}

static void identify(client *c)
{
    pthread_mutex_lock(&lock);
    int ok=led("trigger","timer") && led("delay_on","100") && led("delay_off","100");
    if (ok) blink=now()+10;
    else led("trigger","heartbeat");
    pthread_mutex_unlock(&lock);
    reply(c,ok?200:503,"","{}");
}

static int public_xml(const char *path)
{
    return !strcasecmp(path,"/lxi/identification") ||
           !strcasecmp(path,"/lxi/schemas/InstrumentIdentification/2.0") ||
           !strcasecmp(path,"/InstrumentIdentification/2.0");
}

static void serve(client *c,char *buf)
{
    int used=0;
    char *end=NULL;
    time_t limit=now()+7;
    while (!end) {
        if (used>=8191 || now()>limit) return;
        int n=c->tls?SSL_read(c->tls,buf+used,8191-used):(int)recv(c->fd,buf+used,8191-used,0);
        if (n<=0 || memchr(buf+used,0,n)) return;
        used+=n; buf[used]=0;
        end=strstr(buf,"\r\n\r\n");
    }
    char *body=end+4;
    *end=0;
    char *save,*line=strtok_r(buf,"\r\n",&save);
    char method[8],path[100],extra;
    int pos=0;
    if (!line || sscanf(line,"%7s %99s HTTP/1.1%n%c",method,path,&pos,&extra)!=2 || !pos)
        return error(c,400);
    int post=!strcmp(method,"POST");
    if (!post && strcmp(method,"GET")) return error(c,405);
    char *host=NULL,*origin=NULL,*cookie=NULL,*length=NULL,*marker=NULL;
    while ((line=strtok_r(NULL,"\r\n",&save))) {
        char *v=strchr(line,':');
        if (!v) return error(c,400);
        *v++=0;
        while (*v==' ' || *v=='\t') v++;
        char **field=!strcasecmp(line,"Host")?&host:!strcasecmp(line,"Origin")?&origin:
                     !strcasecmp(line,"Cookie")?&cookie:!strcasecmp(line,"Content-Length")?&length:
                     !strcasecmp(line,"X-7470-Panel")?&marker:NULL;
        if (!strcasecmp(line,"Transfer-Encoding") || (field && *field)) return error(c,400);
        if (field) *field=v;
    }
    if (!host || !*host || strlen(host)>90 || strspn(host,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.:-")!=strlen(host))
        return error(c,400);
    if (length && (!*length || strlen(length)>4 || strspn(length,"0123456789")!=strlen(length)))
        return error(c,400);
    int len=length?atoi(length):0;
    if (len>(!strcmp(path,"/api/inl")?2048:512) || (!post && len) ||
        body-buf+len>=8192 || used>body-buf+len) return error(c,400);
    if (!c->tls) {
        if (post) return error(c,403);
        if (!public_xml(path)) {
            char location[144];
            snprintf(location,sizeof location,"Location: https://%s%s%s\r\n",c->ip,testing?":18443":"",
                     !strcmp(path,"/lxi") || !strcmp(path,"/lxi/")?"/lxi":"/");
            return reply(c,303,location,"{}");
        }
    }
    if (post) {
        if (!marker || strcmp(marker,"1") || !origin || strncmp(origin,"https://",8) ||
            strcasecmp(origin+8,host)) return error(c,403);
        while (used<body-buf+len) {
            if (now()>limit) return;
            int n=SSL_read(c->tls,buf+used,body-buf+len-used);
            if (n<=0 || memchr(buf+used,0,n)) return;
            used+=n;
        }
        body[len]=0;
        if (!strcmp(path,"/api/login") || !strcmp(path,"/api/password"))
            return access_request(c,path,body,cookie);
        if (!strcmp(path,"/api/identify")) return identify(c);
    }
    int measure=!strcmp(path,"/api/acal") || !strcmp(path,"/api/start") || !strcmp(path,"/api/continuous") || !strcmp(path,"/api/abort") || !strcmp(path,"/api/az");
    if ((post && !measure) || !strcmp(path,"/api/access")) {
        pthread_mutex_lock(&lock);
        int edit=valid(cookie);
        if (post && edit && !strcmp(path,"/api/logout")) OPENSSL_cleanse(token,sizeof token);
        pthread_mutex_unlock(&lock);
        if (!post) return reply(c,200,"",edit?"{\"edit\":true}":"{\"edit\":false}");
        if (!edit) return error(c,401);
        if (!strcmp(path,"/api/logout"))
            return reply(c,200,"Set-Cookie: __Host-7470=; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=0\r\n","{}");
    }
    if (!public_xml(path) && strcmp(path,"/") && strcmp(path,"/lxi") && strcmp(path,"/lxi/") &&
        strncmp(path,"/api/",5)) return error(c,404);
    int fd=request(path,post?body:NULL);
    if (fd<0) return error(c,503);
    int n;
    while ((n=recv(fd,buf,8192,0))>0 && output(c,buf,n)) {}
    close(fd);
}

static void *worker(void *arg)
{
    client *c=arg;
    char buf[8192];
    timeout(c->fd);
    if (!c->tls || (SSL_set_fd(c->tls,c->fd) && SSL_accept(c->tls)==1)) {
        serve(c,buf);
        if (c->tls) SSL_shutdown(c->tls);
    }
    OPENSSL_cleanse(buf,sizeof buf);
    SSL_free(c->tls);
    close(c->fd);
    free(c);
    atomic_fetch_sub(&workers,1);
    return NULL;
}

static int listener(unsigned port)
{
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0),one=1;
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(port),
        .sin_addr={htonl(testing?INADDR_LOOPBACK:INADDR_ANY)}};
    if (fd<0 || setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one) ||
        bind(fd,(void *)&addr,sizeof addr) || listen(fd,12)) exit(2);
    return fd;
}

int main(int argc,char **argv)
{
    testing=argc==2;
    if (chdir(testing?argv[1]:"/etc/web")) return 2;
    if (!testing) {
        cpu_set_t set;
        CPU_ZERO(&set); CPU_SET(0,&set);
        if (sched_setaffinity(0,sizeof set,&set)) return 2;
        led("trigger","heartbeat");
    }
    signal(SIGPIPE,SIG_IGN);
    FILE *f=fopen("web.verifier","rb");
    if (!f || fread(initial,1,48,f)!=48) return 2;
    fclose(f);
    ctx=SSL_CTX_new(TLS_server_method());
    if (!ctx || !SSL_CTX_set_min_proto_version(ctx,TLS1_2_VERSION) ||
        !SSL_CTX_use_certificate_file(ctx,"tls.crt",SSL_FILETYPE_PEM) ||
        !SSL_CTX_use_PrivateKey_file(ctx,"tls.key",SSL_FILETYPE_PEM) ||
        !SSL_CTX_check_private_key(ctx)) return 2;
    SSL_CTX_set_options(ctx,SSL_OP_NO_RENEGOTIATION|SSL_OP_NO_COMPRESSION);
    struct pollfd fds[]={{listener(testing?18081:80),POLLIN,0},{listener(testing?18443:443),POLLIN,0}};
    for (;;) {
        if (poll(fds,2,250)<0 && errno!=EINTR) return 2;
        if (!pthread_mutex_trylock(&lock)) {
            if (blink && now()>=blink && led("trigger","heartbeat")) blink=0;
            pthread_mutex_unlock(&lock);
        }
        for (int i=0;i<2;i++) if (fds[i].revents&POLLIN) {
            int fd=accept4(fds[i].fd,NULL,NULL,SOCK_CLOEXEC);
            if (fd<0) continue;
            if (atomic_load(&workers)>=MAX_WORKERS) { close(fd); continue; }
            client *c=calloc(1,sizeof *c);
            if (!c) { close(fd); continue; }
            c->fd=fd;
            struct sockaddr_in local;
            socklen_t sl=sizeof local;
            if (getsockname(fd,(void *)&local,&sl) || !inet_ntop(AF_INET,&local.sin_addr,c->ip,16) ||
                (i && !(c->tls=SSL_new(ctx)))) { close(fd); free(c); continue; }
            pthread_t t;
            atomic_fetch_add(&workers,1);
            if (pthread_create(&t,NULL,worker,c)) {
                atomic_fetch_sub(&workers,1);
                SSL_free(c->tls); close(fd); free(c);
            } else pthread_detach(t);
        }
    }
}
