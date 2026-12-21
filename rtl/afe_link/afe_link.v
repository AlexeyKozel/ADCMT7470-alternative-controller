


`timescale 1ns / 1ps
module afe_link #(
    parameter integer RESULT_DMA = 0,
    parameter integer CLK_HZ = 50_000_000,
    parameter integer CMD_AW = 6,
    parameter integer EVT_AW = 8
) (
    (* X_INTERFACE_PARAMETER = "ASSOCIATED_BUSIF s_axi:m_axis, ASSOCIATED_RESET s_axi_aresetn" *)
    input  wire        s_axi_aclk,
    input wire dma_resetn,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_axis TDATA" *) output wire [63:0] m_axis_tdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_axis TVALID" *) output wire m_axis_tvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_axis TREADY" *) input wire m_axis_tready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_axis TLAST" *) output wire m_axis_tlast,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_axis TKEEP" *) output wire [7:0] m_axis_tkeep,
    input  wire        s_axi_aresetn,
    input  wire [11:0] s_axi_awaddr,
    input  wire [2:0]  s_axi_awprot,
    input  wire        s_axi_awvalid,
    output reg         s_axi_awready,
    input  wire [31:0] s_axi_wdata,
    input  wire [3:0]  s_axi_wstrb,
    input  wire        s_axi_wvalid,
    output reg         s_axi_wready,
    output wire [1:0]  s_axi_bresp,
    output reg         s_axi_bvalid,
    input  wire        s_axi_bready,
    input  wire [11:0] s_axi_araddr,
    input  wire [2:0]  s_axi_arprot,
    input  wire        s_axi_arvalid,
    output reg         s_axi_arready,
    output reg  [31:0] s_axi_rdata,
    output wire [1:0]  s_axi_rresp,
    output reg         s_axi_rvalid,
    input  wire        s_axi_rready,

    output wire        cmdt_o,
    output wire        adtrg_n_o,
    output wire        adrst_n_o,
    input  wire        addt_i,
    input  wire        stdt_i,
    input  wire        ext_i, line_i,
    output wire        complete_o,
    input  wire        safe_req,
    output wire        irq
);
    localparam [31:0] ID_VALUE = 32'h4146_4C02;
    localparam [31:0] VERSION  = 32'h0002_0004;
    localparam integer US = CLK_HZ / 1_000_000;

    wire clk = s_axi_aclk;
    // One synchronous reset source. Separate inverters bound the load
    // per branch without retiming either assertion or release.
    wire rst, rst_core, rst_trigger;
`ifdef SYNTHESIS
    (* DONT_TOUCH = "yes" *) LUT1 #(.INIT(2'b01)) u_reset_bus (.I0(s_axi_aresetn), .O(rst));
    (* DONT_TOUCH = "yes" *) LUT1 #(.INIT(2'b01)) u_reset_core (.I0(s_axi_aresetn), .O(rst_core));
    (* DONT_TOUCH = "yes" *) LUT1 #(.INIT(2'b01)) u_reset_trigger (.I0(s_axi_aresetn), .O(rst_trigger));
