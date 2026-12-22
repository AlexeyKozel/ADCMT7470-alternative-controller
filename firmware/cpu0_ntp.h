// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef ADC7470_CPU0_NTP_H
#define ADC7470_CPU0_NTP_H
#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint64_t ns, uncertainty_ns;
    unsigned revision;
} utc_tag;

typedef struct {
    uint64_t offset, reference, error;
    unsigned revision, valid;
} ntp_binding;

typedef struct {
    int fd;
    unsigned port, loopback;
    uint32_t ip;
    char name[2][64];
    unsigned selected, failures, wide;
    uint32_t address[2];
    uint64_t resolved[2], blocked[2];
    struct ntp_lookup *lookup;
    const char *lan_status; // non-NULL only until the first IPv4 profile
    uint64_t next, sent, rtt_ns;
    ntp_binding current, previous;
    unsigned char cookie[8];
} ntp_client;

uint64_t ntp_mono(void);
void ntp_init(ntp_client *, int host);
int ntp_set(ntp_client *,const char *server);
void ntp_list(const ntp_client *,char out[128]);
int ntp_valid(const ntp_client *,const char *servers);
uint64_t ntp_ttl(const ntp_client *);
int ntp_step(ntp_client *);
void ntp_close(ntp_client *);
int ntp_accept(ntp_client *, const unsigned char *, size_t, uint64_t);
utc_tag ntp_tag(const ntp_client *, uint64_t end, uint64_t uncertainty);
#endif
