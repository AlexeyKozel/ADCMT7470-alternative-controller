// Generated GP0 1:2. M01 address sentinel only, DMA IP tested in tb_result_dma.
    wire dma_ar, dma_aw, dma_w, dma_rready;
    wire [31:0] dma_addr;
    reg dma_valid=0;
    integer dma_reads=0;
    always @(posedge clk) begin
        if (resetn && (dma_aw || dma_w)) $fatal(1,"unexpected DMA write");
        if (dma_valid && dma_rready) dma_valid<=0;
        if (resetn && dma_ar && !dma_valid) begin
            if (dma_addr!==32'h40400034) $fatal(1,"M01 address %h",dma_addr);
            dma_reads<=dma_reads+1;
            dma_valid<=1;
        end
    end
    system_ps7_axi_periph_0 fabric(
        .ACLK(clk),.ARESETN(resetn),.S00_ACLK(clk),.S00_ARESETN(resetn),
        .M00_ACLK(clk),.M00_ARESETN(resetn),.M01_ACLK(clk),.M01_ARESETN(resetn),
        .M01_AXI_arvalid(dma_ar),.M01_AXI_awvalid(dma_aw),.M01_AXI_wvalid(dma_w),
        .M01_AXI_awready(1'b0),.M01_AXI_wready(1'b0),.M01_AXI_arready(!dma_valid),
        .M01_AXI_bvalid(1'b0),.M01_AXI_bresp(2'b0),.M01_AXI_rvalid(dma_valid),
        .M01_AXI_araddr(dma_addr),.M01_AXI_rready(dma_rready),
        .M01_AXI_rdata(32'h74700034),.M01_AXI_rresp(2'b0),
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
        .M00_AXI_rdata(mr),.M00_AXI_rresp(mrresp),.M00_AXI_rvalid(mvalid),.M00_AXI_rready(mrr));
