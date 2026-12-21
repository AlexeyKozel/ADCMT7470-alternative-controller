// Included by tb_afe_gp0 with the generated 1:3 AXI interconnect.
    wire [31:0] gaw, gar, gw, gr;
    wire [3:0] gs;
    wire [2:0] gap, grp;
    wire gav, gaa, gwv, gwa, gbv, gbr, grv, gra, gvalid, grr;
    wire [1:0] gbresp, grresp;
    wire dma_ar, dma_aw, dma_w;
    // The DMA control port is idle in this simulation. Detect misrouting.
    always @(posedge clk) if (resetn && (dma_ar || dma_aw || dma_w))
        $fatal(1,"unexpected access to S2MM");
    system_ps7_axi_periph_0 fabric(
        .ACLK(clk),.ARESETN(resetn),.S00_ACLK(clk),.S00_ARESETN(resetn),
        .M00_ACLK(clk),.M00_ARESETN(resetn),.M01_ACLK(clk),.M01_ARESETN(resetn),
        .M02_ACLK(clk),.M02_ARESETN(resetn),
        .M01_AXI_arvalid(dma_ar),.M01_AXI_awvalid(dma_aw),.M01_AXI_wvalid(dma_w),
        .M01_AXI_awready(1'b0),.M01_AXI_wready(1'b0),.M01_AXI_arready(1'b0),
        .M01_AXI_bvalid(1'b0),.M01_AXI_bresp(2'b0),.M01_AXI_rvalid(1'b0),
        .M01_AXI_rdata(32'b0),.M01_AXI_rresp(2'b0),
        .S00_AXI_awid(id),.S00_AXI_awaddr(aw),.S00_AXI_awlen(4'd0),.S00_AXI_awsize(3'd2),
        .S00_AXI_awburst(2'b01),.S00_AXI_awlock(2'd0),.S00_AXI_awcache(4'd0),
        .S00_AXI_awprot(3'd0),.S00_AXI_awqos(4'd0),.S00_AXI_awvalid(av),.S00_AXI_awready(aa),
        .S00_AXI_wid(id),.S00_AXI_wdata(data),.S00_AXI_wstrb(lanes),.S00_AXI_wlast(1'b1),
        .S00_AXI_wvalid(wv),.S00_AXI_wready(wa),
        .S00_AXI_bid(bid),.S00_AXI_bvalid(bv),.S00_AXI_bresp(resp),.S00_AXI_bready(br),
        .S00_AXI_arid(id),.S00_AXI_araddr(ar),.S00_AXI_arlen(4'd0),.S00_AXI_arsize(3'd2),
        .S00_AXI_arburst(2'b01),.S00_AXI_arlock(2'd0),.S00_AXI_arcache(4'd0),
        .S00_AXI_arprot(3'd0),.S00_AXI_arqos(4'd0),.S00_AXI_arvalid(rv),.S00_AXI_arready(ra),
        .S00_AXI_rid(rid),.S00_AXI_rdata(result),.S00_AXI_rresp(rresp),.S00_AXI_rlast(last),
        .S00_AXI_rvalid(valid),.S00_AXI_rready(rr),
        .M00_AXI_awaddr(maw),.M00_AXI_awprot(map),.M00_AXI_awvalid(mav),.M00_AXI_awready(maa),
        .M00_AXI_wdata(mw),.M00_AXI_wstrb(ms),.M00_AXI_wvalid(mwv),.M00_AXI_wready(mwa),
        .M00_AXI_bvalid(mbv),.M00_AXI_bresp(mbresp),.M00_AXI_bready(mbr),
        .M00_AXI_araddr(mar),.M00_AXI_arprot(mrp),.M00_AXI_arvalid(mrv),.M00_AXI_arready(mra),
        .M00_AXI_rdata(mr),.M00_AXI_rresp(mrresp),.M00_AXI_rvalid(mvalid),.M00_AXI_rready(mrr),
        .M02_AXI_awaddr(gaw),.M02_AXI_awprot(gap),.M02_AXI_awvalid(gav),.M02_AXI_awready(gaa),
        .M02_AXI_wdata(gw),.M02_AXI_wstrb(gs),.M02_AXI_wvalid(gwv),.M02_AXI_wready(gwa),
        .M02_AXI_bvalid(gbv),.M02_AXI_bresp(gbresp),.M02_AXI_bready(gbr),
        .M02_AXI_araddr(gar),.M02_AXI_arprot(grp),.M02_AXI_arvalid(grv),.M02_AXI_arready(gra),
        .M02_AXI_rdata(gr),.M02_AXI_rresp(grresp),.M02_AXI_rvalid(gvalid),.M02_AXI_rready(grr));
    reg [7:0] dio=8'hff;
    reg atn=1, dav=1, eoi=1, ndac=1, nrfd=1;
    wire [7:0] dout;
    wire oe_tx, oe_hs, oe_eoi;
    wire te, pe, dc, sc, dav_o, nrfd_o, ndac_o, eoi_o, get, gp_irq;
    gpib_axi bus(.s_axi_aclk(clk),.s_axi_aresetn(resetn),
        .s_axi_awaddr(gaw[11:0]),.s_axi_awprot(gap),.s_axi_awvalid(gav),.s_axi_awready(gaa),
        .s_axi_wdata(gw),.s_axi_wstrb(gs),.s_axi_wvalid(gwv),.s_axi_wready(gwa),
        .s_axi_bvalid(gbv),.s_axi_bresp(gbresp),.s_axi_bready(gbr),
        .s_axi_araddr(gar[11:0]),.s_axi_arprot(grp),.s_axi_arvalid(grv),.s_axi_arready(gra),
        .s_axi_rdata(gr),.s_axi_rresp(grresp),.s_axi_rvalid(gvalid),.s_axi_rready(grr),
        .dio_n_i(dio),.dio_n_o(dout),.atn_n(atn),.ren_n(1'b1),.ifc_n(1'b1),
        .dav_n_i(dav),.dav_n_o(dav_o),.eoi_n_i(eoi),.eoi_n_o(eoi_o),
        .nrfd_n_i(nrfd),.nrfd_n_o(nrfd_o),.ndac_n_i(ndac),.ndac_n_o(ndac_o),
        .oe_tx(oe_tx),.oe_hs(oe_hs),.oe_eoi(oe_eoi),
        .te(te),.pe(pe),.dc(dc),.sc(sc),.get_o(get),.irq(gp_irq));

    localparam integer G='h10000;
    integer gets=0;
    always @(posedge clk) if (resetn && get) gets++;
    task automatic send_byte(input [7:0] b, input command, ending);
        atn=!command; repeat(25) @(negedge clk);
        while (!nrfd_o) @(negedge clk);
        dio=~b; eoi=!ending; repeat(100) @(negedge clk);
        dav=0;
        while (!ndac_o) @(negedge clk);
        dav=1; dio='hff; eoi=1; repeat(25) @(negedge clk);
    endtask
    task automatic gpib_test;
        reg [31:0] value;
        #1; // Sample after both-edge NBA updates.
        if ({te,pe,dc,sc,gp_irq}!==5'b01100) $fatal(1,"GPIB reset TE/PE/DC/SC/IRQ=%b en=%b request=%b",{te,pe,dc,sc,gp_irq},bus.core.en,bus.core.sh_active);
        check_reg(G,32'h5a470005);
        check_reg(G+'h30,105);
        write_reg(G+'h2c,'h25,4,15,0); // use address 5 instead of 3
        write_reg(G+'h10,4,-4,15,0);
        write_reg(G+'h04,'ha03,0,15,0);
        write_reg(G+'h04,0,0,3,2);
        write_reg(G+'h44,0,0,15,2);
        check_reg(G+'h04,'ha03);
        send_byte('h25,1,0);
        send_byte('h41,0,0);
        send_byte('h08,1,0);
        send_byte('h42,0,1);
        if (!gp_irq || gets!=1 || irq || launches) $fatal(1,"GET IRQ isolation");
        check_reg(0,'h41464c02);
        check_reg(G+'h18,'h10003);
        check_reg(G+'h14,32'h80000041);
        check_reg(G+'h14,32'h80000808);
        check_reg(G+'h14,32'h80000342);
        check_reg(G+'h18,0);
        write_reg(G+'h0c,4,3,15,0);
        if (gp_irq) $fatal(1,"GET W1C");
        send_byte('h04,1,0); // SDC
        check_reg(G+'h34,1);
        write_reg(G+'h34,1,-2,15,0);
        write_reg(G+'h1c,'h15a,2,15,0);
        send_byte('h45,1,0); // without UNL
        send_byte('h08,1,0);
        send_byte('h04,1,0);
        check_reg(G+'h34,1);
        check_reg(G+'h18,0);
        if(gets!=1 || gp_irq) $fatal(1,"spurious GET/SDC after MTA");
        ndac=0; atn=1;
        while (dav_o) @(negedge clk);
        if (!te || !oe_tx || !oe_eoi || oe_hs || ~dout!==8'h5a || eoi_o) $fatal(1,"TX EOI");
        write_reg(G+'h04,'h20a03,1,15,0);
        read_reg(G+'h08,value);
        if (!value[12] || dav_o || eoi_o || ~dout!==8'h5a) $fatal(1,"unsafe flush");
        write_reg(G+'h04,'h40a03,-1,15,0);
        read_reg(G+'h08,value);
        if (value[12]) $fatal(1,"refusal latch");
        nrfd=0; ndac=1;
        while (!dav_o) @(negedge clk);
        nrfd=1; repeat(30) @(negedge clk);
        read_reg(G+'h20,value);
        if (value!==32'h02000000) $fatal(1,"TX count %h",value);
        send_byte('h25,1,0); // without UNT
        send_byte('h53,0,1);
        if (te || oe_tx || oe_eoi || !oe_hs) $fatal(1,"MLA turnaround");
        check_reg(G+'h14,32'h80000753); // first post-SDC byte + EOI
        resetn=0; repeat(12) @(negedge clk); resetn=1; repeat(12) @(negedge clk);
        check_reg(G+'h04,'ha00);
        check_reg(G+'h34,0);
        $display("GPIB PASS GP0 M02 ordered data/GET/EOI, IRQ, SDC, TX, reset");
    endtask
