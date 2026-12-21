// Pin-level and counter comparison against the previous SH and T1.
`timescale 1ns/1ps
module tb_gpib_t1;
    reg clk=0, rst_n=0, wr=0, atn_n=1, ifc_n=1, ren_n=0;
    reg eoi_n_i=1, dav_n_i=1, nrfd_n_i=1, ndac_n_i=0;
    reg [7:0] dio_n_i='1;
    reg [3:0] wr_addr=0;
    reg [31:0] wr_data=0;
    wire [4:0] my_addr=3;
    wire talk_only=1, rd=0;
    wire [3:0] rd_addr=2;
    wire [31:0] rd_data, prior_data;
    wire [7:0] dio_n_o, prior_dio;
    wire oe_tx,oe_hs,oe_eoi,te,pe,dc,sc,dav_n_o,nrfd_n_o,ndac_n_o,eoi_n_o,srq_n;
    wire rem_o,srq_o,irq,get_o;
    wire [15:0] pins;
    z_gpib dut(.*);
    ref_t1_gpib gold(.rd_data(prior_data),.dio_n_o(prior_dio),
        .oe_tx(pins[0]),.oe_hs(pins[1]),.oe_eoi(pins[2]),.te(pins[3]),
        .pe(pins[4]),.dc(pins[5]),.sc(pins[6]),.dav_n_o(pins[7]),
        .nrfd_n_o(pins[8]),.ndac_n_o(pins[9]),.eoi_n_o(pins[10]),.srq_n(pins[11]),
        .rem_o(pins[12]),.srq_o(pins[13]),.irq(pins[14]),.get_o(pins[15]),.*);
    integer checks=0, interrupted=0, timed_bytes=0;
    always #10 clk=~clk;
    initial #10000000 $fatal(1,"T1 timeout");
    always @(clk) begin
        #0.1;
        if (rst_n) begin
            if ({get_o,irq,srq_o,rem_o,srq_n,eoi_n_o,ndac_n_o,nrfd_n_o,dav_n_o,
                 sc,dc,pe,te,oe_eoi,oe_hs,oe_tx,rd_data,dio_n_o,dut.t1,dut.t1_clks,
                 dut.sh,dut.src_byte,dut.src_eoi,dut.src_poll,dut.tx_rp,dut.tx_cnt,dut.ev}
             !== {pins,prior_data,prior_dio,gold.t1,gold.t1_clks,
                 gold.sh,gold.src_byte,gold.src_eoi,gold.src_poll,gold.tx_rp,gold.tx_cnt,gold.ev})
                $fatal(1,"T1 difference at %t",$time);
            checks++;
        end
    end

    task automatic put(input integer address, value);
        @(negedge clk); wr_addr=address; wr_data=value; wr=1;
        @(negedge clk); wr=0;
    endtask
    task automatic init_bus(input integer ticks);
        @(negedge clk); rst_n=0; atn_n=1; ifc_n=1; nrfd_n_i=1; ndac_n_i=0;
        repeat(3) @(negedge clk);
        rst_n=1;
        put(12,ticks);
        put(1,1);
        repeat(10) @(negedge clk);
        if (!oe_tx || !dut.ndac || dut.nrfd) $fatal(1,"initial bus");
    endtask
    task automatic finish_byte;
        ndac_n_i=1;
        wait(dav_n_o); #1;
        if (dut.tx_cnt) $fatal(1,"byte not consumed");
        ndac_n_i=0;
        repeat(8) @(negedge clk);
    endtask
    task automatic check_delay(input integer ticks, input bit update);
        realtime first;
        put(7,'h155);
        if (!dut.tx_enter) $fatal(1,"missing start");
        if (update) begin wr_addr=12; wr_data=137; wr=1; end
        @(posedge clk); first=$realtime; #1;
        wr=0;
        if (dut.t1!==ticks || !oe_tx || !oe_eoi || dio_n_o!==8'haa || eoi_n_o || !dav_n_o)
            $fatal(1,"load %d",ticks);
        repeat(ticks) begin
            @(posedge clk); #1;
            if (dio_n_o!==8'haa || eoi_n_o || !oe_tx || !oe_eoi || !dav_n_o)
                $fatal(1,"unstable data or early DAV");
        end
        if (dut.t1!==0) $fatal(1,"did not reach zero");
        @(posedge clk); #1;
        if (dav_n_o || ($realtime-first-1)!=20*(ticks+1)) $fatal(1,"late DAV");
        $display("T1 ticks=%0d DIO/EOI->DAV=%0d ns",ticks,20*(ticks+1));
        timed_bytes++;
        finish_byte();
    endtask

    // Place the filtered ATN/IFC edge one clock before, on and after the
    // last decrement. A pending head must survive and reload a full T1.
    task automatic interrupt_delay(input bit slow,input integer offset);
        integer left;
        init_bus(105); put(7,'h155);
        wait(dut.t1==105); left=(slow ? 27 : 5)+offset;
        wait(dut.t1==left); @(negedge clk);
        if (slow) ifc_n=0; else atn_n=0;
        #1;
        if (!slow && oe_eoi) $fatal(1,"physical ATN did not disable EOI");
        if (slow) wait(dut.ifc); else wait(dut.atn);
        #1;
        if (dut.t1!==(offset==1 ? 1 : 0) || oe_tx || oe_eoi ||
            dav_n_o!==(offset!=-1)) $fatal(1,"interrupt boundary %d",offset);
        @(posedge clk); #1;
        if (!dav_n_o || dut.tx_cnt!=1 || dut.tx_head!==9'h155) $fatal(1,"lost head");
        #101000; ifc_n=1; atn_n=1;
        wait(dut.tx_enter); @(posedge clk); #1;
        if (dut.t1!==105 || dio_n_o!==8'haa || eoi_n_o) $fatal(1,"retry timer");
        repeat(105) begin @(posedge clk); #1; if (!dav_n_o) $fatal(1,"early retry"); end
        @(posedge clk); #1; if (dav_n_o) $fatal(1,"late retry");
        finish_byte(); interrupted++;
    endtask

    task automatic suppress_start(input integer mode);
        init_bus(105); put(7,'h155);
        if (!dut.tx_enter) $fatal(1,"no byte for control collision");
        // Flush the queue, disable the port, or change its address on
        // exactly the edge that would otherwise latch DIO and T1.
        wr=1; wr_addr=mode==2 ? 11 : 1;
        wr_data=mode==0 ? 32'h20001 : mode==1 ? 0 : 7;
        #1;
        if (dut.tx_enter || !(dut.tx_flush || dut.drop_role))
            $fatal(1,"control did not veto load");
        @(posedge clk); #1; wr=0;
        if (dut.sh!=0 || dut.t1!=0 || !dav_n_o || dut.src_byte!=0 ||
            dut.tx_cnt!==(mode==0 ? 0 : 1)) $fatal(1,"control collision %d",mode);
    endtask
    initial begin
        for (integer mode=0;mode<3;mode++) suppress_start(mode);
        init_bus(0); check_delay(105,1); check_delay(137,0);
        init_bus(106); check_delay(106,0);
        init_bus(32768); check_delay(32768,0);
        init_bus(65535); check_delay(65535,0);
        for (integer k=-1;k<=1;k++) begin
            interrupt_delay(0,k);
            interrupt_delay(1,k);
        end
        // At zero neither an unready listener nor missing NDAC permits DAV.
        init_bus(105); nrfd_n_i=0; put(7,'h155);
        wait(dut.t1==105); wait(dut.t1==0);
        repeat(10) begin @(posedge clk); #1; if (!dav_n_o || dut.t1!=0) $fatal(1,"NRFD"); end
        ndac_n_i=1; repeat(8) @(negedge clk); nrfd_n_i=1;
        repeat(10) begin @(posedge clk); #1; if (!dav_n_o || dut.t1!=0) $fatal(1,"NDAC"); end
        ndac_n_i=0; wait(!dav_n_o); finish_byte();
        $display("T1 PASS timed=%0d interruptions=%0d checks=%0d",timed_bytes,interrupted,checks);
        $finish;
    end
endmodule
