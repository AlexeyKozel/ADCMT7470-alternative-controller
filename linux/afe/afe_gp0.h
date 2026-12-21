/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef ADC7470_GP0_UAPI
#define ADC7470_GP0_UAPI
#include <linux/ioctl.h>
#include <linux/types.h>

/* Native little endian, no pointers or compiler-dependent padding. */
#define AFE_CAP 0x47503001U
#define AFE_MAX 64
struct afe_op { __u32 offset, value, write; };
struct afe_batch {
    __u32 count, done;
    __s32 error;
    struct afe_op op[AFE_MAX];
};
struct afe_fetch {
    __u32 capacity, limit, events, records;
    __s32 error;
    __u32 levels, log_level, drops, log_drops, status, fault, report, action;
    __u32 evt[32][4], log[16][6];
};
struct afe_packet {
    __u32 count, receipt, slot;
    __u32 sample[24][8];
};
#define AFE_DMA_BEGIN _IOW('Z', 0x74, __u32)
#define AFE_DMA_TAKE _IOR('Z', 0x75, struct afe_packet)
#define AFE_DMA_CANCEL _IO('Z', 0x76)
#define AFE_RESTART _IO('Z', 0x77)
#define AFE_IO _IOWR('Z', 0x70, struct afe_batch)
#define AFE_FETCH _IOWR('Z', 0x71, struct afe_fetch)
#define AFE_CONSUME _IO('Z', 0x72)
#define AFE_REARM _IO('Z', 0x73)
#endif
