// ADCMT7470 adaptation from V7-49_Evo_Claude b4401b8a, hw/tb/tb_z_gpib.v
// tb_z_gpib.v - z_gpib through axil_slave. Controller model on a wired-AND bus (cases of
// ../../deprecated/stm32_cpld/cpld2/tb/tb_v749gpib.v) plus the FIFO/message, device clear, 488.2 RQS and T1 cases.
// Bus monitors: DIO must not change while the device asserts DAV; DAV not earlier than T1.
`timescale 1ns/1ps
module tb_z_gpib;
    reg clk = 0, rst_n = 0;
    always #10 clk = ~clk;                       // 50 MHz

    integer errors = 0;
    task check(input cond, input [8*72-1:0] msg);
        begin if (cond) $display("ok   %0s", msg); else begin $display("FAIL %0s", msg); errors = errors + 1; end end
    endtask

    // ---------------- AXI4-Lite master ----------------
    reg  [5:0]  awaddr = 0, araddr = 0;
    reg         awvalid = 0, wvalid = 0, bready = 0, arvalid = 0, rready = 0;
    reg  [31:0] wdata = 0;
    wire        awready, wready, bvalid, arready, rvalid;
    wire [1:0]  bresp, rresp;
    wire [31:0] rdata;
    wire        wr, rd;
    wire sc;
    wire [3:0]  wr_addr, rd_addr;
    wire [31:0] wr_data, rd_data;
    wire [3:0]  wr_strb;
    axil_slave #(.AW(4)) u_axi (
        .aclk(clk), .aresetn(rst_n),
        .s_awaddr(awaddr), .s_awvalid(awvalid), .s_awready(awready),
        .s_wdata(wdata), .s_wstrb(4'hF), .s_wvalid(wvalid), .s_wready(wready),
        .s_bresp(bresp), .s_bvalid(bvalid), .s_bready(bready),
        .s_araddr(araddr), .s_arvalid(arvalid), .s_arready(arready),
        .s_rdata(rdata), .s_rresp(rresp), .s_rvalid(rvalid), .s_rready(rready),
        .wr(wr), .wr_addr(wr_addr), .wr_data(wr_data), .wr_strb(wr_strb),
        .rd(rd), .rd_addr(rd_addr), .rd_data(rd_data));
    task axw(input [3:0] r, input [31:0] d);
        begin
            @(posedge clk); awaddr <= {r, 2'b00}; wdata <= d; awvalid <= 1; wvalid <= 1; bready <= 1;
            @(posedge clk); while (!(awready && wready)) @(posedge clk);
            awvalid <= 0; wvalid <= 0;
            while (!bvalid) @(posedge clk);
            @(posedge clk); bready <= 0;
        end
    endtask
    task axr(input [3:0] r, output [31:0] d);
        begin
            @(posedge clk); araddr <= {r, 2'b00}; arvalid <= 1; rready <= 1;
            @(posedge clk); while (!arready) @(posedge clk);
            arvalid <= 0;
            while (!rvalid) @(posedge clk);
            d = rdata;
            @(posedge clk); rready <= 0;
        end
    endtask
    localparam R_ID = 0, R_CTRL = 1, R_STATUS = 2, R_EV = 3, R_IRQEN = 4, R_RX = 5, R_RXCNT = 6,
               R_TX = 7, R_TXCNT = 8, R_STB = 9, R_SPOLL = 10, R_ADDR = 11, R_T1 = 12;
    localparam [31:0] CTRL_RUN = 32'h0A03;       // en, EOS = LF enabled

    // ---------------- bus (active low, wired-AND) ----------------
    wand [7:0] dio_n;  wand eoi_n, dav_n, nrfd_n, ndac_n;
    pullup (eoi_n); pullup (dav_n); pullup (nrfd_n); pullup (ndac_n);
    pullup p0(dio_n[0]); pullup p1(dio_n[1]); pullup p2(dio_n[2]); pullup p3(dio_n[3]);
    pullup p4(dio_n[4]); pullup p5(dio_n[5]); pullup p6(dio_n[6]); pullup p7(dio_n[7]);
    reg  [7:0] c_dio = 8'hFF;  reg c_eoi = 1, c_dav = 1, c_nrfd = 1, c_ndac = 1;
    reg  c_atn = 1, c_ifc = 1, c_ren = 1;
    assign dio_n = c_dio; assign eoi_n = c_eoi; assign dav_n = c_dav; assign nrfd_n = c_nrfd; assign ndac_n = c_ndac;

    wire [7:0] d_dio; wire d_eoi, d_dav, d_nrfd, d_ndac, srq_n, te, pe, dc, irq;
    wire rem_o, srq_o;                           // LCD DU / ZO (z_periph overlay)
    // Zero-delay bus, external inactive levels on floating inputs.
    wire oe_tx, oe_hs, oe_eoi;
    assign dio_n  = oe_tx ? d_dio : 8'hFF;
    assign dav_n  = oe_tx ? d_dav : 1'b1;
    assign eoi_n  = oe_eoi ? d_eoi : 1'b1;
    assign nrfd_n = !oe_hs ? 1'b1 : d_nrfd;
    assign ndac_n = !oe_hs ? 1'b1 : d_ndac;

`ifdef NOFILT
    z_gpib #(.RX_AW(3), .TX_AW(4), .FILT_HS(1), .FILT_SLOW(1)) dut (   // mutation check only
