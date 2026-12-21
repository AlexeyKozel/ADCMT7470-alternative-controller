

//












`timescale 1ns / 1ps
// ABI 2 adds opcode 9: ADRST, unsigned ticks in bits 27:0.
module afe_link_core #(
    parameter integer CLK_HZ = 50_000_000
) (
    input  wire        clk,
    input  wire        rst,

    input  wire        enable,
    input  wire        abort_p,
    input  wire        fault_clr_p,
    input  wire        desync_clr_p,
    input  wire        wd_fire,
    output reg         wd_tail,
    input  wire        safe_req,

    input  wire [31:0] seq_min,
    input  wire        seq_busy,
    output wire        rx_pending,
    input  wire [31:0] addt_deadline,
    input  wire [31:0] stdt_deadline,
    input  wire [31:0] relay_hold,
    input  wire [31:0] relay_step,

    input  wire        cmd_valid,
    input  wire [31:0] cmd_data,
    output reg         cmd_pop,
    output wire        stop_pending,
    output wire        cmd_flush,
    input  wire        cmd_ovf_p,

    output reg         evt_we,
    output reg  [31:0] evt_w0,         // {type[31:24], flags[23:16], seq[15:0]}
    output reg  [31:0] evt_w1,
    output reg  [63:0] evt_ts,
    input  wire        evt_full,

    output wire        cmdt_o,
    output reg         adtrg_n_o,
    output reg         adrst_n_o,
    input  wire        addt_i,
    input  wire        stdt_i,

    output reg  [63:0] now,
    output wire        early_rx,
    output wire [31:0] status,
    output reg  [7:0]  first_fault,
    output reg  [15:0] fault_bits,
    output reg  [31:0] cnt_addt,
    output reg  [31:0] cnt_stdt,
    output reg  [15:0] cnt_orphan,
    output reg  [15:0] cnt_rxerr,
    output reg  [15:0] cnt_drop
);

    localparam integer US        = CLK_HZ / 1_000_000;
    localparam integer T_MAX     = 15_000 * US;      // R-3
    localparam integer HOLD_MIN  = 10_500 * US;      // R-4
    localparam integer HOLD_MAX  = 14_000 * US;
    localparam integer GAP_MIN   = 4_000 * US;       // R-6
    localparam integer ADTRG_DEF = US / 2;
    localparam integer ADRST_DEF = (938 * US) / 100;

    localparam [3:0] OP_NOP = 4'h0, OP_CMDT = 4'h1, OP_ADTRG = 4'h2, OP_ADRST = 4'h3,
                     OP_WAIT = 4'h4, OP_MARK = 4'h5, OP_RELAY = 4'h6, OP_RELAY2 = 4'h7,
                     OP_WAITRX = 4'h8, OP_LONG_RESET = 4'h9, OP_PROBE = 4'ha;
    localparam [7:0] EV_CMDT = 8'h01, EV_ADTRG = 8'h02, EV_ADRST = 8'h03, EV_MARK = 8'h05,
                     EV_RELAY = 8'h06,
                     EV_ADDT = 8'h10, EV_ADDT_ERR = 8'h11, EV_ADDT_TMO = 8'h12, EV_ADDT_START = 8'h13,
                     EV_STDT = 8'h20, EV_STDT_ERR = 8'h21, EV_STDT_TMO = 8'h22,
                     EV_FAULT = 8'h30, EV_DESYNC_CLR = 8'h31;
    localparam [3:0] F_BAD_OP = 4'd1, F_RAW_PULSE = 4'd2, F_RELAY_WORD = 4'd3, F_RELAY_CFG = 4'd4,
                     F_RELAY_TMAX = 4'd5, F_DESYNC = 4'd6, F_WIN_BUSY = 4'd7, F_EVT_OVF = 4'd8,
                     F_CMD_OVF = 4'd9, F_SAFE_REQ = 4'd10, F_WATCHDOG = 4'd11;
    localparam integer NS = 5;

    always @(posedge clk) if (rst) now <= 64'd0; else now <= now + 64'd1;


    reg cfg_hold_ok, cfg_step_ok;
    always @(posedge clk) begin
        cfg_hold_ok <= (relay_hold >= HOLD_MIN) && (relay_hold <= HOLD_MAX);
        cfg_step_ok <= (relay_step != 32'd0) && ({1'b0, relay_step} + 33'd100 * US < {1'b0, relay_hold});
    end


    reg         tx_start;
    reg  [15:0] tx_word;
    wire        tx_busy, tx_done;
    afe_cmdt_tx #(.CLK_HZ(CLK_HZ)) u_tx (.clk(clk), .rst(rst), .start(tx_start), .word(tx_word),
        .busy(tx_busy), .done(tx_done), .line(cmdt_o));

    wire        a_start, a_done, a_ok, s_start, s_done, s_ok;
    wire [31:0] a_data, s_data;
    afe_dm_rx #(.CLK_HZ(CLK_HZ), .NCELLS(34), .FRAMED(1)) u_addt (.clk(clk), .rst(rst),
        .enable(enable), .line_async(addt_i), .start(a_start), .done(a_done), .ok(a_ok), .data(a_data));
    afe_dm_rx #(.CLK_HZ(CLK_HZ), .NCELLS(16), .FRAMED(0)) u_stdt (.clk(clk), .rst(rst),
        .enable(enable), .line_async(stdt_i), .start(s_start), .done(s_done), .ok(s_ok), .data(s_data));


    reg  [NS-1:0] sl_v;
    reg  [15:0]   sl_tf [0:NS-1];    // {type, flags}
    reg  [31:0]   sl_d  [0:NS-1];
    reg  [63:0]   sl_t  [0:NS-1];
    reg  [15:0]   seq;
    reg  [NS-1:0] sl_set;
    reg  [15:0]   nx_tf [0:NS-1];
    reg  [31:0]   nx_d  [0:NS-1];


    localparam [3:0] S_IDLE = 4'd0, S_FETCH = 4'd1, S_CMDT = 4'd2, S_PULSE = 4'd3, S_WAIT = 4'd4,
                     S_WAITRX = 4'd5, S_R_GET2 = 4'd6, S_R_GAP = 4'd7, S_R_W1 = 4'd8,
                     S_R_HOLD = 4'd9, S_R_W2 = 4'd10, S_R_REL = 4'd11, S_HALT = 4'd12, S_WD_OFF = 4'd13,
                     S_PROBE = 4'd14;
    reg  [3:0]  st;
    reg  [31:0] cur;
    reg  [31:0] tmr;
    reg  [15:0] r_w1, r_w2;
    reg         r_two, r_w2_sent;
    reg  [31:0] r_hold;
    reg  [1:0]  r_field, last_field;
    reg  [31:0] gap_cnt;
    reg         pulse_on;
    reg  [31:0] pulse_cnt;
    reg         tmax_hit;
    reg         stop_req;
    reg         halted;
    reg  [15:0] pend_mask;
    reg  [3:0]  pend_code;

    reg         aw, sw;
    reg  [31:0] aw_cnt, sw_cnt;
    reg         desync, rst_since_desync, first_after_rst;

    wire [3:0]  op  = cur[31:28];
    wire [3:0]  fl  = cur[27:24];
    wire [23:0] arg = cur[23:0];
    wire        revoke = abort_p || safe_req || wd_fire || !enable;
    wire        stopping = stop_req || revoke || halted;

    assign stop_pending = stop_req;
    assign cmd_flush = (st == S_IDLE || st == S_HALT) && stopping;

    function pulse_ok;
        input [15:0] w;
        begin
            pulse_ok = (w[15:8] == 8'h08) &&
                ((w[5:2] == 4'b0001) || (w[5:2] == 4'b0010) || (w[5:2] == 4'b0100) || (w[5:2] == 4'b1000));
        end
    endfunction

    wire [15:0] r_rel = (r_two ? r_w2 : r_w1) & 16'hFFC3;

    reg [31:0] guard_left;
    // Track nonzero in parallel: the cancel path must not reduce two 32-bit buses.
    reg guard_active;
    reg receiving;
    // Keep an unfinished frame visible across ABORT and ADRST.
    always @(posedge clk) begin
        if (rst || !enable || a_done) receiving <= 0;
        else if (a_start) receiving <= 1;
    end
    assign rx_pending = a_start || receiving || a_done || (|sl_v);
    assign early_rx = a_start && (!aw || guard_active);
    assign status = {16'd0, halted, tmax_hit, pulse_on, first_after_rst, rst_since_desync,
                     desync, sw, aw, (st != S_IDLE && st != S_HALT), enable, 2'd0, st};

    task ev;
        input integer slot;
        input [7:0] t;
        input [7:0] f;
        input [31:0] d;
        begin sl_set[slot] = 1'b1; nx_tf[slot] = {t, f}; nx_d[slot] = d; end
    endtask

    task raise;
        input [3:0] code;
        begin
            pend_mask = pend_mask | (16'd1 << code);
            if (pend_code == 4'd0) pend_code = code;
        end
    endtask

    integer i, wsel;
    always @(posedge clk) begin
        sl_set = {NS{1'b0}}; pend_mask = 16'd0; pend_code = 4'd0; wsel = -1;
        tx_start <= 1'b0; cmd_pop <= 1'b0; evt_we <= 1'b0;
        // Evaluate enqueue, replacement and overflow even on a reset edge.
        // Payload RAM/FF write enables depend only on the event and arbitration.
        begin : service_events

            if (guard_left!=0) guard_left <= guard_left - 1'b1;
            guard_active <= guard_left > 1;
            // Slot 4 is otherwise used only by DESYNC_CLR, forbidden during a block.
            if (((seq_busy && seq_min!=0) || st==S_PROBE) && a_start)
                ev(4, EV_ADDT_START, {7'd0,early_rx}, 32'd0);
            if (a_done) begin
                if (aw && !revoke) begin
                    aw <= 1'b0; first_after_rst <= 1'b0;
                    if (a_ok) begin
                        ev(1, EV_ADDT, {6'd0, first_after_rst, 1'b0}, a_data);
                        cnt_addt <= cnt_addt + 32'd1;
                    end else begin
                        ev(1, EV_ADDT_ERR, 8'd0, a_data); cnt_rxerr <= cnt_rxerr + 16'd1;
                        desync <= 1'b1; rst_since_desync <= 1'b0;
                    end
                end else begin
                    ev(1, a_ok ? EV_ADDT : EV_ADDT_ERR, 8'h01, a_data);
                    cnt_orphan <= cnt_orphan + 16'd1;
                end
            end else if (aw && !revoke) begin
                if (aw_cnt == 32'd0) begin
                    aw <= 1'b0; ev(1, EV_ADDT_TMO, 8'd0, 32'd0); desync <= 1'b1; rst_since_desync <= 1'b0;
                end else aw_cnt <= aw_cnt - 32'd1;
            end

            if (s_done) begin
                if (sw && !revoke) begin
                    sw <= 1'b0;
                    if (s_ok) begin ev(2, EV_STDT, 8'd0, s_data); cnt_stdt <= cnt_stdt + 32'd1; end
                    else begin
                        ev(2, EV_STDT_ERR, 8'd0, s_data); cnt_rxerr <= cnt_rxerr + 16'd1;
                        desync <= 1'b1; rst_since_desync <= 1'b0;
                    end
                end else begin
                    ev(2, s_ok ? EV_STDT : EV_STDT_ERR, 8'h01, s_data);
                    cnt_orphan <= cnt_orphan + 16'd1;
                end
            end else if (sw && !revoke) begin
                if (sw_cnt == 32'd0) begin
                    sw <= 1'b0; ev(2, EV_STDT_TMO, 8'd0, 32'd0); desync <= 1'b1; rst_since_desync <= 1'b0;
                end else sw_cnt <= sw_cnt - 32'd1;
            end

            if (gap_cnt != 32'd0 && !(st == S_R_REL && tx_done)) gap_cnt <= gap_cnt - 32'd1;


            if (pulse_on) begin
                if (pulse_cnt >= T_MAX - 1) begin
                    if (!tmax_hit) raise(F_RELAY_TMAX);
                    tmax_hit <= 1'b1;
                end else pulse_cnt <= pulse_cnt + 32'd1;
            end else pulse_cnt <= 32'd0;


            if (abort_p || !enable) stop_req <= 1'b1;
            if (wd_fire) begin wd_tail <= 1'b1; raise(F_WATCHDOG); end
            if (safe_req && !fault_bits[F_SAFE_REQ]) raise(F_SAFE_REQ);
            if (cmd_ovf_p) raise(F_CMD_OVF);
            if (st == S_IDLE && !stopping && desync_clr_p && desync && rst_since_desync) begin
                desync <= 1'b0; ev(4, EV_DESYNC_CLR, 8'd0, 32'd0);
            end


            case (st)
            S_IDLE: begin
                if (halted) st <= S_HALT;
                else if (stopping) stop_req <= 1'b0;
                else if (cmd_valid) begin cur <= cmd_data; cmd_pop <= 1'b1; st <= S_FETCH; end
            end
            S_FETCH: if (stopping) st <= S_IDLE; else begin
                st <= S_IDLE;
                case (op)
                OP_NOP: ;
                OP_CMDT: begin
                    if (arg[15:8] == 8'h08 && |arg[5:2]) raise(F_RAW_PULSE);
                    else if ((fl[0] || fl[1]) && desync) raise(F_DESYNC);
                    else if ((fl[0] && aw) || (fl[1] && sw)) raise(F_WIN_BUSY);
                    else begin tx_word <= arg[15:0]; tx_start <= 1'b1; st <= S_CMDT; end
                end
                OP_ADTRG: begin
                    if (desync) raise(F_DESYNC);
                    else if (aw) raise(F_WIN_BUSY);
                    else begin
                        guard_left <= seq_min==0 ? 0 : seq_min - 1'b1;
                        guard_active <= seq_min > 1;
                        adtrg_n_o <= 1'b0; st <= S_PULSE;
                        tmr <= (arg == 24'd0) ? ADTRG_DEF - 1 : {8'd0, arg} - 32'd1;
                        aw <= 1'b1; aw_cnt <= addt_deadline;
                        ev(0, EV_ADTRG, 8'd0, {8'd0, arg});
                    end
                end
                OP_LONG_RESET: if (cur[27:0]==0) raise(F_BAD_OP);
                else begin
                    adrst_n_o <= 1'b0; st <= S_PULSE;
                    tmr <= {4'd0,cur[27:0]} - 32'd1;
                    ev(0, EV_ADRST, {5'd0,1'b1,sw,aw}, {4'd0,cur[27:0]});
                    aw <= 1'b0; sw <= 1'b0; rst_since_desync <= 1'b1; first_after_rst <= 1'b1;
                end
                OP_ADRST: begin
                    adrst_n_o <= 1'b0; st <= S_PULSE;
                    tmr <= (arg == 24'd0) ? ADRST_DEF - 1 : {8'd0, arg} - 32'd1;
                    ev(0, EV_ADRST, {6'd0, sw, aw}, {8'd0, arg});
                    aw <= 1'b0; sw <= 1'b0; rst_since_desync <= 1'b1; first_after_rst <= 1'b1;
                end
                OP_WAIT:   begin tmr <= {8'd0, arg}; st <= S_WAIT; end
                OP_MARK:   ev(0, EV_MARK, 8'd0, {8'd0, arg});
                OP_WAITRX: st <= S_WAITRX;
                // Managed AZ may only disconnect P8. Other words are diagnostic.
                OP_PROBE: if ((seq_busy && arg[15:0]!=16'h1000) || !aw || sw || receiving || a_start || a_done ||
                    cur[27:16]!=0 || !(arg[15:0]==16'h1000 || arg[15:0]==16'h1080 ||
                    arg[15:0]==16'h1190 || arg[15:0]==16'h1191)) raise(F_BAD_OP);
                else begin tx_word<=arg[15:0]; st<=S_PROBE; end
                OP_RELAY: begin
                    if (!pulse_ok(arg[15:0])) raise(F_RELAY_WORD);
                    else if (!cfg_hold_ok || (fl[0] && !cfg_step_ok))
                        raise(F_RELAY_CFG);
                    else begin
                        r_w1 <= arg[15:0]; r_two <= fl[0]; r_w2_sent <= 1'b0;
                        r_field <= (|arg[3:2]) ? 2'd1 : 2'd2;
                        st <= fl[0] ? S_R_GET2 : S_R_GAP;
                    end
                end
                default: raise(F_BAD_OP);
                endcase
            end
            S_CMDT: if (tx_done) begin
                ev(0, EV_CMDT, {4'd0, fl}, {16'd0, tx_word});
                if (fl[0] && !stopping) begin aw <= 1'b1; aw_cnt <= addt_deadline; end
                if (fl[1] && !stopping) begin sw <= 1'b1; sw_cnt <= stdt_deadline; end
                st <= S_IDLE;
            end
            S_PULSE: if (tmr == 32'd0) begin adtrg_n_o <= 1'b1; adrst_n_o <= 1'b1; st <= S_IDLE; end
                     else tmr <= tmr - 32'd1;
            S_WAIT:   if (tmr == 32'd0 || stopping) st <= S_IDLE; else tmr <= tmr - 32'd1;
            S_WAITRX: if ((!aw && !sw) || stopping) st <= S_IDLE;
            S_PROBE: if (stopping || !aw || a_done || !aw_cnt) st<=S_IDLE;
                else if (a_start) begin
                    if (guard_active) raise(F_BAD_OP);
                    else begin tx_start<=1; st<=S_CMDT; end
                end

            S_R_GET2: begin
                if (stopping) st <= S_IDLE;
                else if (cmd_valid && !cmd_pop) begin
                    cmd_pop <= 1'b1;
                    if (cmd_data[31:28] != OP_RELAY2 || !pulse_ok(cmd_data[15:0]) ||
                        cmd_data[5:2] != r_w1[5:2]) begin raise(F_RELAY_WORD); st <= S_IDLE; end
                    else begin r_w2 <= cmd_data[15:0]; st <= S_R_GAP; end
                end
            end
            S_R_GAP: begin                                          // R-6
                if (stopping) st <= S_IDLE;
                else if (last_field == 2'd0 || last_field == r_field || gap_cnt == 32'd0) begin
                    tx_word <= r_w1; tx_start <= 1'b1; st <= S_R_W1;
                end
            end
            S_R_W1: if (tx_done) begin
                pulse_on <= 1'b1; r_hold <= 32'd0; st <= S_R_HOLD;
                ev(0, EV_CMDT, 8'h10, {16'd0, r_w1});
            end
            S_R_HOLD: begin
                r_hold <= r_hold + 32'd1;
                if (tmax_hit || r_hold >= relay_hold - 1) begin
                    if (!tx_busy && !tx_start) begin tx_word <= r_rel; tx_start <= 1'b1; st <= S_R_REL; end
                end else if (r_two && !r_w2_sent && r_hold >= relay_step - 1) begin
                    tx_word <= r_w2; tx_start <= 1'b1; r_w2_sent <= 1'b1; st <= S_R_W2;
                end
            end
            S_R_W2: begin
                r_hold <= r_hold + 32'd1;
                if (tx_done) begin ev(0, EV_CMDT, 8'h10, {16'd0, r_w2}); st <= S_R_HOLD; end
            end
            S_R_REL: if (tx_done) begin
                pulse_on <= 1'b0; last_field <= r_field; gap_cnt <= GAP_MIN; st <= S_IDLE;
                ev(0, EV_RELAY, {7'd0, tmax_hit}, {r_rel, r_w1});
            end
            // Wait for in-flight words, relay release and reset pulses before source OFF.
            S_WD_OFF: if (tx_done) begin
                ev(0, EV_CMDT, 8'h20, 32'h0C00);
                wd_tail <= 1'b0; st <= S_HALT;
            end
            S_HALT: if (wd_tail) begin
                tx_word <= 16'h0C00; tx_start <= 1'b1; st <= S_WD_OFF;
            end else if (fault_clr_p && !safe_req && !wd_fire) begin
                halted <= 1'b0; first_fault <= 8'd0; fault_bits <= 16'd0; tmax_hit <= 1'b0;
                stop_req <= 1'b0; st <= S_IDLE;
            end
            default: st <= S_IDLE;
            endcase



            for (i = 0; i < NS; i = i + 1)
                if (sl_v[i] && wsel < 0 && !evt_full) wsel = i;
            if (wsel >= 0) begin
                evt_we <= 1'b1; evt_w0 <= {sl_tf[wsel], seq}; evt_w1 <= sl_d[wsel]; evt_ts <= sl_t[wsel];
                seq <= seq + 16'd1; sl_v[wsel] <= 1'b0;
            end
            for (i = 0; i < NS; i = i + 1)
                if (sl_set[i]) begin
                    if (sl_v[i] && wsel != i) begin
                        cnt_drop <= cnt_drop + 16'd1; raise(F_EVT_OVF);
                    end else begin
                        sl_v[i] <= 1'b1; sl_tf[i] <= nx_tf[i]; sl_d[i] <= nx_d[i]; sl_t[i] <= now;
                    end
                end


            // Cancellation takes precedence over opening or completing RX windows.
            // Re-entry still requires ADRST and explicit DESYNC_CLR.
            if (revoke && (abort_p || safe_req || wd_fire || aw || sw || st == S_CMDT)) begin
                aw <= 1'b0; sw <= 1'b0;
                desync <= 1'b1; rst_since_desync <= 1'b0;
            end
            if (pend_mask != 16'd0) begin
                if (first_fault == 8'd0) first_fault <= {4'd0, pend_code};
                fault_bits <= fault_bits | pend_mask;
                halted <= 1'b1;
                if (!sl_v[3] || wsel == 3) begin
                    sl_v[3] <= 1'b1; sl_tf[3] <= {EV_FAULT, 8'd0}; sl_d[3] <= {16'd0, pend_mask}; sl_t[3] <= now;
                end else cnt_drop <= cnt_drop + 16'd1;
            end
        end

        // Final nonblocking assignments have priority on this same edge.
        // Invalid slots may contain arbitrary data. Every accepted event
        // replaces all three fields before the slot can be read again.
        if (rst) begin
            tx_start <= 1'b0; cmd_pop <= 1'b0; evt_we <= 1'b0;
            guard_left <= 0; guard_active <= 0;
            wd_tail <= 1'b0; st <= S_IDLE; cur <= 32'd0; tmr <= 32'd0; adtrg_n_o <= 1'b1; adrst_n_o <= 1'b1;
            tx_word <= 16'd0; r_w1 <= 16'd0; r_w2 <= 16'd0; r_two <= 1'b0; r_w2_sent <= 1'b0;
            r_hold <= 32'd0; r_field <= 2'd0; last_field <= 2'd0; gap_cnt <= 32'd0;
            pulse_on <= 1'b0; pulse_cnt <= 32'd0; tmax_hit <= 1'b0; stop_req <= 1'b0; halted <= 1'b0;
            first_fault <= 8'd0; fault_bits <= 16'd0;
            aw <= 1'b0; sw <= 1'b0; aw_cnt <= 32'd0; sw_cnt <= 32'd0; desync <= 1'b0;
            rst_since_desync <= 1'b0; first_after_rst <= 1'b0; sl_v <= {NS{1'b0}}; seq <= 16'd0;
            evt_w0 <= 32'd0; evt_w1 <= 32'd0; evt_ts <= 64'd0;
            cnt_addt <= 32'd0; cnt_stdt <= 32'd0; cnt_orphan <= 16'd0; cnt_rxerr <= 16'd0; cnt_drop <= 16'd0;
        end
    end
endmodule
