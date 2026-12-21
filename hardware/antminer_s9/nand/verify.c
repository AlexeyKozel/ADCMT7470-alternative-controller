// Signed envelope = 384-byte RSA signature, 128-byte ASCII header, padded payload.
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <stdio.h>
#include <string.h>
int main(int argc,char **argv) {
    if(argc!=2) return 1;
    FILE *f=fopen(argv[1],"rb"),*p=fopen("/etc/signing.pub","r");
    unsigned char sig[384],buf[65536],header[128];
    if(!p||!f||fread(sig,1,sizeof sig,f)!=sizeof sig||fread(header,1,128,f)!=128) return 2;
    EVP_PKEY *key=PEM_read_PUBKEY(p,NULL,NULL,NULL);
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!key||!ctx||EVP_DigestVerifyInit(ctx,NULL,EVP_sha256(),NULL,key)!=1 ||
       EVP_DigestVerifyUpdate(ctx,header,sizeof header)!=1)return 3;
    size_t n;
    while((n=fread(buf,1,sizeof buf,f))!=0) if(EVP_DigestVerifyUpdate(ctx,buf,n)!=1)return 4;
    if(ferror(f)||EVP_DigestVerifyFinal(ctx,sig,sizeof sig)!=1)return 5;
    return fwrite(header,1,sizeof header,stdout)!=sizeof header;
}
