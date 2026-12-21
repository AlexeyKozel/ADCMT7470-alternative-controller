// ADCMT7470 adaptation from V7-49_Evo_Claude b4401b8a, hw/rtl/z_gpib.v
// 7470 device-only candidate, 50 MHz. See docs/gpib-pl.md for limits.
// GET tokens share the byte FIFO. Device Clear cancels pending TX independently.
// IFC resets addressing without consuming pending program data.
//   - status byte and service request: STB[6] written by the CPU is MSS. IEEE 488.2-1992
//     11.3.3 Set rsv state diagram (SRIS/SRWS/SRAS) feeds the 488.1 SR function
//     (NPRS/SRQS/APRS): reqt is a held message, set by an STB write with [8] (a new reason
//     for service, decided by the CPU from *SRE) or by the rising edge of MSS, cleared only
//     in SRWS or when MSS is false (11.3.3.1), so a reason raised while a request is pending
//     (SRAS) or being polled is not lost; reqf = MSS false (STB[8] with MSS = 0 is ignored:
//     no reason for service without MSS). A new reason during a serial poll waits in SRWS
//     and requests service after the poll; rsv is withdrawn on entry to APRS. SRQ = SRQS only (passive false in SPAS, 488.1 2.7.3); RQS in the poll
//     byte = APRS. The poll byte is latched before DAV, so STB writes during a poll cannot
//     change DIO while DAV is asserted;
//   - AH leaves the ready state when ATN goes false and the RX FIFO is full (488.1-1987
//     2.4.3.3: ACRS -> ANRS when ATN and rdy are false), so a byte offered right after the
//     commands waits instead of overwriting the FIFO;
//   - T1 programmable; W1C events; interrupt enables per event and per FIFO level.
// Interface functions: SH1, AH1, T6, L4, SR1, RL1, DC1, DT1, PP0, C0.
// Pins: active-low bus signals on the FPGA side of SN75160B/SN75162B, split into _i/_o for
// IOBUFs: oe_tx for DIO/DAV, oe_eoi for EOI, oe_hs for NRFD/NDAC.
// Registers (32-bit words, byte offset = 4*index):
//   0 ID      R   5A470005h ("ZG", v5: safe CTRL and turn-around, v4: ordered GET, SC, clear epoch; v3: + rtl pulse, rem/srq outputs for the LCD;
//                 version 2: 488.2 Set rsv, STB[8] reqt, AH 2.4.3.3)
//   1 CTRL    RW  [0] en [1] eos_en [15:8] eos byte;
//                 write-only pulses: [16] flush RX [17] flush TX [18] clear STATUS[12] (unsafe CTRL/ADDR rejected)
//                 [19] rtl: return to local (RL1), ignored in lockout (LLO) - front-panel key
//   2 STATUS  R   [0] LADS [1] TADS [2] SPMS [3] REMS [4] LLO [5] ATN [6] REN [7] IFC
//                 [8] clear hold (TX writes blocked) [9] talker with TX FIFO empty
//                 [10] SRQ asserted (SRQS) [11] source handshake busy
//   3 EVENTS  R/W1C [0] DCL [1] SDC [2] GET [3] IFC [4] serial poll done [5] addressed to
//                 talk [6] last TX byte sent [7] TX write dropped (FIFO full or clear hold)
//   4 IRQ_EN  RW  [7:0] events, [8] complete message in RX FIFO, [9] RX FIFO half full,
//                 [10] TX FIFO below half
//   5 RXDATA  R   pop: [31] valid [11] GET [10] first byte after a clear [9] EOI [8] end [7:0] byte
//   6 RXCOUNT R   [15:0] bytes [31:16] complete messages
//   7 TXDATA  W   [7:0] byte [8] last (EOI)
//   8 TXCOUNT R   [15:0] bytes (incl. the byte in transfer) [31:16] free
//   9 STB     RW  [7:0] status byte, [6] = MSS; W [8] reqt: new reason for service (pulse)
//  10 SPOLL   R   [7:0] last serial poll byte sent [8] service requested (SRQS or APRS)
//  11 ADDR    RW  [4:0] menu address [5] valid; R: [12:8] switches [13] talk only [20:16] used
//  12 T1      RW  [15:0] DAV delay after data valid, clk (reset T1_RESET)
//  13 CLEAR   R epoch, W acknowledge the matching epoch
module z_gpib #(
    parameter        RX_AW = 9,                 // RX FIFO 2^RX_AW entries
    parameter        TX_AW = 9,                 // TX FIFO 2^TX_AW entries
    parameter [15:0] T1_RESET = 16'd105,        // 2.1 us at 50 MHz
    parameter integer FILT_HS  = 3,             // glitch filter, clk: DAV NRFD NDAC EOI
    parameter integer FILT_SLOW = 25            // glitch filter, clk: IFC REN (IFC >= 100 us, T8)
) (
    input  wire        clk,
    input  wire        rst_n,
    // register bus (axil_slave.v)
    input  wire        wr,
    input  wire [3:0]  wr_addr,
    input  wire [31:0] wr_data,
    input  wire        rd,
    input  wire [3:0]  rd_addr,
    output reg  [31:0] rd_data,
    // A5 switches
    input  wire [4:0]  my_addr,
    input  wire        talk_only,
    // SN75160B / SN75162B, FPGA side, active low
    input  wire [7:0]  dio_n_i,
    output wire [7:0]  dio_n_o,
    input  wire        atn_n,
    input  wire        ifc_n,
    input  wire        ren_n,
    input  wire        eoi_n_i,
    output wire        eoi_n_o,
    input  wire        dav_n_i,
    output wire        dav_n_o,
    input  wire        nrfd_n_i,
    output wire        nrfd_n_o,
    input  wire        ndac_n_i,
    output wire        ndac_n_o,
    output wire        srq_n,
    output wire        rem_o,
    output wire        srq_o,
    output wire        te, oe_tx, oe_eoi, oe_hs,
    output wire        pe,
    output wire        dc, sc,
    output wire        irq,
    output wire        get_o             // one clk: GET addressed to this listener (diagnostic only)
);
    localparam RXD = 1 << RX_AW, TXD = 1 << TX_AW;

    // ---------------- input synchronisation (true = asserted) ----------------
    (* ASYNC_REG = "TRUE" *) reg [1:0] atn_sy, ifc_sy, ren_sy, dav_sy, nrfd_sy, ndac_sy, eoi_sy;
    // DIO goes through the same 2 FF as DAV: the talker holds DIO for T1 (>= 2 us, 488.1) before
    // DAV, so dio_sy[1] is settled data whenever dav is seen; A5 switches: static, synchronised
    // so that a switch moved during operation cannot upset the AH/SH state machines
    (* ASYNC_REG = "TRUE" *) reg [7:0] dio_sy0, dio_sy1;
    (* ASYNC_REG = "TRUE" *) reg [5:0] sw_sy0, sw_sy1;
    always @(posedge clk or negedge rst_n)
        if (!rst_n) begin dio_sy0 <= 8'd0; dio_sy1 <= 8'd0; sw_sy0 <= 6'd0; sw_sy1 <= 6'd0; end
        else begin
            dio_sy0 <= ~dio_n_i; dio_sy1 <= dio_sy0;
            sw_sy0 <= {talk_only, my_addr}; sw_sy1 <= sw_sy0;
        end
    wire [4:0] sw_addr = sw_sy1[4:0];
    wire       sw_ton  = sw_sy1[5];
    always @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            atn_sy <= 0; ifc_sy <= 0; ren_sy <= 0; dav_sy <= 0; nrfd_sy <= 0; ndac_sy <= 0; eoi_sy <= 0;
        end else begin
            atn_sy  <= {atn_sy[0],  ~atn_n};
            ifc_sy  <= {ifc_sy[0],  ~ifc_n};
            ren_sy  <= {ren_sy[0],  ~ren_n};
            dav_sy  <= {dav_sy[0],  ~dav_n_i};
            nrfd_sy <= {nrfd_sy[0], ~nrfd_n_i};
            ndac_sy <= {ndac_sy[0], ~ndac_n_i};
            eoi_sy  <= {eoi_sy[0],  ~eoi_n_i};
        end
    // line glitch filter: a synchronised line takes a new level only after keeping it FILT_*
    // clk (ringing and crosstalk on long cables). Budget 488.1-1987 t2 = 200 ns from ATN to the
    // AH/SH response: 2 (sync) + FILT_HS + 1..2 clk = 120..140 ns at 50 MHz with FILT_HS = 3.
    wire atn, ifc, ren, dav, nrfd, ndac, eoi;
    z_gpib_filt #(.N(FILT_HS))   f_atn  (.clk(clk), .rst_n(rst_n), .d(atn_sy[1]),  .q(atn));
    z_gpib_filt #(.N(FILT_HS))   f_dav  (.clk(clk), .rst_n(rst_n), .d(dav_sy[1]),  .q(dav));
    z_gpib_filt #(.N(FILT_HS))   f_nrfd (.clk(clk), .rst_n(rst_n), .d(nrfd_sy[1]), .q(nrfd));
    z_gpib_filt #(.N(FILT_HS))   f_ndac (.clk(clk), .rst_n(rst_n), .d(ndac_sy[1]), .q(ndac));
    z_gpib_filt #(.N(FILT_HS))   f_eoi  (.clk(clk), .rst_n(rst_n), .d(eoi_sy[1]),  .q(eoi));
    z_gpib_filt #(.N(FILT_SLOW)) f_ifc  (.clk(clk), .rst_n(rst_n), .d(ifc_sy[1]),  .q(ifc));
    z_gpib_filt #(.N(FILT_SLOW)) f_ren  (.clk(clk), .rst_n(rst_n), .d(ren_sy[1]),  .q(ren));
    wire [7:0] dio_in = dio_sy1;               // synchronised, aligned with dav

    // ---------------- registers ----------------
    localparam [15:0] T1_MIN = 105;
    reg        rejected;
    reg        en, eos_en, clr_hold, rx_mark;
    reg  [7:0] eos;
    reg  [7:0] ev, irq_en_lo;
    reg  [2:0] irq_en_hi;
    reg  [7:0] stb, spoll_last;
    reg        mss_d, reqt;                    // reqt: held local message (488.2 11.3.3.1)
    reg  [1:0] srs, sr;                        // Set rsv (488.2) and SR (488.1) states
    reg  [5:0] addr_reg;
    reg [15:0] t1_clks;
    wire [4:0] addr_eff = addr_reg[5] ? addr_reg[4:0] : sw_addr;

    reg        lads, tads, spms, rems, llo;
    wire       talker   = en & (tads | sw_ton);
    wire       listener = en & lads;

    wire w_ctrl   = wr && wr_addr == 4'd1;

    reg [31:0] clear_epoch;
    wire clr_ack = wr && wr_addr==13 && wr_data==clear_epoch;


    // ---------------- RX FIFO ----------------
    reg  [11:0]     rx_mem [0:RXD-1];
    reg  [RX_AW-1:0] rx_wp, rx_rp;
    reg  [RX_AW:0]  rx_cnt;
    reg  [15:0]     rx_msgs;
    wire [11:0]     rx_head = rx_mem[rx_rp];
    wire            rx_full = rx_cnt == RXD;
    wire            rx_pop  = rd && rd_addr == 4'd5 && rx_cnt != 0;

    // ---------------- TX FIFO ----------------
    reg  [8:0]      tx_mem [0:TXD-1];
    reg  [TX_AW-1:0] tx_wp, tx_rp;
    reg  [TX_AW:0]  tx_cnt;
    wire [8:0]      tx_head = tx_mem[tx_rp];
    wire            tx_wr   = wr && wr_addr == 4'd7;
    wire            tx_push = tx_wr && !clr_hold && tx_cnt != TXD;
    wire [TX_AW:0]  tx_free = TXD - tx_cnt;

    // ---------------- acceptor handshake AH1 ----------------
    localparam A_IDLE=0, A_NRDY=1, A_RDY=2, A_ACDS=3, A_ACC=4, A_HOLD=5;
    // A_NRDY and A_RDY differ only in bits 0 and 1. Keep this encoding
    // so the falling-edge direction qualifier cannot reach D[2].
    (* FSM_ENCODING = "none" *) reg [2:0] ah;
    reg       ah_nrfd, ah_ndac;                // 1 = assert line
    wire      ah_active = en & (atn | (listener & ~talker & ~ifc));
    wire      ready_for = atn | ~rx_full;      // rdy: commands are decoded at once
    wire [6:0] cmd    = dio_in[6:0];
    // IEEE 488.1: addresses 0..30; 31 would make MLA = UNL (3Fh) and MTA = UNT (5Fh): never addressed (review CR-06)
    wire      addr_ok = (addr_eff != 5'd31);
    wire      is_mla  = addr_ok & (cmd == {2'b01, addr_eff});
    wire      is_mta  = addr_ok & (cmd == {2'b10, addr_eff});
    wire      is_unl  = (cmd == 7'h3F);
    wire      is_ota  = (cmd[6:5] == 2'b10) & (~addr_ok | (cmd[4:0] != addr_eff));   // includes UNT 5Fh
    wire      get_wait = atn && dav && lads && cmd==7'h08 && rx_full;
    wire      accept  = ah_active && ah == A_RDY && dav && ready_for && !get_wait;
    // Compute the next state with the bus turnaround still pending.
    // The final direction check is live on this edge, never delayed.
    (* KEEP = "TRUE" *) wire ah_ready_pre;
    assign ah_ready_pre = ah_active && ah==A_NRDY && !dav && ready_for;
    wire ah_enter_ready = ah_ready_pre && oe_hs;
    // Compute the registered NRFD value assuming turnaround is still pending.
    // GET with a full FIFO is covered by DAV. Only release in A_NRDY
    // needs live permission from the falling-edge direction registers.
    (* KEEP = "TRUE" *) wire nrfd_pre;
    assign nrfd_pre = ah_active && (ah_nrfd || ah==A_IDLE ||
                                  (ah==A_RDY && (dav || !ready_for)));
    (* KEEP = "TRUE" *) reg [2:0] ah_base;
    always @* begin
        ah_base = ah;
        if (!ah_active) ah_base = A_IDLE;
        else case (ah)
            A_IDLE: ah_base = A_NRDY;
            A_RDY:  if (!ready_for) ah_base = A_NRDY;
                    else if (accept) ah_base = A_ACDS;
            A_ACDS: ah_base = A_HOLD;
            A_HOLD: ah_base = A_ACC;
            A_ACC:  if (!dav) ah_base = A_NRDY;
            default: ; // A_NRDY holds until ah_enter_ready.
        endcase
    end
    wire [2:0] ah_next = {ah_base[2], ah_enter_ready ? A_RDY[1:0] : ah_base[1:0]};
    wire      acc_cmd = accept && atn;
    wire      acc_dat = accept && !atn;
    wire      c_dcl   = acc_cmd && cmd == 7'h14;
    wire      c_sdc   = acc_cmd && cmd == 7'h04 && lads;
    wire      dev_clr = c_dcl | c_sdc;
    assign    get_o   = acc_cmd && cmd == 7'h08 && lads;
    wire      rx_end  = acc_dat && (eoi | (eos_en & (dio_in == eos)));
    wire      rx_push = acc_dat | get_o;               // accept only in A_RDY with ready_for: room

    // ---------------- source handshake SH1 ----------------
    localparam S_IDLE=0, S_DLY=1, S_TRS=2, S_WNC=3, S_IWS=4;
    reg [2:0]  sh;
    reg [15:0] t1;
    reg        sh_dav;
    reg [7:0]  src_byte;
    reg        src_eoi, src_poll;
    wire       sh_active = talker & ~atn & ~ifc;
    wire       have_byte = spms | (tx_cnt != 0);
    wire       sh_done   = sh_active && sh == S_TRS && !ndac;    // all listeners accepted
    wire       tx_pop    = sh_done && !src_poll && tx_cnt != 0;
    // Refuse the entire unsafe software transaction. Device Clear is independent.
    wire rx_busy = accept || get_wait || ah==A_ACDS || ah==A_HOLD || ah==A_ACC;
    wire tx_busy = sh==S_DLY || sh==S_TRS;
    wire addr_write = wr && wr_addr==11;
    wire reject_ctrl = w_ctrl && (((!wr_data[0] || wr_data[16]) && rx_busy) ||
                                  ((!wr_data[0] || wr_data[17]) && tx_busy));
    wire reject_addr = addr_write && (rx_busy || tx_busy);
    wire ctrl_ok = w_ctrl && !reject_ctrl;
    wire rx_flush_sw = ctrl_ok && wr_data[16];
    wire tx_flush_sw = ctrl_ok && wr_data[17];
    wire rtl_sw = ctrl_ok && wr_data[19];
    wire drop_role = (ctrl_ok && !wr_data[0]) || (addr_write && !reject_addr);
    wire       tx_flush  = dev_clr | tx_flush_sw;
    wire       rx_flush  = dev_clr | rx_flush_sw;

    // The full-cycle decisions do not depend on the falling-edge pads.
    // Only the final load enable needs the live turnaround permission.
    wire sh_run = sh_active && !tx_flush && !drop_role;
    (* KEEP = "TRUE" *) wire tx_pre, t1_tick;
    assign tx_pre = sh_run && sh==S_IDLE && have_byte;
    assign t1_tick = sh_run && sh==S_DLY && t1!=0;
    wire tx_enter = tx_pre && oe_tx;
    // Select data by the old state. A simultaneous T1 write affects the
    // next byte. Hold the count on interruption, as in the original SH.
    always @(posedge clk or negedge rst_n)
        if (!rst_n) t1 <= 16'd0;
        else if (t1_tick || tx_enter)
            t1 <= sh==S_IDLE ? t1_clks : t1 - 16'd1;

    // ---------------- status byte ----------------
    localparam SRIS = 2'd0, SRWS = 2'd1, SRAS = 2'd2;       // 488.2 11.3.3.2
    localparam NPRS = 2'd0, SRQS = 2'd1, APRS = 2'd2;       // 488.1 2.7
    wire mss      = stb[6];
    wire mss_rise = mss & ~mss_d;
    wire reqt_set = (wr && wr_addr == 4'd9 && wr_data[8]) | mss_rise;
    wire reqf     = ~mss;
    wire rsv      = srs == SRAS;
    wire spas     = sh_active & spms;
    wire rqs      = sr != NPRS;                // RQS of a poll byte: APRS (SRQS -> APRS on SPAS)

    // ---------------- FIFO storage ----------------
    always @(posedge clk) if (rx_push && !rx_flush) rx_mem[rx_wp] <= {get_o, rx_mark, eoi & acc_dat, rx_end, dio_in};
    always @(posedge clk) if (tx_push && !tx_flush) tx_mem[tx_wp] <= wr_data[8:0];

    // ---------------- main sequential logic ----------------
    always @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            clear_epoch <= 0; en <= 1'b0; eos_en <= 1'b0; eos <= 8'h0A; clr_hold <= 1'b0; rx_mark <= 1'b0;
            ev <= 8'd0; irq_en_lo <= 8'd0; irq_en_hi <= 3'd0;
            stb <= 8'd0; spoll_last <= 8'd0; mss_d <= 1'b0; reqt <= 1'b0; srs <= SRIS; sr <= NPRS;
            addr_reg <= 6'd0; rejected <= 0; t1_clks <= T1_RESET < T1_MIN ? T1_MIN : T1_RESET;
            lads <= 1'b0; tads <= 1'b0; spms <= 1'b0; rems <= 1'b0; llo <= 1'b0;
            rx_wp <= 0; rx_rp <= 0; rx_cnt <= 0; rx_msgs <= 16'd0;
            tx_wp <= 0; tx_rp <= 0; tx_cnt <= 0;
            ah <= A_IDLE; ah_nrfd <= 1'b0; ah_ndac <= 1'b0;
            sh <= S_IDLE; sh_dav <= 1'b0; src_byte <= 8'd0; src_eoi <= 1'b0; src_poll <= 1'b0;
        end else begin
            // ---- CPU side ----
            if (wr) case (wr_addr)
                4'd1: if (!reject_ctrl) begin en <= wr_data[0]; eos_en <= wr_data[1]; eos <= wr_data[15:8]; end
                4'd3: ev <= ev & ~wr_data[7:0];                    // W1C (set below wins)
                4'd4: begin irq_en_lo <= wr_data[7:0]; irq_en_hi <= wr_data[10:8]; end
                4'd9: stb <= wr_data[7:0];
                4'd11: if (!reject_addr) addr_reg <= wr_data[5:0];
                4'd12: t1_clks <= wr_data[15:0] < T1_MIN ? T1_MIN : wr_data[15:0];
                default: ;
            endcase
            if (reject_ctrl || reject_addr) rejected <= 1;
            else if (ctrl_ok && wr_data[18]) rejected <= 0;
            if (clr_ack) clr_hold <= 1'b0;
            if (tx_wr && !tx_push) ev[7] <= 1'b1;                 // dropped write

            // ---- remote/local RL1 ----
            if (!ren) begin rems <= 1'b0; llo <= 1'b0; end
            else if (rtl_sw && !llo) rems <= 1'b0;       // local key; a later MLA wins

            // ---- acceptor ----
            ah <= ah_next;
            ah_nrfd <= nrfd_pre && !ah_enter_ready;
            if (!ah_active) begin
                ah_ndac <= 1'b0;
            end else case (ah)
                A_IDLE: ah_ndac <= 1'b1;
                A_RDY:  if (get_wait) begin
                            ah_ndac <= 1'b1;
                        end else if (ready_for && dav) begin
                            ah_ndac <= 1'b1;
                            if (atn) begin
                                if (is_mla) begin lads <= 1'b1; tads <= 0; if (ren && (!rtl_sw || llo)) rems <= 1'b1; end
                                if (is_unl) lads <= 1'b0;
                                if (is_mta) begin lads <= 0; tads <= 1'b1; if (!tads) ev[5] <= 1'b1; end
                                if (is_ota) tads <= 1'b0;
                                case (cmd)
                                    7'h14: ev[0] <= 1'b1;                    // DCL
                                    7'h04: if (lads) ev[1] <= 1'b1;          // SDC
                                    7'h08: if (lads) ev[2] <= 1'b1;          // GET
                                    7'h01: if (lads) rems <= 1'b0;           // GTL
                                    7'h11: if (ren) llo <= 1'b1;             // LLO (RL1: only with REN)
                                    7'h18: spms <= 1'b1;                     // SPE
                                    7'h19: spms <= 1'b0;                     // SPD
                                    default: ;
                                endcase
                            end
                        end
                // Capture once upon entry. Keep both handshake lines low for two
                // clocks before releasing NDAC, including on addressed commands.
                A_ACDS: ;
                A_HOLD: ah_ndac <= 0;
                A_ACC: if (!dav) ah_ndac <= 1'b1;
            endcase

            // ---- source ----
            if (tx_flush || drop_role) begin
                sh <= S_IDLE; sh_dav <= 0;
            end else if (!sh_active) begin
                // SIWS: withdraw DAV, keep the unacknowledged head for retry.
                sh <= (sh==S_TRS || sh==S_WNC) ? S_IWS : S_IDLE;
                sh_dav <= 0;
            end else case (sh)
                S_IWS: sh <= S_IDLE;
                S_IDLE: if (tx_enter) begin                       // latch: DIO fixed until done
                            sh <= S_DLY;
                            src_poll <= spms;
                            src_byte <= spms ? {stb[7], rqs, stb[5:0]} : tx_head[7:0];
                            src_eoi  <= spms ? 1'b0 : tx_head[8];
                        end
                S_DLY:  if (t1 == 16'd0 && !nrfd && ndac) begin sh <= S_TRS; sh_dav <= 1'b1; end
                S_TRS:  if (!ndac) begin
                            sh <= S_WNC; sh_dav <= 1'b0;
                            if (src_poll) begin ev[4] <= 1'b1; spoll_last <= src_byte; end
                            else if (src_eoi) ev[6] <= 1'b1;
                        end
                S_WNC:  sh <= S_IDLE;
            endcase

            // ---- RQS: rising edge of MSS sets, poll with RQS or MSS false clears ----
            mss_d <= mss;
            case (sr)                                              // 488.1 SR function
                NPRS: if (rsv && !spas) sr <= SRQS;
                SRQS: if (spas) sr <= APRS; else if (!rsv) sr <= NPRS;
                default: if (!rsv && !spas) sr <= NPRS;            // APRS
            endcase
            if (reqf || srs == SRWS) reqt <= 1'b0;                 // covered by the pending request
            else if (reqt_set) reqt <= 1'b1;
            if (reqf) srs <= SRIS;                                 // 488.2 Set rsv
            else case (srs)
                SRIS: if (reqt || reqt_set) srs <= SRWS;
                SRWS: if (sr != APRS) srs <= SRAS;
                default: if (sr == APRS) srs <= SRIS;              // SRAS: polled
            endcase

            // ---- RX FIFO ----
            if (rx_flush) begin
                rx_wp <= 0; rx_rp <= 0; rx_cnt <= 0; rx_msgs <= 16'd0;
            end else begin
                if (rx_push) rx_wp <= rx_wp + 1'b1;
                if (rx_pop)  rx_rp <= rx_rp + 1'b1;
                rx_cnt  <= rx_cnt + (rx_push ? 1'b1 : 1'b0) - (rx_pop ? 1'b1 : 1'b0);
                rx_msgs <= rx_msgs + ((rx_push && rx_end) ? 16'd1 : 16'd0)
                                   - ((rx_pop && rx_head[8]) ? 16'd1 : 16'd0);
            end
            if (rx_push && !rx_flush) rx_mark <= 1'b0;

            // ---- TX FIFO ----
            if (tx_flush) begin
                tx_wp <= 0; tx_rp <= 0; tx_cnt <= 0;
            end else begin
                if (tx_push) tx_wp <= tx_wp + 1'b1;
                if (tx_pop)  tx_rp <= tx_rp + 1'b1;
                tx_cnt <= tx_cnt + (tx_push ? 1'b1 : 1'b0) - (tx_pop ? 1'b1 : 1'b0);
            end

            // ---- device clear / interface clear (highest priority) ----
            if (dev_clr) begin clear_epoch <= clear_epoch+1'b1; clr_hold <= 1'b1; rx_mark <= 1'b1; end
            if (drop_role) begin lads <= 0; tads <= 0; spms <= 0; end
            if (ifc) begin
                lads <= 1'b0; tads <= 1'b0; spms <= 1'b0; ev[3] <= 1'b1;
            end
        end

    // ---------------- read mux ----------------
    always @(*) begin
        case (rd_addr)
            4'd0:  rd_data = 32'h5A470005;
            4'd1:  rd_data = {16'd0, eos, 6'd0, eos_en, en};
            4'd2:  rd_data = {19'd0, rejected, sh != S_IDLE, sr == SRQS, talker & ~atn & (tx_cnt == 0), clr_hold,
                              ifc, ren, atn, llo, rems, spms, tads, lads};
            4'd3:  rd_data = {24'd0, ev};
            4'd4:  rd_data = {21'd0, irq_en_hi, irq_en_lo};
            4'd5:  rd_data = (rx_cnt != 0) ? {1'b1, 19'd0, rx_head} : 32'd0;
            4'd6:  rd_data = {rx_msgs, {(15-RX_AW){1'b0}}, rx_cnt};
            4'd8:  rd_data = {{(15-TX_AW){1'b0}}, tx_free, {(15-TX_AW){1'b0}}, tx_cnt};
            4'd9:  rd_data = {24'd0, stb};
            4'd10: rd_data = {23'd0, rqs, spoll_last};
            4'd11: rd_data = {11'd0, addr_eff, 2'd0, sw_ton, sw_addr, 2'd0, addr_reg};
            4'd13: rd_data = clear_epoch;
            4'd12: rd_data = {16'd0, t1_clks};
            default: rd_data = 32'd0;
        endcase
    end
    assign irq = |(ev & irq_en_lo)
               | (irq_en_hi[0] & (rx_msgs != 16'd0))
               | (irq_en_hi[1] & (rx_cnt >= (RXD >> 1)))
               | (irq_en_hi[2] & (tx_cnt < (TXD >> 1)));

    // ---------------- outputs to transceivers ----------------
    wire drive_data = sh_active && (sh==S_DLY || sh==S_TRS || sh==S_WNC);
    gpib_turnaround pads(clk, rst_n, sh_active, atn_n, te, oe_tx, oe_eoi, oe_hs);
    assign pe       = 1'b1;
    assign dc       = 1'b1;
    assign sc       = ~dc;   // SN75162B in the SN75161B role, no System Controller
    assign dio_n_o  = drive_data ? ~src_byte : 8'hFF;
    assign dav_n_o  = ~sh_dav;
    assign eoi_n_o  = ~(drive_data & src_eoi);   // END with the data byte, before DAV (488.1 2.3.3: stable in SDYS)
    assign nrfd_n_o = ~ah_nrfd;
    assign ndac_n_o = ~ah_ndac;
    assign rem_o = rems;
    assign srq_o = en & (sr == SRQS);             // = the SRQ line as driven
    assign srq_n    = ~(en & (sr == SRQS));      // SRQ passive false in NPRS and APRS
endmodule

// Release terminal drivers half a clock before TE changes. Wait three clocks
// after TE before enabling the other group (55 ns terminal disable at 25 C).
// EOI also needs an independent fast release on physical ATN assertion.
module gpib_turnaround(input wire clk, rst_n, request_tx, atn_n,
                       output reg te, output wire oe_tx, oe_eoi, oe_hs);
    // PS releases reset on the rising edge. Confine the half-cycle
    // recovery path to this pair. IFC remains a bus event, never a reset.
    (* ASYNC_REG = "TRUE", SHREG_EXTRACT = "NO" *) reg [1:0] release_n;
    always @(negedge clk or negedge rst_n)
        if (!rst_n) release_n <= 2'b00;
        else release_n <= {release_n[0],1'b1};

    // Two falling edges in reset plus one idle shift preserve the original
    // three-edge HS guard. Subsequent TE changes still require three shifts.
    (* SHREG_EXTRACT = "NO" *) reg [2:0] history;
    always @(negedge clk or negedge release_n[1])
        if (!release_n[1]) begin te <= 0; history <= 3'b100; end
        else begin te <= request_tx; history <= {history[1:0],te}; end
    assign oe_tx = rst_n && request_tx && te && (&history);
    assign oe_hs = rst_n && !request_tx && !te && !(|history);
    assign oe_eoi = oe_tx && atn_n;
endmodule

// z_gpib_filt - glitch filter for one synchronised bus line: q follows d only after d has kept
// the new level for N consecutive clocks (N >= 1; N = 1 is a plain register). Reset level 0
// (line not asserted).
module z_gpib_filt #(parameter integer N = 3) (
    input  wire clk,
    input  wire rst_n,
    input  wire d,
    output reg  q
);
    reg [7:0] n;
    always @(posedge clk or negedge rst_n)
        if (!rst_n) begin q <= 1'b0; n <= 8'd0; end
        else if (d == q) n <= 8'd0;
        else if (n >= N - 1) begin q <= d; n <= 8'd0; end
        else n <= n + 8'd1;
endmodule