`else
    assign {rst,rst_core,rst_trigger} = {3{!s_axi_aresetn}};
`endif
    reg [1:0] write_response;
    assign s_axi_bresp = write_response;
    assign s_axi_rresp = 2'b00;


    reg        enable;
    reg [31:0] addt_deadline, stdt_deadline, relay_hold, relay_step;
    reg        fault_clr_p, desync_clr_p, evt_flush_p, evt_pop_p, cmd_we;
    reg [31:0] cmd_din;
    reg [31:0] time_hi_q;


    wire        cmd_pop, cmd_flush, cmd_empty, cmd_full;
    wire [31:0] seq_cmd, seq_report;
    wire seq_push, seq_busy, seq_bad, early_rx, append_ok, launch_ok;
    reg [23:0] seq_gap;
    reg [31:0] seq_min;
    wire rx_pending;
    wire [31:0] cmd_dout;
    wire [CMD_AW:0] cmd_level;
    sync_fifo #(.DW(32), .AW(CMD_AW)) u_cmdq (.clk(clk), .rst(rst), .flush(cmd_flush),
        .we(cmd_we || seq_push), .din(seq_push ? seq_cmd : cmd_din), .re(cmd_pop), .dout(cmd_dout), .empty(cmd_empty),
        .full(cmd_full), .level(cmd_level));
    wire cmd_ovf_p = cmd_we && cmd_full;


    wire         evt_we, evt_empty, evt_full;
    wire [31:0]  e_w0, e_w1;
    wire [63:0]  e_ts;
    wire [127:0] evt_dout;
    wire [EVT_AW:0] evt_level;
    bram_fifo #(.DW(128), .AW(EVT_AW)) u_evtq (.clk(clk), .rst(rst), .flush(evt_flush_p),
        .we(evt_we), .din({e_ts, e_w1, e_w0}), .re(evt_pop_p), .dout(evt_dout), .empty(evt_empty),
        .full(evt_full), .level(evt_level));

    // Use the FIFO's actual grants, including simultaneous push/pop at either
    // boundary. A pop on the current edge cannot waive the last-slot veto.
    wire evt_idle_q, evt_full_q, evt_last_q;
    event_flags #(.AW(EVT_AW)) u_evt_flags (
        .clk(clk), .rst(rst), .flush(evt_flush_p),
        .push(evt_we && !evt_full), .pop(evt_pop_p && !evt_empty), .level(evt_level),
        .empty_q(evt_idle_q), .full_q(evt_full_q), .last_q(evt_last_q));
    wire evt_block = evt_full_q || (evt_we && evt_last_q);


    wire [63:0] now;
    wire [31:0] status, cnt_addt, cnt_stdt;
    wire [7:0]  first_fault;
    wire [15:0] fault_bits, cnt_orphan, cnt_rxerr, cnt_drop;
    // Checked GP0 writes at +0x800. Normal AXI clients retain SLVERR.
    // One writer, one outstanding write. Read 0x094 after every checked write.
    reg [11:0] awaddr_q;
    reg checked_q, rejected;
    reg [15:0] receipt;
    reg [10:0] last_addr;
    reg        aw_have, w_have;
    reg [31:0] wdata_q;
    reg [3:0]  wstrb_q;
    // AW and W may be separated by any number of cycles. Decode only
    // immutable fields here. No admission, ticket or error state is sampled.
    reg aw_action_q, aw_kick_q, w_key_q;
    reg [7:1] w_action_q;
    reg w_ctrl_format_q, w_ctrl_locked_q, w_ctrl_abort_q, w_result_format_q;
    wire wr_commit = aw_have && w_have && !s_axi_bvalid;
    // These address and byte-lane qualifiers are valid only while their
    // own channel is pending. Pair them directly at the execution edge.
    // The AXI occupancy and response registers stay off the trigger path.
    reg aw_trig_q, aw_ctrl_q, w_full_q;
    wire action_commit = aw_action_q && w_full_q;
    wire relay_cfg_write = awaddr_q == 12'h028 || awaddr_q == 12'h02c;
    // Freeze both timings from enqueue to idle, including the registered FIFO input.
    wire relay_cfg_idle = cmd_empty && !cmd_we && status[3:0] == 4'd0 && !status[13];
    // Watchdog uses the PL clock, independently of command and event traffic.
    reg [31:0] wd_limit, wd_left;
    reg wd_expired;
    // Mirror (wd_left == 1) from the predecessor state. Only the decrement
    // from two can enter the last tick: WD_LIMIT >= 16, reset limit = 2*CLK_HZ.
    // Keep the live enable veto. Expiry still wins on the original edge.
    reg wd_last;
    wire wd_fire = enable && wd_last;
    wire wd_tail;
    wire wd_clearable = status[3:0]==4'd12 && !wd_tail && !safe_req;
    wire ctrl_write = awaddr_q == 12'h008;
    wire cmd_write = awaddr_q == 12'h014;
    wire kick_write = aw_kick_q;
    wire limit_write = awaddr_q == 12'h070;
    wire seq_ctrl = awaddr_q==12'h080;
    wire seq_phase = awaddr_q==12'h084;
    wire seq_min_write = awaddr_q==12'h08c;
    wire seq_timing = awaddr_q==12'h088;
    wire seq_ready = enable && !wd_fire && !safe_req && !status[15] && !status[10];
    // Bounds are static while armed or busy. AXI writes cannot commit on
    // adjacent clocks, so this register is fresh before the next admission.
    reg window_ok;
    always @(posedge clk) begin
        if (rst) window_ok <= 0;
        else window_ok <= seq_min < addt_deadline;
    end
    // Every launch requires LOAD, every action using quiet requires !BUSY.
    // In that domain seq_bad and seq_overflow are both zero. Do not feed
    // RX decode through the same-cycle FIFO flush back into source selection.
    wire stop_pending, abort_p;
    // The trigger next-state cone uses only local resources. Live revocation
    // remains on the same edge for every externally visible operation.
    wire pre_idle = relay_cfg_idle && !seq_busy && !stop_pending && !status[9] &&
                    !status[8] && evt_idle_q && !evt_we && !evt_flush_p && window_ok;
    // Keep ADDT off the speculative INIT/DONE -> wanted -> ARM chain.
    // The port and the core both require the live RX check at commit.
    wire seq_idle = pre_idle && !rx_pending && seq_ready && !abort_p;
    wire trig_ok, armed, fire, managed, owned, pending;
    wire [31:0] dma_status, dma_receipt, dma_epoch, dma_serial;
    wire dma_cfg = RESULT_DMA && awaddr_q==12'h098 && wdata_q<=1 &&
                   !(|dma_status[5:3]) && !dma_status[1] && !seq_busy && !armed && !owned;
    wire known_write = dma_cfg || seq_min_write || seq_ctrl || seq_phase || seq_timing || ctrl_write || cmd_write || relay_cfg_write || limit_write ||
                       kick_write || awaddr_q==12'h020 || awaddr_q==12'h024 ||
                       awaddr_q==12'h050;
    wire trig_read = s_axi_araddr[11:7]==5'd2;
    wire [31:0] trig_data, trig_plan;
    wire trig_commit = aw_trig_q && w_full_q;
    wire locked = seq_busy || armed || owned;
    // 0x028/02c (also checked aliases) cannot be trigger or CTRL writes.
    // Keep the live FIFO, pulse and ownership checks on the commit edge.
    // safe_req still cancels operation independently of register maintenance.
    wire relay_apply = wr_commit && relay_cfg_write && w_full_q &&
                       !locked && relay_cfg_idle;
    // For 0x020/024 and their checked aliases only ownership can block
    // a full-word commit. Sample locked here, even on a receive/abort edge.
    wire deadline_apply = wr_commit && w_full_q && !locked;
    wire addt_apply = deadline_apply && awaddr_q == 12'h020;
    wire stdt_apply = deadline_apply && awaddr_q == 12'h024;
    // WD_KICK remains admissible while locked. Check time and enable
    // at commit, never at the earlier address or data capture.
    wire kick_allowed = enable && !wd_fire && w_key_q;
    wire limit_allowed = !locked && !enable && !wd_expired && wdata_q>=16;
    wire kick_apply = wr_commit && kick_write && (&wstrb_q) && kick_allowed;
    wire limit_apply = wr_commit && limit_write && (&wstrb_q) && limit_allowed;
    wire ctrl_ok = w_ctrl_format_q && !wd_fire &&
                   (!locked || w_ctrl_locked_q) &&
                   (!wd_expired || (wd_clearable && w_action_q[4]));
    wire raw_launch = wdata_q[31:28]==2 ||
                      (wdata_q[31:28]==1 && (wdata_q[24] || wdata_q[15:0]==16'h4000));
    wire raw_ok = wstrb_q == 4'hf && awaddr_q[1:0] == 2'b00 && known_write &&
                 (!managed || !seq_ctrl || (wdata_q==0 && !owned && !armed)) &&
                 (!locked || kick_write || awaddr_q==12'h050 || ctrl_write) &&
                 (!managed || !cmd_write || !raw_launch) &&
                 (!seq_ctrl || wdata_q==0 || (launch_ok && seq_idle)) &&
                 (!seq_phase || (append_ok && seq_ready)) &&
                 (!seq_timing || wdata_q[31:24]==0) &&
                 (!relay_cfg_write || relay_cfg_idle) &&
                 (!limit_write || limit_allowed) &&
                 (!kick_write || kick_allowed) &&
                 (!ctrl_write || ctrl_ok) &&
                 (!cmd_write || (enable && !safe_req && !wd_fire && !status[15]));
    wire wr_ok = raw_ok || (trig_commit && trig_ok);
    // Independent of seq_idle: ABORT feeds cmd_flush in the same cycle.
    wire ctrl_apply = aw_ctrl_q && w_full_q && ctrl_ok;
    assign abort_p = ctrl_apply && w_ctrl_abort_q;
    always @(posedge clk) begin
        if (rst) begin
            wd_limit <= 2 * CLK_HZ;
            wd_left <= 0;
            wd_expired <= 0;
            wd_last <= 0;
        end else begin
            if (limit_apply) wd_limit <= wdata_q;
            if (wd_fire) begin
                wd_left <= 0;
                wd_expired <= 1;
                wd_last <= 0;
            end else if (ctrl_apply && !wdata_q[0]) begin
                wd_left <= 0;
                wd_last <= 0;
                if (wdata_q[2] && wd_clearable) wd_expired <= 0;
            end else if ((ctrl_apply && !enable && wdata_q[0]) || kick_apply) begin
                wd_left <= wd_limit;
                wd_last <= 0;
            end else if (enable) begin
                wd_left <= wd_left - 1'b1;
                wd_last <= wd_left == 32'd2;
            end
        end
    end

    wire seq_overflow = seq_busy && evt_block;
    wire seq_apply = wr_commit && raw_ok && seq_ctrl;
    trigger_port #(.US(US)) u_port(.clk(clk), .rst(rst_trigger), .ext_i(ext_i), .line_i(line_i),
        .action_wr(action_commit), .op(w_action_q), .result_format(w_result_format_q),
        .wr(trig_commit), .wa(awaddr_q[6:2]), .ra(s_axi_araddr[6:2]), .data(wdata_q),
        .ok(trig_ok), .rd(trig_data), .now(now), .ready(seq_ready), .idle(seq_idle), .pre_idle(pre_idle),
        .launch_ok(launch_ok), .revoke(abort_p || seq_bad || seq_overflow),
        .report(seq_report), .armed(armed), .plan(trig_plan), .fire(fire),
        .epoch(dma_epoch), .serial(dma_serial), .managed(managed), .owned(owned), .pending(pending), .complete_o(complete_o));
    afe_seq u_seq (.clk(clk), .rst(rst), .clear(seq_apply && wdata_q==0),
        .append(wr_commit && wr_ok && seq_phase), .launch(fire || (seq_apply && wdata_q!=0)),
        .cancel(abort_p || !seq_ready || seq_overflow), .data(armed ? trig_plan : wdata_q), .gap(seq_gap),
        .full(cmd_full), .evt_we(evt_we && !evt_full_q), .early_rx(early_rx), .evt(e_w0),
        .append_ok(append_ok), .launch_ok(launch_ok), .busy(seq_busy),
        .failed_rx(seq_bad), .push(seq_push), .report(seq_report), .cmd(seq_cmd));

    afe_link_core #(.CLK_HZ(CLK_HZ)) u_core (.clk(clk), .rst(rst_core),
        .enable(enable), .abort_p(abort_p || seq_bad || seq_overflow), .early_rx(early_rx), .fault_clr_p(fault_clr_p), .desync_clr_p(desync_clr_p),
        .safe_req(safe_req), .wd_fire(wd_fire), .wd_tail(wd_tail),
        .seq_busy(seq_busy), .seq_min(seq_min), .rx_pending(rx_pending),
        .addt_deadline(addt_deadline), .stdt_deadline(stdt_deadline),
        .relay_hold(relay_hold), .relay_step(relay_step),
        .cmd_valid(!cmd_empty), .cmd_data(cmd_dout), .cmd_pop(cmd_pop), .cmd_flush(cmd_flush), .stop_pending(stop_pending),
        .cmd_ovf_p(cmd_ovf_p),
        .evt_we(evt_we), .evt_w0(e_w0), .evt_w1(e_w1), .evt_ts(e_ts), .evt_full(evt_block),
        .cmdt_o(cmdt_o), .adtrg_n_o(adtrg_n_o), .adrst_n_o(adrst_n_o), .addt_i(addt_i), .stdt_i(stdt_i),
        .now(now), .status(status), .first_fault(first_fault), .fault_bits(fault_bits),
        .cnt_addt(cnt_addt), .cnt_stdt(cnt_stdt), .cnt_orphan(cnt_orphan), .cnt_rxerr(cnt_rxerr),
        .cnt_drop(cnt_drop));

    assign m_axis_tkeep = 8'hff;
    generate if (RESULT_DMA) begin : result_path
        result_banks banks(.clk(clk), .rst(rst || !dma_resetn),
            .configure(wr_commit && wr_ok && dma_cfg), .enable(wdata_q[0]),
            .launch(fire), .count({2'b0,trig_plan[20:16]}), .epoch(dma_epoch), .serial(dma_serial),
            .cancel(abort_p || !seq_ready || seq_overflow || seq_bad),
            .evt_we(evt_we && !evt_full), .header(e_w0), .payload(e_w1), .stamp(e_ts),
            .status(dma_status), .receipt(dma_receipt), .data(m_axis_tdata),
            .valid(m_axis_tvalid), .ready(m_axis_tready), .last(m_axis_tlast));
    end else begin : no_result_path
        assign dma_status=0;
        assign dma_receipt=0;
        assign m_axis_tvalid=0;
        assign m_axis_tdata=0;
        assign m_axis_tlast=0;
    end endgenerate

    assign irq = pending || (|seq_report[2:1]) || !evt_empty || (first_fault != 8'd0);


    always @(posedge clk) begin
        fault_clr_p <= 1'b0; desync_clr_p <= 1'b0; evt_flush_p <= 1'b0;
        evt_pop_p <= 1'b0; cmd_we <= 1'b0;
        if (rst) begin
            s_axi_awready <= 1'b0; s_axi_wready <= 1'b0; s_axi_bvalid <= 1'b0;
            aw_have <= 1'b0; w_have <= 1'b0; awaddr_q <= 12'd0; wdata_q <= 32'd0;
            aw_trig_q <= 0; aw_ctrl_q <= 0; w_full_q <= 0;
            aw_action_q <= 0; w_action_q <= 0; aw_kick_q <= 0; w_key_q <= 0;
            w_ctrl_format_q <= 0; w_ctrl_locked_q <= 0;
            w_ctrl_abort_q <= 0; w_result_format_q <= 0;
            checked_q <= 0; rejected <= 0; receipt <= 0; last_addr <= 0;
            write_response <= 2'b00; wstrb_q <= 4'd0;
            enable <= 1'b0; cmd_din <= 32'd0;
            seq_min <= 0;
            seq_gap <= 2 * US;
            addt_deadline <= 300_000 * US;
            stdt_deadline <= 100 * US;
            relay_hold    <= 11_000 * US;
            relay_step    <= 2_030 * US;
        end else begin
            s_axi_awready <= 1'b0; s_axi_wready <= 1'b0;
            if (!s_axi_bvalid && !aw_have && s_axi_awvalid && !s_axi_awready) begin
                s_axi_awready <= 1'b1; checked_q <= s_axi_awaddr[11];
                aw_trig_q <= s_axi_awaddr[10:7]==4'd2 && s_axi_awaddr[1:0]==0;
                aw_ctrl_q <= s_axi_awaddr[10:0]==11'h008;
                aw_kick_q <= s_axi_awaddr[10:0]==11'h074;
                aw_action_q <= s_axi_awaddr[10:0]==11'h128; // both write windows
                awaddr_q <= {1'b0,s_axi_awaddr[10:0]}; aw_have <= 1'b1;
            end
            if (!s_axi_bvalid && !w_have && s_axi_wvalid && !s_axi_wready) begin
                // Whole-word equality rejects aliases with reserved bits set.
                w_action_q <= {s_axi_wdata==7, s_axi_wdata==6, s_axi_wdata==5,
                               s_axi_wdata==4, s_axi_wdata==3, s_axi_wdata==2, s_axi_wdata==1};
                w_full_q <= &s_axi_wstrb;
                w_key_q <= s_axi_wdata==32'h7470_4B21;
                w_ctrl_format_q <= s_axi_wdata[31:5]==0;
                w_ctrl_locked_q <= s_axi_wdata==0 || s_axi_wdata==2 || s_axi_wdata==3;
                w_ctrl_abort_q <= s_axi_wdata[1] || !s_axi_wdata[0];
                w_result_format_q <= s_axi_wdata[30:16]==0;
                s_axi_wready <= 1'b1; wdata_q <= s_axi_wdata; wstrb_q <= s_axi_wstrb; w_have <= 1'b1;
            end
            if (addt_apply) addt_deadline <= wdata_q;
            if (stdt_apply) stdt_deadline <= wdata_q;
            if (relay_apply) begin
                if (awaddr_q[2]) relay_step <= wdata_q;
                else relay_hold <= wdata_q;
            end
            if (wr_commit) begin
                // Consume even a rejected write. A stalled B is not a request.
                aw_action_q <= 0; aw_trig_q <= 0; aw_ctrl_q <= 0; w_full_q <= 0;
                write_response <= (wr_ok || checked_q) ? 2'b00 : 2'b10;
                if (checked_q) begin
                    rejected <= !wr_ok;
                    last_addr <= awaddr_q[10:0];
                    receipt <= receipt + 1'b1;
                end
                if (wr_ok) case (awaddr_q[11:2])
                    10'h02: begin                                   // 0x08 CTRL
                        enable       <= wdata_q[0];
                        fault_clr_p  <= wdata_q[2];
                        desync_clr_p <= wdata_q[3];
                        evt_flush_p  <= wdata_q[4];
                    end
                    10'h05: begin cmd_din <= wdata_q; cmd_we <= 1'b1; end   // 0x14 CMD
                    10'h14: evt_pop_p     <= 1'b1;                  // 0x50 EVT_POP
                    10'h23: seq_min <= wdata_q;
                    10'h22: seq_gap <= wdata_q[23:0];
                    default: ;
                endcase
                s_axi_bvalid <= 1'b1; aw_have <= 1'b0; w_have <= 1'b0;
            end
            if (wd_fire) enable <= 1'b0;
            if (s_axi_bvalid && s_axi_bready) s_axi_bvalid <= 1'b0;
        end
    end


    always @(posedge clk) begin
        if (rst) begin
            s_axi_arready <= 1'b0; s_axi_rvalid <= 1'b0; s_axi_rdata <= 32'd0; time_hi_q <= 32'd0;
        end else begin
            s_axi_arready <= 1'b0;
            if (s_axi_arvalid && !s_axi_arready && !s_axi_rvalid) begin
                s_axi_arready <= 1'b1;
                case (s_axi_araddr[11:2])
                    10'h26: s_axi_rdata <= dma_status;
                    10'h27: s_axi_rdata <= dma_receipt;
                    10'h28: s_axi_rdata <= RESULT_DMA ? 32'h44530101 : 0;
                    10'h24: s_axi_rdata <= 32'h47503001; // GP0 checked writes v1
                    10'h25: s_axi_rdata <= {rejected,4'd0,last_addr,receipt};
                    10'h20: s_axi_rdata <= seq_report;
                    10'h23: s_axi_rdata <= seq_min;
                    10'h22: s_axi_rdata <= {8'd0,seq_gap};
                    10'h00: s_axi_rdata <= ID_VALUE;
                    10'h01: s_axi_rdata <= VERSION;
                    10'h02: s_axi_rdata <= {31'd0, enable};
                    10'h03: s_axi_rdata <= status;
                    10'h04: s_axi_rdata <= {fault_bits, 8'd0, first_fault};
                    10'h06: s_axi_rdata <= {{(15-EVT_AW){1'b0}}, evt_level, {(15-CMD_AW){1'b0}}, cmd_level};
                    10'h07: s_axi_rdata <= CLK_HZ;
                    10'h1C: s_axi_rdata <= wd_limit;
                    10'h1E: s_axi_rdata <= wd_left;
                    10'h1F: s_axi_rdata <= {28'd0, safe_req, wd_tail, wd_expired, enable};
                    10'h08: s_axi_rdata <= addt_deadline;
                    10'h09: s_axi_rdata <= stdt_deadline;
                    10'h0A: s_axi_rdata <= relay_hold;
                    10'h0B: s_axi_rdata <= relay_step;
                    10'h0C: begin s_axi_rdata <= now[31:0]; time_hi_q <= now[63:32]; end   // 0x30
                    10'h0D: s_axi_rdata <= time_hi_q;                                       // 0x34
                    10'h10: s_axi_rdata <= evt_empty ? 32'd0 : evt_dout[31:0];              // 0x40
                    10'h11: s_axi_rdata <= evt_dout[63:32];
                    10'h12: s_axi_rdata <= evt_dout[95:64];
                    10'h13: s_axi_rdata <= evt_dout[127:96];
                    10'h18: s_axi_rdata <= cnt_addt;                                        // 0x60
                    10'h19: s_axi_rdata <= cnt_stdt;
                    10'h1A: s_axi_rdata <= {cnt_rxerr, cnt_orphan};
                    10'h1B: s_axi_rdata <= {16'd0, cnt_drop};
                    default: s_axi_rdata <= trig_read ? trig_data : 32'hDEAD_BEEF;
                endcase
                s_axi_rvalid <= 1'b1;
            end else if (s_axi_rvalid && s_axi_rready) begin
                s_axi_rvalid <= 1'b0;
            end
        end
    end
endmodule
