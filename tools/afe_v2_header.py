"""Generate the low-level C11 register contract, independent of external archives."""
import argparse
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
RTL = ROOT/"rtl/afe_link"
HEADER = ROOT/"firmware/afe_link_v2.h"

REGISTERS = {
    0x00:"ID", 0x04:"VERSION", 0x08:"CTRL", 0x0C:"STATUS", 0x10:"FAULT",
    0x14:"CMD", 0x18:"LEVELS", 0x1C:"HZ", 0x20:"ADDT_DL", 0x24:"STDT_DL",
    0x28:"RELAY_HOLD", 0x2C:"RELAY_STEP", 0x30:"TIME_LO", 0x34:"TIME_HI",
    0x40:"EVT0", 0x44:"EVT1", 0x48:"EVT2", 0x4C:"EVT3", 0x50:"POP",
    0x60:"ADDT_COUNT", 0x64:"STDT_COUNT", 0x68:"RX_COUNTS", 0x6C:"DROP_COUNT",
    0x70:"WD_LIMIT", 0x74:"WD_KICK", 0x78:"WD_LEFT", 0x7C:"WD_STATUS",
    0x80:"SEQ_CTRL", 0x84:"SEQ_PHASE", 0x88:"SEQ_GAP", 0x8C:"SEQ_MIN",
    0x90:"GP0_CAP", 0x94:"GP0_ACK",
    0x98:"DMA_CTRL", 0x9C:"DMA_RECEIPT", 0xA0:"DMA_CAP",
    0x100:"TR_MODE", 0x104:"ARM_COUNT", 0x108:"TRIG_COUNT", 0x10C:"TIME_HIGH_BYTES",
    0x110:"ARM_DELAY", 0x114:"TRIG_DELAY", 0x118:"ARM_PERIOD", 0x11C:"TRIG_PERIOD",
    0x120:"EXT_FILTER", 0x124:"LINE_FILTER", 0x128:"TR_ACTION", 0x12C:"ARM_PLAN",
    0x130:"TR_EPOCH", 0x134:"TR_SERIAL", 0x138:"TR_RESULT", 0x13C:"TR_FLAGS",
    0x140:"SOURCE_TIME_LO", 0x144:"SOURCE_TIME_HI",
    0x148:"LOG_LEVEL", 0x14C:"LOG_DROPS", 0x150:"LOG_FLAGS", 0x154:"LOG_ID",
    0x158:"LOG_EPOCH", 0x15C:"LOG_SERIAL", 0x160:"LOG_LO", 0x164:"LOG_HI", 0x168:"LOG_POP",
}


def check_relay_writes(top):
    # Independent CE outside the general AXI write case. Check both the
    # address pair and the polarity of bit 2 selecting the two destinations.
    code = " ".join(re.sub(r"//[^\n]*", "", top).split())
    if not all(term in code for term in (
            "wire relay_cfg_write = awaddr_q == 12'h028 || awaddr_q == 12'h02c;",
            "wire relay_apply = wr_commit && relay_cfg_write && w_full_q && !locked && relay_cfg_idle;",
            "if (relay_apply) begin if (awaddr_q[2]) relay_step <= wdata_q; else relay_hold <= wdata_q; end")):
        raise ValueError("relay write decode changed")


def check_deadline_writes(top):
    code = " ".join(re.sub(r"//[^\n]*", "", top).split())
    if "wire deadline_apply = wr_commit && w_full_q && !locked;" not in code:
        raise ValueError("deadline write qualification changed")
    for rx, addr in (("addt", 0x20), ("stdt", 0x24)):
        decode = f"wire {rx}_apply = deadline_apply && awaddr_q == 12'h{addr:03x};"
        write = f"if ({rx}_apply) {rx}_deadline <= wdata_q;"
        if decode not in code or write not in code or code.count(f"{rx}_deadline <= wdata_q;") != 1:
            raise ValueError(rx+" deadline write decode changed")


