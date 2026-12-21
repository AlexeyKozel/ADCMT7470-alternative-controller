// Source, DMA and a backpressured AXI4 DDR sink. No PS behavioural shortcuts.
`timescale 1ns/1ps
module tb_result_dma;
    reg clk=0, resetn=0;
    always #10 clk=~clk;
    reg config_p=0, enable=1, launch=0, cancel=0, ev=0;
    reg [31:0] header=0,payload=0;
    reg [63:0] stamp=0;
    reg [6:0] n=0;
    wire [31:0] status,receipt;
    wire [63:0] data;
    wire valid,ready,last,stream_resetn;
    result_banks dut(.clk(clk),.rst(!resetn || !stream_resetn),
        .configure(config_p),.enable(enable),.launch(launch),.cancel(cancel),
        .count(n),.epoch(32'd31),.serial(32'd47),.evt_we(ev),
        .header(header),.payload(payload),.stamp(stamp),
        .status(status),.receipt(receipt),.valid(valid),.data(data),.ready(ready),.last(last));
    integer seen=0,expected=0,packets=0,overlap=0;
    reg [63:0] words[0:1023];
    reg [64:0] prev;
    reg stalled=0;
    always @(posedge clk) begin
        if (stalled && (!valid || {last,data}!==prev)) $fatal(1,"unstable stream");
        stalled<=valid && !ready;
        prev<={last,data};
        if (valid && ready) begin
            if (dut.beats!=0) overlap=overlap+1;
            if (data!==words[seen] || seen>=expected) $fatal(1,"beat %d",seen);
            seen=seen+1;
            if (last) packets=packets+1;
        end
    end
    task automatic send(input integer kind,id,y,input [63:0] t);
        header=(kind<<24)|id; payload=y; stamp=t; ev=1;
        @(negedge clk); ev=0;
    endtask
    task automatic fill(input integer size,tag);
        integer i;
        reg [63:0] t;
        n=size; launch=1; @(negedge clk); launch=0;
        for (i=0;i<size;i=i+1) begin
            t=64'h1fffffffe+i*2000;
            send(5,10*i,(tag<<8)|i,t-200);
            send(19,10*i+8,0,t);
            send(16,10*i+9,tag*100+i,t+1101);
            words[expected]={payload,header};
            words[expected+1]=t+1101;
            words[expected+2]={32'd47,32'd31};
            words[expected+3]={32'd1101,tag[23:0],i[7:0]};
            expected=expected+4;
            repeat(5) @(negedge clk);
        end
    endtask
`ifdef DMA_IP
    reg av=0,wv=0;
    reg [9:0] a;
    reg [31:0] w;
    wire ar,wr,bv,irq;
    wire [1:0] resp;
    wire [31:0] addr;
    wire [7:0] len,strobe;
    wire [2:0] size;
    wire [1:0] burst;
    wire [63:0] wd;
    wire awv,wdv,wl,br;
    reg bvalid=0;
    integer left=0,ddr=0,aw_next=0,cycles=0;
    wire awready=left==0 && !bvalid && cycles%5!=1;
    wire wready=left!=0 && cycles%3!=0;
    `ifdef S9_HP
    wire [31:0] xaddr;
    wire [63:0] xdata;
    wire [7:0] xlen, xstrb;
    wire [2:0] xsize, xprot;
    wire [3:0] xcache;
    wire [1:0] xburst, xresp;
    wire xav, xar, xwv, xwr, xlast, xbv, xbr;
    assign len[7:4]=0;
    system_dma_hp_0 hp(.ACLK(clk),.ARESETN(resetn),.S00_ACLK(clk),.S00_ARESETN(resetn),
        .M00_ACLK(clk),.M00_ARESETN(resetn),
        .S00_AXI_awaddr(xaddr),.S00_AXI_awlen(xlen),.S00_AXI_awsize(xsize),
        .S00_AXI_awburst(xburst),.S00_AXI_awcache(xcache),.S00_AXI_awprot(xprot),
        .S00_AXI_awvalid(xav),.S00_AXI_awready(xar),
        .S00_AXI_wdata(xdata),.S00_AXI_wstrb(xstrb),.S00_AXI_wlast(xlast),
        .S00_AXI_wvalid(xwv),.S00_AXI_wready(xwr),.S00_AXI_bresp(xresp),
        .S00_AXI_bvalid(xbv),.S00_AXI_bready(xbr),
        .M00_AXI_awaddr(addr),.M00_AXI_awlen(len[3:0]),.M00_AXI_awsize(size),
        .M00_AXI_awburst(burst),.M00_AXI_awvalid(awv),.M00_AXI_awready(awready),
        .M00_AXI_wdata(wd),.M00_AXI_wstrb(strobe),.M00_AXI_wlast(wl),
        .M00_AXI_wvalid(wdv),.M00_AXI_wready(wready),.M00_AXI_bresp(2'b00),
        .M00_AXI_bvalid(bvalid),.M00_AXI_bready(br));
    `endif
    system_axi_dma_0 dma(.s_axi_lite_aclk(clk),.m_axi_s2mm_aclk(clk),.axi_resetn(resetn),
        .s_axi_lite_awvalid(av),.s_axi_lite_awready(ar),.s_axi_lite_awaddr(a),
        .s_axi_lite_wvalid(wv),.s_axi_lite_wready(wr),.s_axi_lite_wdata(w),
        .s_axi_lite_bvalid(bv),.s_axi_lite_bready(1'b1),.s_axi_lite_bresp(resp),
        .s_axi_lite_arvalid(1'b0),.s_axi_lite_araddr(10'd0),.s_axi_lite_rready(1'b1),
`ifdef S9_HP
        .m_axi_s2mm_awaddr(xaddr),.m_axi_s2mm_awlen(xlen),.m_axi_s2mm_awsize(xsize),
        .m_axi_s2mm_awcache(xcache),.m_axi_s2mm_awprot(xprot),
        .m_axi_s2mm_awburst(xburst),.m_axi_s2mm_awvalid(xav),.m_axi_s2mm_awready(xar),
        .m_axi_s2mm_wdata(xdata),.m_axi_s2mm_wstrb(xstrb),.m_axi_s2mm_wlast(xlast),
        .m_axi_s2mm_wvalid(xwv),.m_axi_s2mm_wready(xwr),.m_axi_s2mm_bresp(xresp),
        .m_axi_s2mm_bvalid(xbv),.m_axi_s2mm_bready(xbr),
`else
        .m_axi_s2mm_awaddr(addr),.m_axi_s2mm_awlen(len),.m_axi_s2mm_awsize(size),
        .m_axi_s2mm_awburst(burst),.m_axi_s2mm_awvalid(awv),.m_axi_s2mm_awready(awready),
        .m_axi_s2mm_wdata(wd),.m_axi_s2mm_wstrb(strobe),.m_axi_s2mm_wlast(wl),
        .m_axi_s2mm_wvalid(wdv),.m_axi_s2mm_wready(wready),.m_axi_s2mm_bresp(2'b00),
        .m_axi_s2mm_bvalid(bvalid),.m_axi_s2mm_bready(br),
`endif
        .s_axis_s2mm_tdata(data),.s_axis_s2mm_tkeep(8'hff),.s_axis_s2mm_tvalid(valid),
        .s_axis_s2mm_tready(ready),.s_axis_s2mm_tlast(last),
        .s2mm_prmry_reset_out_n(stream_resetn),.s2mm_introut(irq));
    always @(posedge clk) begin
        cycles<=cycles+1;
        if (awv && awready) begin
            if (addr!==aw_next || size!==3 || burst!==1 || len>=16) $fatal(1,"AW %h %d",addr,len);
            left<=len+1; aw_next<=aw_next+8*(len+1);
        end
        if (wdv && wready) begin
            if (strobe!==255 || wd!==words[ddr] || wl!==(left==1)) $fatal(1,"DDR %d",ddr);
            ddr<=ddr+1; left<=left-1;
            if (wl) bvalid<=1;
        end
        if (bvalid && br) bvalid<=0;
    end
    task automatic write_reg(input [9:0] off,input [31:0] v);
        a=off; w=v; av=1; wv=1;
        fork
            begin do @(posedge clk); while(!ar); @(negedge clk); av=0; end
            begin do @(posedge clk); while(!wr); @(negedge clk); wv=0; end
        join
        while(!bv) @(negedge clk);
        if(resp!==0) $fatal(1,"DMA lite");
        @(negedge clk);
    endtask
    task automatic transfer(input integer count,tag);
        aw_next='h100000+tag*4096;
        write_reg('h48,aw_next);
        write_reg('h58,count*32);
        fill(count,tag);
        wait(irq); @(negedge clk);
        if (ddr!=expected || seen!=expected || status[5:1] || receipt[6:0]!=count ||
            receipt[31:16]!=tag || receipt[7]!=(tag-1)%2) $fatal(1,"packet %d %h",tag,receipt);
        write_reg('h34,'h1000);
        wait(!irq); @(negedge clk);
    endtask
`else
    reg drain=0;
    integer cycle=0;
    always @(posedge clk) cycle<=cycle+1;
    assign stream_resetn=resetn;
    assign ready=drain && (cycle%7<3);
`endif
    initial begin
        repeat(30) @(negedge clk); resetn=1;
        repeat(100) @(negedge clk);
`ifdef DMA_IP
        write_reg('h30,'h1001);
        wait(stream_resetn); repeat(10) @(negedge clk);
`endif
        config_p=1; @(negedge clk); config_p=0;
`ifdef DMA_IP
        transfer(1,1); transfer(23,2); transfer(64,3);
        if (packets!=3 || ddr!=352) $fatal(1,"missing DDR");
`ifdef S9_HP
        $display("HP0 PASS generated AXI4 to AXI3 converter");
`endif
        $display("RESULT PASS AXI DMA S2MM 352 DDR beats, 3 IRQ");
`else
        fill(64,1); fill(23,2);
        if(status[4:3]!=3 || !valid) $fatal(1,"two banks");
        launch=1; @(negedge clk); launch=0;
        if (!status[2]) $fatal(1,"overwrite not blocked");
        drain=1; wait(packets==2); repeat(4) @(negedge clk);
        if (seen!=expected || receipt!=32'h20097) $fatal(1,"order");
        enable=0; config_p=1; @(negedge clk); enable=1; @(negedge clk); config_p=0;
        drain=0;
        fill(64,3);
        drain=1;
        fill(64,4);
        wait(packets==4); repeat(4) @(negedge clk);
        if (!overlap || seen!=expected || receipt!=32'h400c0)
            $fatal(1,"concurrent fill/drain");
        $display("simultaneous AXIS reads / BRAM writes: %d",overlap);
        n=2; launch=1; @(negedge clk); launch=0;
        send(5,0,9,0); send(19,8,0,10); send(16,9,42,30);
        @(negedge clk); cancel=1; @(negedge clk); cancel=0;
        repeat(10) @(negedge clk);
        if (receipt!=32'h400c0) $fatal(1,"partial transfer");
        if (!status[2] || valid || status[1]) $fatal(1,"cancel");
        $display("RESULT PASS double bank, backpressure, overrun and cancellation");
`endif
        $finish;
    end
    initial begin #2000000; $fatal(1,"timeout"); end
endmodule
