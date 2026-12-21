// Direct AXI-Lite corner cases which the GP0 converter may serialize.
`timescale 1ns/1ps
module tb_gpib_axi;
    reg clk=0, resetn=0;
    always #10 clk=~clk;
    reg [11:0] aw,ar;
    reg [31:0] wd;
    reg [3:0] mask;
    reg av=0,wv=0,rv=0,br=0,rr=0;
    wire aa,wa,ra,bv,valid,irq;
    wire [31:0] result;
    wire [1:0] resp,rresp;
    gpib_axi dut(.s_axi_aclk(clk),.s_axi_aresetn(resetn),
        .s_axi_awaddr(aw),.s_axi_awprot(3'd0),.s_axi_awvalid(av),.s_axi_awready(aa),
        .s_axi_wdata(wd),.s_axi_wstrb(mask),.s_axi_wvalid(wv),.s_axi_wready(wa),
        .s_axi_bvalid(bv),.s_axi_bresp(resp),.s_axi_bready(br),
        .s_axi_araddr(ar),.s_axi_arprot(3'd0),.s_axi_arvalid(rv),.s_axi_arready(ra),
        .s_axi_rdata(result),.s_axi_rresp(rresp),.s_axi_rvalid(valid),.s_axi_rready(rr),
        .dio_n_i(8'hff),.atn_n(1'b1),.ifc_n(1'b1),.ren_n(1'b1),
        .dav_n_i(1'b1),.eoi_n_i(1'b1),.nrfd_n_i(1'b1),.ndac_n_i(1'b1),.irq(irq));

    integer writes=0,reads=0;
    always @(posedge clk) begin
        if (dut.wr) writes++;
        if (dut.rd) reads++;
        if (dut.wr && dut.rd) $fatal(1,"register bus collision");
    end
    task automatic put(input integer a,d,m,skew,err);
        fork
            begin
                if(skew>0) repeat(skew) @(negedge clk);
                aw=a; av=1;
                do @(posedge clk); while(!aa);
                @(negedge clk); av=0; aw='x;
            end
            begin
                if(skew<0) repeat(-skew) @(negedge clk);
                wd=d; mask=m; wv=1;
                do @(posedge clk); while(!wa);
                @(negedge clk); wv=0; wd='x; mask='x;
            end
        join
        while(!bv) @(negedge clk);
        repeat(5) begin
            if (bv!==1 || resp!==err[1:0]) $fatal(1,"bad B %h %h",a,resp);
            @(negedge clk);
        end
        br=1; @(negedge clk); br=0;
    endtask
    task automatic readback(input integer a,d,err);
        ar=a; rv=1;
        do @(posedge clk); while(!ra);
        @(negedge clk); rv=0; ar='x;
        while(!valid) @(negedge clk);
        repeat(7) begin
            if (valid!==1 || result!==d || rresp!==err[1:0]) $fatal(1,"bad R %h %h",a,result);
            @(negedge clk);
        end
        rr=1; @(negedge clk); rr=0;
    endtask
    initial begin
        repeat(4) @(negedge clk); resetn=1;
        readback(0,'h5a470005,0);
        fork
            put(4,'ha03,15,0,0);
            readback(4,'ha03,0);
        join
        for(integer m=0;m<15;m++) put('h1c,'h1aa,m,m-7,2);
        for(integer k=1;k<4;k++) begin
            put('h1c+k,'h1aa,15,2,2);
            readback('h14+k,0,2);
        end
        put(0,1,15,-3,2);
        put('h41c,1,15,3,2);
        readback('h1c,0,2);
        readback('h054,0,2);
        if(writes!=1 || reads!=2) $fatal(1,"invalid operation reached core");
        put('h1c,'h15a,15,-3,0);
        put('h1c,'h15b,15,3,0);
        readback('h20,'h01fe0002,0);
        if(writes!=3 || reads!=3) $fatal(1,"repeated register strobe");
        // Discard one pending channel on each reset.
        av=1; aw=4; @(negedge clk); av=0; resetn=0; @(negedge clk); resetn=1;
        wv=1; wd=1; mask=15; @(negedge clk); wv=0;
        repeat(3) @(negedge clk);
        if(bv || writes!=3) $fatal(1,"stale AW");
        resetn=0; @(negedge clk); resetn=1;
        av=1; aw=4; @(negedge clk); av=0; repeat(3) @(negedge clk);
        if(bv || writes!=3) $fatal(1,"stale W");
        // Discard the intentionally unmatched AW before testing T1.
        resetn=0; repeat(2) @(negedge clk); resetn=1;
        put('h30,0,15,1,0);
        readback('h30,105,0);
        put('h30,104,15,-1,0);
        readback('h30,105,0);
        put('h30,65535,15,0,0);
        readback('h30,65535,0);
        $display("RESULT PASS GPIB AXI split/stall/overlap/SLVERR/reset");
        $finish;
    end
    initial begin #100000; $fatal(1,"timeout"); end
endmodule