def header():
    top = (RTL/"afe_link.v").read_text(encoding="utf-8")
    core = (RTL/"afe_link_core.v").read_text(encoding="utf-8")
    found = {int(i,16)*4 for i in re.findall(r"10'h([0-9A-F]+): (?:begin )?s_axi_rdata",top)}
    port = (RTL/"trigger_port.v").read_text(encoding="utf-8")
    for addr in re.findall(r"^ +([0-9]+): rd=",port,re.M):
        found.add(0x100+4*int(addr))
    if not all(term in top for term in (
            "aw_trig_q <= s_axi_awaddr[10:7]==4'd2 && s_axi_awaddr[1:0]==0",
            "aw_action_q <= s_axi_awaddr[10:0]==11'h128",
            "aw_ctrl_q <= s_axi_awaddr[10:0]==11'h008",
            "s_axi_araddr[11:7]==5'd2")):
        raise ValueError("trigger port base changed")
    if found != set(REGISTERS)-{0x14,0x50,0x74,0x84,0x138,0x168}:
        raise ValueError("read offsets changed")
    check_relay_writes(top)
    check_deadline_writes(top)
    for addr in (8,0x14,0x50,0x88,0x8c):
        if f"10'h{addr//4:02X}:" not in top.split("case (awaddr_q[11:2])")[1].split("endcase")[0]:
            raise ValueError("write offset changed")
    for signal, addr in (("seq_ctrl",0x80),("seq_phase",0x84),("seq_timing",0x88),
                         ("seq_min_write",0x8c)):
        if f"{signal} = awaddr_q==12'h{addr:03x}" not in top:
            raise ValueError("sequencer offset changed")
    if ("26: eligible=log_level!=0 && op[1]" not in port or
            "assign ok = eligible && !kill;" not in port or ".pop(apply && wa==26)" not in port):
        raise ValueError("journal POP changed")
    values = {"REG_"+k:v for v,k in REGISTERS.items()}
    for key,pattern in (("ID",r"ID_VALUE\s*= 32'h([0-9A-F_]+)"),
                        ("VERSION",r"VERSION\s*= 32'h([0-9A-F_]+)"),
                        ("WD_KEY",r"w_key_q <= s_axi_wdata==32'h([0-9A-F_]+)")):
        values[key] = int(re.search(pattern,top)[1],16)
    for name,base,value in re.findall(r"\b((?:OP|EV|F)_\w+)\s*=\s*\d+'([hd])([0-9A-Fa-f]+)",core):
        values[name] = int(value,16 if base=="h" else 10)
    values.update(ENABLE=1,ABORT=2,FAULT_CLR=4,DESYNC_CLR=8,EVT_FLUSH=16,
                  SEQ_START=1<<31,SEQ_BUSY=1,SEQ_DONE=2,SEQ_FAILED=4,SEQ_MAX=24,
                  TR_IMM=0,TR_TIM=1,TR_BUS=2,TR_MAN=3,TR_EXT=4,TR_LINE=5,
                  TR_CONT=64,TR_SGL=128,TR_LONG=256,TR_POS=1<<16,TR_NEG=1<<17,
                  TR_LOAD=1,TR_INIT=2,TR_BUS_EVENT=3,TR_MAN_EVENT=4,TR_RESUME=5,TR_STOP=6,TR_INIT_PS=7,
                  TR_RETRY=1<<31,TR_ARMED=16,TR_OWNED=32,TR_PENDING=64,
                  TR_CONFIGURED=128,TR_READY=256,TR_COMPLETE_PIN=512,
                  LOG_ARM=1<<12,LOG_TRIG=1<<13,LOG_START=1<<14,LOG_STRETCH=1<<15,
                  LOG_FIRE=1<<16,LOG_RETRY=1<<17,LOG_DONE=1<<18,LOG_COMPLETE=1<<19,
                  LOG_OVERLAP=1<<20,LOG_CANCEL=1<<21,LOG_LOAD=1<<22,LOG_INIT=1<<23,
                  LOG_RESUME=1<<24,LOG_PLAN=1<<25,LOG_STOP=1<<26,
                  WD_ARMED=1,WD_EXPIRED=2,WD_TAIL=4,SAFE_REQ=8,
                  DESYNC=1<<10,HALTED=1<<15,WAIT_ADDT=1<<24,WAIT_STDT=1<<25)
    body = "".join(f"#define AFL2_{name} UINT32_C(0x{value:08X})\n" for name,value in values.items())
    # The kernel build copies this header on its own. Keep the notice with it.
    license_text = (ROOT / "LICENSES/MIT.txt").read_text(encoding="ascii").strip()
    return """/* SPDX-License-Identifier: MIT */
/*
""" + license_text + """
*/
// Generated by tools/afe_v2_header.py. Byte offsets, aligned 32-bit access.
#ifndef ADC7470_AFE_LINK_V2_H
#define ADC7470_AFE_LINK_V2_H
#ifdef __KERNEL__
#include <linux/types.h>
#ifndef UINT32_C
#define UINT32_C(v) v##U
#endif
#else
#include <stdint.h>
#endif
""" + body + """
typedef struct {
    uint32_t type_flags_seq, data, time_lo, time_hi;
} afl2_event;
_Static_assert(sizeof(afl2_event) == 16, "invalid event size");

static inline int afl2_phase(uint32_t pin, uint32_t gain, uint32_t settle, uint32_t *word)
{
    if (!word || settle > UINT32_C(0xFFFFFF) ||
        (gain != 1 && gain != 2 && gain != 4) ||
        (!(pin == 1 && gain == 4) && pin != 4 && pin != 5 && pin != 7 && pin != 8 && pin != 9 && pin != 11)) return 0;
    *word = (settle << 8) | (gain << 4) | pin;
    return 1;
}

static inline int afl2_start(uint32_t tag, uint32_t count, uint32_t *word)
{
    if (!word || !tag || tag > 65535u || !count || count > AFL2_SEQ_MAX) return 0;
    *word = AFL2_SEQ_START | (count << 16) | tag;
    return 1;
}

// Input is in ticks from REG_HZ. Zero is not the short-reset default here.
static inline int afl2_long_reset(uint32_t ticks, uint32_t *cmd)
{
    if (!cmd || !ticks || ticks > UINT32_C(0x0FFFFFFF)) return 0;
    *cmd = (AFL2_OP_LONG_RESET << 28) | ticks;
    return 1;
}
#endif
"""


if __name__=="__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--write",action="store_true")
    args = parser.parse_args()
    if args.write:
        HEADER.write_text(header(),encoding="utf-8",newline="\n")
    if HEADER.read_text(encoding="utf-8")!=header():
        raise SystemExit("stale header")
    print("OK",HEADER.name)
