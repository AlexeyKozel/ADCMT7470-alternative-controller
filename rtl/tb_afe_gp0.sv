`timescale 1ns/1ps
// GP0-facing AXI3 master model. The protocol converter is the actual generated IP.
module tb_afe_gp0;
    reg clk=0, resetn=0;
    always #10 clk=~clk;
    reg [31:0] aw, ar, data;
    reg [3:0] lanes;
    reg [11:0] id=12'h800;
    reg av=0, wv=0, rv=0, br=0, rr=0;
    wire aa, wa, ra, bv, valid, last;
    wire [31:0] result;
    wire [11:0] bid, rid;
    wire [1:0] resp, rresp;
    wire [31:0] maw, mar, mw, mr;
    wire [3:0] ms;
    wire [2:0] map, mrp;
    wire mav, maa, mwv, mwa, mbv, mbr, mrv, mra, mvalid, mrr;
    wire [1:0] mbresp, mrresp;
    wire irq, trg, complete_pin;
    reg ext=0, addt=1;
    integer completions=0;
    always @(posedge complete_pin) if (resetn) completions=completions+1;
    localparam [31:0] BASE=32'h43c00000;

`ifdef S9_SYSTEM
    `include "tb_s9_gp0.svh"
`elsif GPIB_SYSTEM
    `include "gp0_fabric.svh"
`else
    system_ps7_axi_periph_imp_auto_pc_0 converter(
        .aclk(clk),.aresetn(resetn),
        .s_axi_awid(id),.s_axi_awaddr(aw),.s_axi_awlen(4'd0),.s_axi_awsize(3'd2),
        .s_axi_awburst(2'b01),.s_axi_awlock(2'd0),.s_axi_awcache(4'd0),
        .s_axi_awprot(3'd0),.s_axi_awqos(4'd0),.s_axi_awvalid(av),.s_axi_awready(aa),
        .s_axi_wid(id),.s_axi_wdata(data),.s_axi_wstrb(lanes),.s_axi_wlast(1'b1),
        .s_axi_wvalid(wv),.s_axi_wready(wa),
        .s_axi_bid(bid),.s_axi_bvalid(bv),.s_axi_bresp(resp),.s_axi_bready(br),
        .s_axi_arid(id),.s_axi_araddr(ar),.s_axi_arlen(4'd0),.s_axi_arsize(3'd2),
        .s_axi_arburst(2'b01),.s_axi_arlock(2'd0),.s_axi_arcache(4'd0),
        .s_axi_arprot(3'd0),.s_axi_arqos(4'd0),.s_axi_arvalid(rv),.s_axi_arready(ra),
        .s_axi_rid(rid),.s_axi_rdata(result),.s_axi_rresp(rresp),.s_axi_rlast(last),
        .s_axi_rvalid(valid),.s_axi_rready(rr),
        .m_axi_awaddr(maw),.m_axi_awprot(map),.m_axi_awvalid(mav),.m_axi_awready(maa),
        .m_axi_wdata(mw),.m_axi_wstrb(ms),.m_axi_wvalid(mwv),.m_axi_wready(mwa),
        .m_axi_bvalid(mbv),.m_axi_bresp(mbresp),.m_axi_bready(mbr),
        .m_axi_araddr(mar),.m_axi_arprot(mrp),.m_axi_arvalid(mrv),.m_axi_arready(mra),
        .m_axi_rdata(mr),.m_axi_rresp(mrresp),.m_axi_rvalid(mvalid),.m_axi_rready(mrr));

`endif
    wire [63:0] stream_data;
    wire stream_valid, stream_last;
    integer word_index=0;
    reg [63:0] stream[0:15];
    always @(posedge clk) begin
        if (!resetn) word_index<=0;
        else if (stream_valid) begin
            if (stream_last !== (word_index%8==7)) $fatal(1,"bad TLAST");
            stream[word_index]<=stream_data;
            word_index<=word_index+1;
        end
    end
    afe_link #(.RESULT_DMA(1)) dut(.dma_resetn(resetn),.m_axis_tready(1'b1),
        .m_axis_tdata(stream_data),.m_axis_tvalid(stream_valid),.m_axis_tlast(stream_last),.s_axi_aclk(clk),.s_axi_aresetn(resetn),
        .s_axi_awaddr(maw[11:0]),.s_axi_awprot(map),.s_axi_awvalid(mav),.s_axi_awready(maa),
        .s_axi_wdata(mw),.s_axi_wstrb(ms),.s_axi_wvalid(mwv),.s_axi_wready(mwa),
        .s_axi_bvalid(mbv),.s_axi_bresp(mbresp),.s_axi_bready(mbr),
        .s_axi_araddr(mar[11:0]),.s_axi_arprot(mrp),.s_axi_arvalid(mrv),.s_axi_arready(mra),
        .s_axi_rdata(mr),.s_axi_rresp(mrresp),.s_axi_rvalid(mvalid),.s_axi_rready(mrr),
        .irq(irq),.adtrg_n_o(trg),.addt_i(addt),.stdt_i(1'b1),.safe_req(1'b0),
        .ext_i(ext),.complete_o(complete_pin),.line_i(1'b0));

    integer launches=0;
    always @(negedge trg) if (resetn) launches=launches+1;
    task automatic write_reg(input integer offset,value,skew,mask,expected);
        id=id+1;
        fork
            begin
                if (skew>0) repeat(skew) @(negedge clk);
                aw=BASE+offset; av=1;
                do @(posedge clk); while (aa!==1);
                @(negedge clk); av=0;
            end
            begin
                if (skew<0) repeat(-skew) @(negedge clk);
                data=value; lanes=mask; wv=1;
                do @(posedge clk); while (wa!==1);
                @(negedge clk); wv=0;
            end
        join
        while (bv!==1) @(negedge clk);
        repeat(4) begin
            if (bv!==1 || bid!==id || resp!==expected[1:0]) $fatal(1,"B %h %h %h",offset,bid,resp);
            @(negedge clk);
        end
        br=1; @(negedge clk); br=0;
    endtask
    task automatic read_reg(input integer offset,output reg [31:0] sample);
        id=id+1; ar=BASE+offset; rv=1;
        do @(posedge clk); while (ra!==1);
        @(negedge clk); rv=0;
        while (valid!==1) @(negedge clk);
        sample=result;
        repeat(5) begin
            if (valid!==1 || rid!==id || rresp!==0 || last!==1 || result!==sample)
                $fatal(1,"R %h got %h want %h",offset,result,sample);
            @(negedge clk);
        end
        rr=1; @(negedge clk); rr=0;
    endtask
    task automatic check_reg(input integer offset,expected);
        reg [31:0] sample;
        read_reg(offset,sample);
        if (sample!==expected) $fatal(1,"R %h got %h want %h",offset,sample,expected);
    endtask
    // Transport-only check. The relay transitions are exercised in tb_afe_seq.
    task automatic inject(input [31:0] value);
        reg [33:0] bits;
        integer h;
        bits={1'b0,value,1'b0};
        @(negedge trg);
        #5000;
        for (h=0;h<68;h=h+1) begin
            if (h%2==0 || bits[33-h/2]) addt=~addt;
            #333.333;
        end
        addt=1;
    endtask
    integer serial;
    task automatic checked_write(input integer offset,value,skew,mask,expected);
        write_reg(offset+'h800,value,skew,mask,0);
        serial=(serial+1)&65535;
        check_reg('h94,((expected!=0) ? 32'h80000000 : 0)|(offset<<16)|serial);
    endtask

    task automatic pair_transport(input integer cancel,az);
        integer tag,k,base,total,idx;
        reg [31:0] header;
        base=launches;
        resetn=0; repeat(12) @(negedge clk); resetn=1; repeat(12) @(negedge clk);
        completions=0; serial=0;
`ifdef GPIB_SYSTEM
        write_reg(G+'h10,4,0,15,0);
        write_reg(G+'h04,'ha03,0,15,0);
        send_byte('h23,1,0); // default address after common reset
`endif
        checked_write(8,1,0,15,0);
        check_reg('ha0,'h44530101);
        checked_write('h8c,1,0,15,0);
        checked_write('h100,4<<3,0,15,0);
        checked_write('h128,1,0,15,0);
        repeat(60) @(negedge clk);
        checked_write('h128,7,0,15,0);
        ext=1; repeat(60) @(negedge clk); ext=0;
        check_reg('h134,1);
        for (tag=1;tag<=(cancel ? 1:2);tag=tag+1) begin
            checked_write('h84,az ? 'h4017 : tag==1 ? 'h4041:'h4045,3,15,0);
            checked_write('h84,az ? 'h4018 : tag==1 ? 'h4048:'h4044,-4,15,0);
            checked_write('h98,1,0,15,0);
            checked_write('h12c,(az ? (tag==1 ? 'h80220000 : 'h80620000) : 'h80020000)|
                          (az==2 ? 'h800000 : 0)|tag,0,15,0);
`ifdef GPIB_SYSTEM
            fork
                begin
                    inject(tag*100);
                    inject(tag*100+1);
                end
                begin
                    @(negedge trg);
                    send_byte(8'h60+tag,0,1);
                    send_byte(8'h08,1,0);
                    if (!gp_irq) $fatal(1,"GET during ADDT");
                    check_reg(G+'h14,32'h80000360+tag);
                    check_reg(G+'h14,32'h80000808);
                    write_reg(G+'h0c,4,-3,15,0);
                    if (gp_irq) $fatal(1,"GPIB W1C during ADDT");
                end
            join
`else
            inject(tag*100);
            inject(tag*100+1);
`endif
            repeat(40) @(negedge clk);
            if (az) begin
                if (completions!=0) $fatal(1,"early return COMPLETE");
                repeat(17000) @(negedge clk);
            end
            check_reg('h80,(tag<<16)|'h212);
            total=az && tag==1 ? 25 : 20;
            check_reg('h18,total<<16);
            check_reg('h9c,(tag<<16)|((tag-1)<<7)|2);
            if (word_index!=tag*8) $fatal(1,"S2MM count");
            for (idx=0;idx<total;idx=idx+1) begin
                k=idx+((az && tag==2) ? 5 : 0);
                if (az==2 && k==19) begin
                    check_reg('h44,'h1000);
                    k=20;
                end else if (az==2 && k==20) k=19;
                if (k<20 && k%10==9) begin
                    read_reg('h40,header);
                    if (header[31:24]!=='h10) $fatal(1,"missing ADDT");
                    check_reg('h44,tag*100+k/10);
                    if (stream[(tag-1)*8+(k/10)*4] !== {32'(tag*100+k/10),header} ||
                        stream[(tag-1)*8+(k/10)*4+2] !== 64'h100000000 ||
                        stream[(tag-1)*8+(k/10)*4+3][31:0] !== ((tag<<8)|(k/10)))
                        $fatal(1,"GP0 and S2MM disagree");
                    check_reg('h48,stream[(tag-1)*8+(k/10)*4+1][31:0]);
                    check_reg('h4c,stream[(tag-1)*8+(k/10)*4+1][63:32]);
                end
                checked_write('h50,1,0,15,0);
            end
            if (completions!=0) $fatal(1,"early COMPLETE");
            checked_write('h134,1,0,15,0);
            checked_write('h138,tag==1 ? 'h80000001:2,0,15,0);
            checked_write('h80,0,0,15,0);
            checked_write('h98,0,0,15,0);
        end
        if (cancel) begin
            checked_write(8,3,0,15,0);
            checked_write('h138,1,0,15,2);
        end
        repeat(300) @(negedge clk);
        if (launches-base!=(cancel ? 2:4) || completions!=(cancel ? 0:1))
            $fatal(1,"pair GP0");
        if (az) $display("GP0 AZ return and reuse, DMA and COMPLETE PASS");
        else $display("GP0 P1/P8 -> P5/P4 cancel=%d COMPLETE=%d",cancel,completions);
    endtask

    reg [31:0] status,levels,word0,word1,lo,hi;
    integer count;
    initial begin
        repeat(12) @(negedge clk); resetn=1;
        repeat(12) @(negedge clk);
`ifdef GPIB_SYSTEM
        gpib_test();
`endif
`ifdef S9_SYSTEM
        check_reg(32'h40400034-BASE,32'h74700034);
        if (dma_reads!=1) $fatal(1,"M01 decode");
`endif
        check_reg(0,'h41464c02);
        check_reg(4,'h20004);
        check_reg('h1c,50000000);
        check_reg('h90,'h47503001);
        check_reg('h94,0);
        write_reg('h808,1,3,15,0);
        check_reg('h94,'h00080001);
        check_reg(8,1);
        write_reg('h888,123,-4,15,0);
        check_reg('h94,'h00880002);
        write_reg('h888,999,1,3,0);
        check_reg('h94,'h80880003);
        check_reg('h88,123);
        write_reg('h968,1,0,15,0);
        check_reg('h94,'h81680004);
        write_reg(8,1,3,15,0);
        write_reg('h88,777,-4,15,0);
        write_reg('h88,99,0,3,2);
        check_reg('h88,777);
        write_reg('h168,1,0,15,2);
        write_reg('h100,2<<3,0,15,0);
        write_reg('h128,1,0,15,0);
        write_reg('h84,'h4025,0,15,0);
        write_reg('h12c,'h80010007,0,15,0);
        write_reg('h128,2,0,15,0);
        if (launches!=0) $fatal(1,"unexpected ADTRG");
        write_reg('h128,3,0,15,0);
        @(negedge trg);
        write_reg(8,3,0,15,0);
        repeat(80) @(negedge clk);
        check_reg('h80,'h00070104);
        check_reg('h130,1);
        check_reg('h134,1);
        check_reg('h148,6);
        check_reg('h14c,0);
        check_reg('h150,'h400000);
        write_reg('h168,1,0,15,0);
        check_reg('h148,5);
        if (irq!==1 || launches!=1) $fatal(1,"cancel/irq");
        check_reg('h128,'h186);
        read_reg('hc,status);
        if (status[10]!==1) $fatal(1,"no DESYNC");
        // Clearing FAILED alone does not permit restart.
        write_reg('h80,0,0,15,0);
        write_reg('h130,1,0,15,0);
        write_reg('h128,6,0,15,2);
        // Digital recovery only. No external receiver or analog settling here.
        write_reg('h14,'h30000000,0,15,0);
        repeat(600) @(negedge clk);
        read_reg('hc,status);
        if (status[11:10]!==3 || status[3:0]!==0) $fatal(1,"ADRST %h", status);
        write_reg(8,9,0,15,0);
        repeat(10) @(negedge clk);
        read_reg('h18,levels);
        count=0;
        while (levels[31:16]!=0) begin
            read_reg('h40,word0);
            read_reg('h44,word1);
            read_reg('h48,lo);
            read_reg('h4c,hi);
            if (word0[15:0]!==count[15:0] || irq!==1) $fatal(1,"event order");
            $display("EVT %h %h %h %h",word0,word1,lo,hi);
            write_reg('h50,1,0,15,0);
            count=count+1;
            read_reg('h18,levels);
        end
        check_reg('hc,'h1840);
        if (count!=10 || irq!==0 || word0[31:24]!=='h31) $fatal(1,"IRQ after drain");
        check_reg('h148,5); // diagnostic backlog does not assert IRQ
        check_reg('h6c,0);
        write_reg('h130,0,0,15,0);
        write_reg('h128,6,0,15,2); // stale epoch
        write_reg('h130,1,0,15,0);
        write_reg('h128,6,0,15,0);
        check_reg('h128,'h180);
        write_reg('h84,'h4025,0,15,0);
        write_reg('h12c,'h80010008,0,15,0);
        write_reg('h128,2,0,15,0);
        repeat(100) @(negedge clk);
        check_reg('h134,1);
        check_reg('h128,'h193);
        if (launches!=1 || irq!==0) $fatal(1,"unrequested restart");
        write_reg('h128,3,0,15,0);
        @(negedge trg);
        check_reg('h134,2);
        if (launches!=2) $fatal(1,"missing restart");
        @(negedge clk);
        pair_transport(0,0);
        pair_transport(1,0);
`ifdef S9_SYSTEM
        pair_transport(0,1);
        pair_transport(0,2);
        if (dma_reads!=1) $fatal(1,"unexpected M01 read");
        $display("S9 PASS GP0 M00 AFE and M01 DMA address selection");
`endif
        $display("RESULT PASS AXI3 GP0 model, generated converter, BUS, cancel, journal, recovery, restart");
        $finish;
    end
    initial begin #7500000; $fatal(1,"timeout"); end
endmodule