`else
    z_gpib #(.RX_AW(3), .TX_AW(4)) dut (
`endif
        .clk(clk), .rst_n(rst_n), .wr(wr), .wr_addr(wr_addr), .wr_data(wr_data),
        .rd(rd), .rd_addr(rd_addr), .rd_data(rd_data), .my_addr(5'd5), .talk_only(1'b0),
        .dio_n_i(dio_n), .dio_n_o(d_dio), .atn_n(c_atn), .ifc_n(c_ifc), .ren_n(c_ren),
        .eoi_n_i(eoi_n), .eoi_n_o(d_eoi), .dav_n_i(dav_n), .dav_n_o(d_dav),
        .nrfd_n_i(nrfd_n), .nrfd_n_o(d_nrfd), .ndac_n_i(ndac_n), .ndac_n_o(d_ndac),
        .srq_n(srq_n), .rem_o(rem_o), .srq_o(srq_o), .oe_tx(oe_tx),.oe_eoi(oe_eoi),.oe_hs(oe_hs),.te(te), .pe(pe), .dc(dc), .sc(sc), .irq(irq));
    reg  srq_mis = 0;
    always @(posedge clk) if (srq_o !== ~srq_n) srq_mis = 1;
    reg  llo_noren = 0;                          // lockout must never be set while REN is false
    reg  ren_prev = 0;                           // filtered REN one clock earlier (llo is a register)
    always @(negedge clk) begin if (dut.llo && !ren_prev) llo_noren = 1; ren_prev = dut.ren; end

    // ---------------- monitors ----------------
    integer atn_edges = 0;
    always @(posedge dut.atn) atn_edges = atn_edges + 1;      // filtered ATN inside the DUT
    integer dio_glitch = 0;
    time    t_dio = 0, t1_min = 1000000;
    always @(d_dio) begin
        if (te && d_dav == 0) dio_glitch = dio_glitch + 1;   // DIO changed while DAV asserted
        t_dio = $time;
    end
    always @(negedge d_dav) if (te && ($time - t_dio) < t1_min) t1_min = $time - t_dio;
    // END with the data (488.1 STRS: multiline and END unchanged while DAV is true): EOI lead before DAV
    time    t_eoi = 0, eoi_lead = 0; reg eoi_seen = 0;
    always @(negedge d_eoi) t_eoi = $time;
    always @(negedge d_dav) if (te && !d_eoi) begin eoi_seen = 1; eoi_lead = $time - t_eoi; end

    // ---------------- controller ----------------
    integer guard;
    reg     timeout;
    task c_send(input [7:0] b, input atn, input eoi);
        begin
            timeout = 0;
            c_nrfd = 1; c_ndac = 1;
            c_atn = ~atn; #500;
            guard = 0; while (nrfd_n == 0 && guard < 20000) begin #100; guard = guard + 1; end
            if (guard >= 20000) timeout = 1;
            c_dio = ~b; c_eoi = ~eoi; #2000;
            c_dav = 0;
            guard = 0; while (ndac_n == 0 && guard < 20000) begin #100; guard = guard + 1; end
            if (guard >= 20000) timeout = 1;
            c_dav = 1; c_dio = 8'hFF; c_eoi = 1; #500;
        end
    endtask
    task c_send_try(input [7:0] b, output participates);
        begin
            c_nrfd = 1; c_ndac = 1; c_atn = 1; #500;
            c_dio = ~b; #2000;
            participates = (nrfd_n == 0) || (ndac_n == 0);
            c_dav = 0; #20000;
            participates = participates || (ndac_n == 0);
            c_dav = 1; c_dio = 8'hFF; #2000;
        end
    endtask
    task c_recv(output [7:0] b, output e);
        begin
            timeout = 0;
            c_atn = 1; c_ndac = 0; c_nrfd = 1;
            guard = 0; while (dav_n == 1 && guard < 50000) begin #100; guard = guard + 1; end
            if (guard >= 50000) timeout = 1;
            #50 b = ~dio_n; e = ~eoi_n; c_nrfd = 0; c_ndac = 1;
            guard = 0; while (dav_n == 0 && guard < 50000) begin #100; guard = guard + 1; end
            c_ndac = 0; #200;
        end
    endtask
    task c_listen_idle;                          // controller as listener, not yet ready
        begin c_atn = 1; c_nrfd = 0; c_ndac = 0; end
    endtask
    // RL1 state check (488.1 2.8): {REMS, LLO} = LOCS 00, REMS 10, LWLS 01, RWLS 11; rem_o = REMS
    task rl(input r, input l, input [8*72-1:0] msg);
        reg [31:0] s;
        begin #300; axr(R_STATUS, s); check(s[3] == r && s[4] == l && rem_o == r, msg); end
    endtask
    task ren_set(input on); begin c_ren = !on; #1000; end endtask   // REN filter 0.5 us
    task rtl_key; begin axw(R_CTRL, CTRL_RUN | 32'h80000); end endtask

    reg [31:0] v, v2;
    reg [7:0]  b, b2, b3;
    reg        e, e2, e3, acc;
    integer    i, bad;
    time       t0;

    initial begin
        #105 rst_n = 1; #1000;
        axr(R_ID, v);   check(v == 32'h5A470005, "ID 5A470005h");
        axr(R_ADDR, v); check(v[12:8] == 5'd5 && v[20:16] == 5'd5, "switch address readable and used");
        axr(R_T1, v);   check(v[15:0] == 16'd105, "T1 reset value 105 clk");
        axw(R_CTRL, CTRL_RUN);
        axw(R_IRQEN, 32'h11F);                    // DCL..SPOLL events, complete message

        // ATN response time
        t0 = $time; c_atn = 0;
        wait (nrfd_n == 0 && ndac_n == 0);
        check(($time - t0) <= 200, "NRFD+NDAC within 200 ns of ATN");
        c_atn = 1; #1000;

        // ---- listener: two messages queued in hardware, CPU reads later ----
        c_ren = 0;
        c_send(8'h3F, 1, 0); c_send(8'h25, 1, 0);           // UNL, MLA 5
        check(!timeout, "commands accepted");
        axr(R_STATUS, v); check(v[0] && v[3] && rem_o, "LADS and REMS set, rem_o (DU) on");
        axw(R_CTRL, CTRL_RUN | 32'h80000);                  // rtl: front-panel local key
        axr(R_STATUS, v); check(!v[3] && !rem_o && v[0], "rtl pulse: back to local (REMS off), still listener");
        c_send(8'h25, 1, 0);                                // MLA again
        axr(R_STATUS, v); check(v[3] && rem_o, "MLA with REN: remote again");
        c_send(8'h11, 1, 0);                                // LLO
        axw(R_CTRL, CTRL_RUN | 32'h80000);
        axr(R_STATUS, v); check(v[3] && v[4] && rem_o, "local lockout: rtl ignored, stays remote");
        check(irq == 0, "no irq before a complete message");
        c_send(8'h41, 0, 0);
        check(irq == 0, "no irq on a single byte (per message, not per byte)");
        c_send(8'h42, 0, 1);                                // 'B' + EOI
        c_send(8'h43, 0, 0); c_send(8'h0A, 0, 0);           // 'C', LF (EOS)
        check(!timeout, "4 bytes accepted without CPU reads");
        check(irq == 1, "irq on complete message");
        axr(R_RXCNT, v); check(v[15:0] == 4 && v[31:16] == 2, "RXCOUNT: 4 bytes, 2 messages");
        axr(R_RX, v); check(v[31] && v[7:0] == 8'h41 && v[9:8] == 2'b00, "pop 'A', no end");
        axr(R_RX, v); check(v[7:0] == 8'h42 && v[9:8] == 2'b11, "pop 'B', EOI and end");
        axr(R_RXCNT, v); check(v[31:16] == 1, "one message left");
        axr(R_RX, v); check(v[7:0] == 8'h43 && v[8] == 0, "pop 'C'");
        axr(R_RX, v); check(v[7:0] == 8'h0A && v[9:8] == 2'b01, "pop LF: end by EOS, no EOI");
        axr(R_RX, v); check(v[31] == 0, "empty FIFO reads valid = 0");
        check(irq == 0, "irq released when no message is left");

        // ---- flow control: 8-entry FIFO full -> NRFD held, released by one pop ----
        for (i = 0; i < 8; i = i + 1) c_send(8'h30 + i, 0, 0);
        axr(R_RXCNT, v); check(v[15:0] == 8, "RX FIFO full (8)");
        fork
            c_send(8'h38, 0, 1);
            begin #30000; check(nrfd_n == 0, "NRFD held while RX FIFO full");
                  axr(R_RX, v); check(v[7:0] == 8'h30, "first byte kept in order"); end
        join
        check(!timeout, "handshake completes after one pop");
        for (i = 1; i < 9; i = i + 1) axr(R_RX, v);
        check(v[7:0] == 8'h38 && v[9] == 1, "ninth byte with EOI, nothing lost");

        // ---- 488.1 2.4.3.3: ACRS -> ANRS when ATN and rdy are false (RX FIFO full after commands) ----
        for (i = 0; i < 8; i = i + 1) c_send(8'h60 + i, 0, 0);
        c_send(8'h25, 1, 0);                                 // a command: AH ready while ATN is true
        fork
            c_send(8'h69, 0, 0);                             // data after ATN false, FIFO still full
            begin #20000; check(nrfd_n == 0, "ATN false with full RX FIFO: NRFD asserted again");
                  axr(R_RXCNT, v); check(v[15:0] == 8, "full RX FIFO: no ninth byte accepted");
                  axr(R_RX, v); check(v[7:0] == 8'h60, "oldest byte not overwritten"); end
        join
        check(!timeout, "handshake completes after the pop");
        bad = 0;
        for (i = 1; i < 8; i = i + 1) begin axr(R_RX, v); if (v[7:0] != 8'h60 + i) bad = bad + 1; end
        axr(R_RX, v); check(bad == 0 && v[7:0] == 8'h69 && v[31], "all bytes in order, the waiting byte last");

        // ---- line glitch filter (FILT_HS = 3 clk = 60 ns, FILT_SLOW = 25 clk = 0.5 us) ----
        c_atn = 1; c_nrfd = 1; c_ndac = 1; #2000;             // listener, ATN false, ready
        axr(R_RXCNT, v2);
        c_dio = ~8'h77; #2000; c_dav = 0; #40; c_dav = 1; #3000;
        axr(R_RXCNT, v); check(v[15:0] == v2[15:0], "40 ns DAV glitch: no byte accepted");
        atn_edges = 0; c_atn = 0; #40; c_atn = 1; #2000;
        check(atn_edges == 0, "40 ns ATN glitch ignored");
        axr(R_EV, v); axw(R_EV, v);
        c_ifc = 0; #400; c_ifc = 1; #2000;
        axr(R_EV, v); axr(R_STATUS, v2); check(v[3] == 0 && v2[0] == 1, "0.4 us IFC glitch ignored, still listener");
        c_dio = 8'hFF;
        c_send(8'h78, 0, 0);
        axr(R_RX, v); check(!timeout && v[31] && v[7:0] == 8'h78, "normal byte after the glitches accepted");

        // ---- H-1: after UNL the device does not take part in foreign data ----
        c_send(8'h3F, 1, 0); c_send(8'h23, 1, 0);           // UNL, MLA 3
        c_send_try(8'h55, acc);
        check(acc == 0, "after UNL: no participation in foreign data");
        axr(R_RXCNT, v); check(v[15:0] == 0, "nothing queued after UNL");

        // ---- talker: whole response written at once, EOI on the last byte ----
        axr(R_EV, v); axw(R_EV, v);                          // clear events
        c_send(8'h3F, 1, 0); c_send(8'h45, 1, 0);           // UNL, MTA 5
        axr(R_EV, v); check(v[5] == 1, "event: addressed to talk");
        c_listen_idle;
        axw(R_TX, 32'h058); axw(R_TX, 32'h059); axw(R_TX, 32'h15A);   // "XY", 'Z' last
        axr(R_TXCNT, v); check(v[15:0] == 3 && v[31:16] == 13, "TXCOUNT 3, free 13");
        c_recv(b, e);   c_recv(b2, e2); c_recv(b3, e3);
        check(!timeout && b == 8'h58 && !e && b2 == 8'h59 && !e2, "talker bytes 'X','Y' without EOI");
        check(b3 == 8'h5A && e3, "talker byte 'Z' with EOI");
        check(eoi_seen && eoi_lead >= 2000, "EOI set with the data byte, T1 before DAV");
        #200;
        axr(R_TXCNT, v); check(v[15:0] == 0, "TX FIFO drained");
        axr(R_EV, v); check(v[6] == 1, "event: last byte sent");
        axr(R_STATUS, v); check(v[1] && v[9], "TADS, talker with empty FIFO");
        check(t1_min >= 2000, "T1: DAV not earlier than 2 us after data");
        axw(R_T1, 32'd200); t1_min = 1000000;
        axw(R_TX, 32'h141); c_recv(b, e);
        check(b == 8'h41 && t1_min >= 4000 && t1_min < 4200, "T1 register 200 clk -> 4 us");
        axw(R_T1, 32'd100);

        // ---- OTA untalks ----
        c_send(8'h43, 1, 0);
        axr(R_STATUS, v); check(v[1] == 0, "TADS cleared by other talk address");

        // ---- TX overflow and software flush (not addressed) ----
        axr(R_EV, v); axw(R_EV, v);
        for (i = 0; i < 17; i = i + 1) axw(R_TX, 32'h20 + i);
        axr(R_TXCNT, v); check(v[15:0] == 16 && v[31:16] == 0, "TX FIFO full at 16");
        axr(R_EV, v); check(v[7] == 1, "event: dropped write");
        axw(R_CTRL, CTRL_RUN | 32'h20000);
        axr(R_TXCNT, v); check(v[15:0] == 0, "CTRL[17] flushes TX");

        // ---- serial poll, 488.2 RQS on MSS rising edge ----
        axr(R_EV, v); axw(R_EV, v);
        axw(R_STB, 32'h50);                                  // MSS + MAV
        #200; check(srq_n == 0, "SRQ on MSS rising edge");
        c_send(8'h3F, 1, 0); c_send(8'h18, 1, 0); c_send(8'h45, 1, 0);   // UNL, SPE, MTA
        c_listen_idle; #1000;
        check(srq_n == 1, "488.1 2.7.3: SRQ passive false in SPAS (APRS), before the byte");
        c_recv(b, e);
        check(b == 8'h50 && !e, "poll byte 50h (RQS set)");
        c_send(8'h19, 1, 0); c_send(8'h5F, 1, 0);           // SPD, UNT
        #200; check(srq_n == 1, "SRQ released after poll");
        axr(R_SPOLL, v); check(v[7:0] == 8'h50 && v[8] == 0, "SPOLL: last byte 50h, RQS cleared");
        axr(R_EV, v); check(v[4] == 1, "event: serial poll done");
        axw(R_STB, 32'h54);                                  // MSS stays true, no reqt
        #200; check(srq_n == 1, "no new SRQ while MSS stays true without reqt");
        // 488.2 11.3.3: reqt (new reason, STB[8]) with MSS already true -> new SRQ
        axw(R_STB, 32'h154);
        #200; check(srq_n == 0, "488.2 reqt with MSS true: new SRQ");
        c_send(8'h18, 1, 0); c_send(8'h45, 1, 0);           // SPE, MTA
        c_listen_idle; c_recv(b, e);
        check(b == 8'h54, "poll byte 54h with RQS");
        axw(R_STB, 32'h155);                                 // new reason during the poll
        #2000; check(srq_n == 1, "no SRQ while in SPAS");
        c_listen_idle; c_recv(b, e);
        check(b == 8'h54, "second byte of the same SPAS (latched before the write): RQS still true");
        c_send(8'h19, 1, 0); c_send(8'h5F, 1, 0);           // SPD, UNT
        #200; check(srq_n == 0, "488.2 SRWS: new reason during the poll -> SRQ after it");
        c_send(8'h18, 1, 0); c_send(8'h45, 1, 0);
        c_listen_idle; c_recv(b, e);
        check(b == 8'h55, "second poll: RQS set");
        c_send(8'h19, 1, 0); c_send(8'h5F, 1, 0);
        #200; check(srq_n == 1, "SRQ released after the second poll");
        axr(R_SPOLL, v); check(v[8] == 0, "SPOLL: no service request pending");
        // 488.2 11.3.3: reqt is held until SRWS is entered (cleared only by that or MSS false):
        // a new reason while the SRQ is still pending (SRAS, before the poll) -> another SRQ after it
        axw(R_STB, 32'h14); #200;                             // reqf: back to SRIS
        axw(R_STB, 32'h150); #200;
        check(srq_n == 0, "SRQ for the first reason");
        axw(R_STB, 32'h154); #200;                            // second reason before the poll
        c_send(8'h18, 1, 0); c_send(8'h45, 1, 0);
        c_listen_idle; c_recv(b, e);
        check(b == 8'h54, "poll byte 54h with RQS");
        c_send(8'h19, 1, 0); c_send(8'h5F, 1, 0);
        #200; check(srq_n == 0, "488.2: reason raised in SRAS is kept -> new SRQ after the poll");
        c_send(8'h18, 1, 0); c_send(8'h45, 1, 0);
        c_listen_idle; c_recv(b, e);
        c_send(8'h19, 1, 0); c_send(8'h5F, 1, 0);
        #200; check(srq_n == 1, "released after the second poll, no third SRQ");
        axw(R_STB, 32'h114); #200;                            // reqt without MSS
        check(srq_n == 1, "reqt with MSS = 0 ignored (reqf has priority)");
        axw(R_STB, 32'h54); #200;                             // MSS 0 -> 1 is a reqt by itself
        check(srq_n == 0, "MSS rising edge after it still requests service");
        c_send(8'h18, 1, 0); c_send(8'h45, 1, 0);
        c_listen_idle; c_recv(b, e);
        c_send(8'h19, 1, 0); c_send(8'h5F, 1, 0);
        #200; check(srq_n == 1, "released after that poll");
        axw(R_STB, 32'h14); axw(R_STB, 32'h54);              // MSS false -> true
        #200; check(srq_n == 0, "new SRQ after MSS false -> true");
        axw(R_STB, 32'h14);
        #200; check(srq_n == 1, "MSS false withdraws the request");
        c_send(8'h18, 1, 0); c_send(8'h45, 1, 0);           // SPE, MTA
        c_listen_idle; c_recv(b, e);
        check(b == 8'h14, "poll byte without RQS");
        // poll byte latched before DAV: STB written while the device waits for NRFD
        c_send(8'h45, 1, 0); c_listen_idle; #10000;
        axw(R_STB, 32'h7F);
        c_recv(b, e);
        check(b == 8'h14, "poll byte latched before the STB write");
        c_send(8'h19, 1, 0); c_send(8'h5F, 1, 0);
        check(srq_n == 0, "the STB write itself is a new request");
        axw(R_STB, 32'h00);
        #200; check(srq_n == 1, "STB 0 releases SRQ");
        check(dio_glitch == 0, "DIO never changed while DAV asserted");

        // ---- device clear: queues flushed, TX blocked until acknowledged ----
        axr(R_EV, v); axw(R_EV, v);
        c_send(8'h3F, 1, 0); c_send(8'h25, 1, 0);           // UNL, MLA 5
        c_send(8'h51, 0, 0); c_send(8'h31, 0, 0);           // "Q1", unterminated
        axw(R_TX, 32'h061); axw(R_TX, 32'h062);             // stale response
        c_send(8'h14, 1, 0);                                // DCL
        axr(R_RXCNT, v); axr(R_TXCNT, v2); check(v[15:0] == 0 && v2[15:0] == 0, "DCL flushes RX and TX");
        axr(R_STATUS, v); check(v[8] == 1 && v[0] == 1, "clear hold set, still listener");
        axr(R_EV, v); check(v[0] == 1, "event: DCL");
        axw(R_TX, 32'h163);
        axr(R_TXCNT, v); axr(R_EV, v2); check(v[15:0] == 0 && v2[7], "TX write dropped during clear hold");
        c_send(8'h52, 0, 0); c_send(8'h53, 0, 1);           // "RS" after the clear
        axr(R_RX, v); check(v[7:0] == 8'h52 && v[10] == 1, "first byte after clear is marked");
        axr(R_RX, v); check(v[7:0] == 8'h53 && v[10] == 0, "next byte not marked");
        axr(13,v); axw(13,v);                  // acknowledge
        axw(R_TX, 32'h164);
        axr(R_TXCNT, v); axr(R_STATUS, v2); check(v[15:0] == 1 && v2[8] == 0, "after acknowledge TX accepted");
        axw(R_CTRL, CTRL_RUN | 32'h20000);

        // ---- SDC, GET (listener only), W1C ----
        axr(R_EV, v); axw(R_EV, v);
        c_send(8'h04, 1, 0); c_send(8'h08, 1, 0);           // SDC, GET while listener
        axr(R_EV, v); check(v[1] && v[2], "events SDC, GET");
        axw(R_EV, 32'h04);
        axr(R_EV, v); check(v[2] == 0 && v[1] == 1, "W1C clears only the written bit");
        axw(R_EV, 32'hFF);
        c_send(8'h3F, 1, 0); c_send(8'h08, 1, 0);           // UNL, GET
        axr(R_EV, v); check(v[2] == 0, "GET ignored when not listener");
        axr(13,v); axw(13,v);

        check(dc && sc===~dc && pe, "SN75162B SC = NOT DC, device mode and SN75160B PE");
        axr(R_RX,v); check(v[31] && v[11] && v[10], "GET after clear is an ordered token");
        c_send(8'h25,1,0);
        c_send(8'h41,0,0); c_send(8'h08,1,0); c_send(8'h08,1,0); c_send(8'h42,0,1);
        axr(R_RXCNT,v); check(v=='h10004,"two GETs, two bytes, one END");
        axr(R_RX,v); check(v[11:0]=='h041,"first byte before GET");
        axr(R_RX,v); check(v[11:0]=='h808,"first GET");
        axr(R_RX,v); check(v[11:0]=='h808,"second GET");
        axr(R_RX,v); check(v[11:0]=='h342,"last byte with EOI");
        repeat(8) c_send(8'h61,0,0);
        fork
            c_send(8'h08,1,0);
            begin
                #4000;
                check(!ndac_n && !nrfd_n && !dav_n,"GET held while RX full");
                axr(R_RX,v);
            end
        join
        check(!timeout,"GET resumed after RX pop");
        repeat(7) axr(R_RX,v);
        axr(R_RX,v); check(v[11:0]=='h808,"held GET stored once");
        repeat(8) c_send(8'h61,0,0);
        c_send(8'h14,1,0); axr(13,v2);
        axr(R_RXCNT,v); check(!timeout && !v,"DCL independent of full RX");
        c_send(8'h14,1,0); axw(13,v2);
        axr(R_STATUS,v); check(v[8],"stale clear ack rejected");
        axr(13,v); axw(13,v); axw(R_EV,255);

        // ---- menu address overrides switches ----
        axw(R_ADDR, 32'h27);
        c_send(8'h3F, 1, 0); c_send(8'h27, 1, 0);
        axr(R_STATUS, v); check(v[0] == 1, "menu address 7 addresses the device");
        c_send(8'h3F, 1, 0); c_send(8'h25, 1, 0);
        axr(R_STATUS, v); check(v[0] == 0, "switch address 5 no longer valid");
        axw(R_ADDR, 32'h00);
        c_send(8'h3F, 1, 0); c_send(8'h25, 1, 0); c_send(8'h45, 1, 0);   // listen + talk 5

        // ---- IFC ----
        c_send(8'h25, 1, 0); // MLA must release TADS without UNT
        c_send(8'h58, 0, 0);
        axr(R_RXCNT,v); check(!timeout && v[15:0]==1,"byte present before IFC");
        c_send(8'h45,1,0);
        c_ifc = 0; #1000; c_ifc = 1; #200;
        axr(R_STATUS, v); check(v[0] == 0 && v[1] == 0, "IFC clears LADS/TADS");
        axr(R_RXCNT, v); check(v[15:0] == 1, "IFC preserves RX");
        axr(R_RX,v); check(v[7:0]==8'h58,"IFC is not DCL");
        axr(R_EV, v); check(v[3] == 1, "event: IFC");

        // ---- REN false -> local ----
        c_ren = 1; #1000;                                    // t4 < 100 us (488.1); REN filter 0.5 us
        axr(R_STATUS, v); check(v[3] == 0, "REN false -> local");

        // ---- RL1: all transitions with REN, MLA, GTL, LLO and the local key (rtl) ----
        // GTL is addressed (acts only with LADS); LLO is universal; rtl is ignored in lockout
        c_send(8'h3F, 1, 0); c_send(8'h25, 1, 0);           // UNL, MLA without REN
        rl(0, 0, "RL: MLA without REN stays LOCS");
        c_send(8'h11, 1, 0);                                // LLO without REN
        rl(0, 0, "RL: LLO without REN ignored (LOCS)");
        ren_set(1);
        rl(0, 0, "RL: REN alone does not leave LOCS");
        c_send(8'h3F, 1, 0); c_send(8'h11, 1, 0);           // UNL, LLO
        rl(0, 1, "RL: LLO -> LWLS (local with lockout)");
        rtl_key;
        rl(0, 1, "RL: local key in LWLS: no change");
        c_send(8'h25, 1, 0);                                // MLA
        rl(1, 1, "RL: MLA in LWLS -> RWLS");
        rtl_key;
        rl(1, 1, "RL: local key in RWLS ignored (lockout)");
        c_send(8'h01, 1, 0);                                // GTL, addressed
        rl(0, 1, "RL: GTL in RWLS -> LWLS (lockout kept)");
        c_send(8'h25, 1, 0); c_send(8'h3F, 1, 0); c_send(8'h01, 1, 0);   // MLA, UNL, GTL unaddressed
        rl(1, 1, "RL: GTL when not addressed ignored (RWLS)");
        ren_set(0);
        rl(0, 0, "RL: REN false in RWLS -> LOCS, lockout cleared");
        ren_set(1);
        c_send(8'h25, 1, 0);
        rl(1, 0, "RL: MLA with REN -> REMS");
        c_send(8'h3F, 1, 0); c_send(8'h01, 1, 0);           // UNL, GTL
        rl(1, 0, "RL: GTL when not addressed ignored (REMS)");
        rtl_key;
        rl(0, 0, "RL: local key in REMS -> LOCS");
        c_send(8'h25, 1, 0); c_send(8'h01, 1, 0);           // MLA, GTL
        rl(0, 0, "RL: MLA then GTL -> REMS -> LOCS");
        c_send(8'h25, 1, 0); c_send(8'h11, 1, 0);           // MLA, LLO
        rl(1, 1, "RL: LLO in REMS -> RWLS");
        c_ifc = 0; #1000; c_ifc = 1; #200;
        rl(1, 1, "RL: IFC does not change RL (RWLS kept)");
        ren_set(0);
        rl(0, 0, "RL: REN false in RWLS -> LOCS");
        ren_set(1); c_send(8'h25, 1, 0);
        rl(1, 0, "RL: REMS again");
        ren_set(0);
        rl(0, 0, "RL: REN false in REMS -> LOCS");
        ren_set(1); c_send(8'h3F, 1, 0); c_send(8'h11, 1, 0); ren_set(0);
        rl(0, 0, "RL: REN false in LWLS -> LOCS");

        // ---- review CR-06: address 31 is not a GPIB address (IEEE 488.1) ----
        c_ifc = 0; #1000; c_ifc = 1; #200;                    // all idle
        c_send(8'h45, 1, 0);                                  // MTA 5 (switches)
        axr(R_STATUS, v); check(v[1], "MTA 5: talker before the address change");
        axw(R_ADDR, 32'h3F);                                  // register address 31 (override bit 5)
        c_send(8'h5F, 1, 0);                                  // UNT = would-be MTA 31
        axr(R_STATUS, v); check(!v[1], "address 31: 5Fh is UNT and clears TADS, never MTA");
        c_send(8'h3F, 1, 0);                                  // UNL = would-be MLA 31
        axr(R_STATUS, v); check(!v[0], "address 31: 3Fh is UNL, never MLA");
        axw(R_ADDR, 32'h00);                                  // back to the switches (5)
        c_send(8'h25, 1, 0); axr(R_STATUS, v); check(v[0], "back to address 5: MLA 5 accepted");
        c_send(8'h3F, 1, 0);

        check(!srq_mis, "srq_o always equals the SRQ line (ZO)");
        check(!llo_noren, "LLO never set while REN is false (not even for one clock)");
        if (errors == 0) $display("RESULT PASS"); else $display("RESULT FAIL errors=%0d", errors);
        $finish;
    end
endmodule
