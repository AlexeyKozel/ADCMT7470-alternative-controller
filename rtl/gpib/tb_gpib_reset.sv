// Pin-level comparison against the previous device-only core, 50 MHz.
`timescale 1ns/1ps
module tb_gpib_reset;
    reg clk=0, rst_n=0, wr=0, atn_n=1, ifc_n=1, ren_n=0;
    reg eoi_n_i=1, dav_n_i=1, nrfd_n_i=1, ndac_n_i=1;
    reg [7:0] dio_n_i='1;
    reg [3:0] wr_addr=0;
    reg [31:0] wr_data=0;
    wire [4:0] my_addr=3;
    wire talk_only=0, rd=0;
    wire [3:0] rd_addr=2;
    wire [31:0] rd_data, prior_data;
    wire [7:0] dio_n_o, prior_dio;
    wire oe_tx,oe_hs,oe_eoi,te,pe,dc,sc,dav_n_o,nrfd_n_o,ndac_n_o,eoi_n_o,srq_n;
    wire rem_o,srq_o,irq,get_o;
    wire [15:0] pins;
    z_gpib dut(.*);
    old_gpib gold(.rd_data(prior_data),.dio_n_o(prior_dio),
        .oe_tx(pins[0]),.oe_hs(pins[1]),.oe_eoi(pins[2]),.te(pins[3]),
        .pe(pins[4]),.dc(pins[5]),.sc(pins[6]),.dav_n_o(pins[7]),
        .nrfd_n_o(pins[8]),.ndac_n_o(pins[9]),.eoi_n_o(pins[10]),.srq_n(pins[11]),
        .rem_o(pins[12]),.srq_o(pins[13]),.irq(pins[14]),.get_o(pins[15]),.*);
    always #10 clk=~clk;
    initial #10000000 $fatal(1,"timeout");
    integer checks=0;
    realtime lo=1e6,hi=0;
    always @(clk) begin
        #0.1;
        if ($time>20) begin
            checks++;
            if ({get_o,irq,srq_o,rem_o,srq_n,eoi_n_o,ndac_n_o,nrfd_n_o,dav_n_o,
                 sc,dc,pe,te,oe_eoi,oe_hs,oe_tx,rd_data,dio_n_o,dut.rx_cnt,dut.tx_cnt,
                 dut.ah,dut.sh,dut.ev,dut.clear_epoch} !==
                {pins,prior_data,prior_dio,gold.rx_cnt,gold.tx_cnt,
                 gold.ah,gold.sh,gold.ev,gold.clear_epoch}) $fatal(1,"different at %t",$time);
            if ((oe_tx && oe_hs) || (te && oe_hs) || (!te && oe_tx) ||
                (oe_eoi && (!atn_n || !oe_tx))) $fatal(1,"direction conflict");
        end
    end
    task automatic put(input [3:0] a,input [31:0] v);
        @(negedge clk); wr_addr=a; wr_data=v; wr=1;
        @(negedge clk); wr=0;
    endtask
    task automatic send(input bit data,input [7:0] b);
        atn_n=data; #600; dio_n_i=~b; #2100;
        wait(oe_hs && nrfd_n_o && !ndac_n_o);
        dav_n_i=0; wait(ndac_n_o); #60;
        dav_n_i=1; wait(!ndac_n_o); #200; dio_n_i='1;
    endtask
    task automatic restart(input integer phase,input bit hold_ifc);
        @(negedge clk); #(phase+0.25);
        rst_n=0; ifc_n=!hold_ifc; atn_n=1; ndac_n_i=1;
        #0.1;
        if ({te,oe_tx,oe_hs,oe_eoi,dut.pads.release_n}!==0) $fatal(1,"async assertion");
        #19.9; rst_n=1;
        for (integer n=1;n<=3;n++) begin
            @(negedge clk); #0.1;
            if ({dut.pads.release_n,te,oe_tx,oe_eoi,oe_hs} !==
                {(n==1 ? 2'b01 : 2'b11),3'b000,(n==3)}) $fatal(1,"release %d %d",phase,n);
        end
        put(1,1); #850;
        if (dut.ifc!==hold_ifc || dut.ev[3]!==hold_ifc || dut.rx_cnt || dut.tx_cnt ||
            dut.tads || dut.lads || dut.spms || dut.clear_epoch) $fatal(1,"IFC at restart");
    endtask
    // Interrupt release after either stage. The first HS enable must
    // be counted from the last reset even with ATN and IFC already low.
    task automatic repeat_reset(input integer stage);
        @(posedge clk); #1; atn_n=0; ifc_n=0; rst_n=0;
        #20; rst_n=1;
        repeat(stage) @(negedge clk);
        #1;
        if (oe_hs || te || oe_tx || oe_eoi || dut.pads.release_n!==(stage==1 ? 1 : 3))
            $fatal(1,"premature drive");
        rst_n=0; #20; rst_n=1;
        repeat(2) begin
            @(negedge clk); #1;
            if ({oe_hs,te,oe_tx,oe_eoi}!==0) $fatal(1,"restarted release");
        end
        @(negedge clk); #1;
        if (!oe_hs) $fatal(1,"late handshake enable");
        put(1,1); #1000;
        if (!dut.ifc || !dut.atn || !dut.ev[3] || ndac_n_o || !oe_hs ||
            dut.lads || dut.tads || dut.spms) $fatal(1,"ATN during IFC from reset");
        #101000; ifc_n=1; atn_n=1; #1000;
    endtask
    task automatic interrupt_tx(input integer phase);
        realtime start,delay;
        send(0,'h23); send(1,'h58); send(0,'h43);
        put(7,'h155); ndac_n_i=0; #200; atn_n=1;
        wait(oe_tx && !dav_n_o);
        if (!oe_eoi || eoi_n_o || dio_n_o!='haa || dut.rx_cnt!=1) $fatal(1,"TX not live");
        @(negedge clk); #(phase+0.25); start=$realtime; ifc_n=0;
        wait(!dut.tads); delay=$realtime-start;
        if (delay>=100000) $fatal(1,"t4 IFC");
        if (delay<lo) lo=delay;
        if (delay>hi) hi=delay;
        #200;
        if ({te,oe_tx,oe_eoi,oe_hs,dav_n_o,dut.pads.release_n}!==7'b0001111 ||
            !dut.ev[3] || dut.clear_epoch || dut.spms || dut.lads ||
            dut.tx_cnt!=1 || dut.rx_cnt!=1 || dut.tx_head!==9'h155 ||
            dut.rx_mem[dut.rx_rp][7:0]!==8'h58) $fatal(1,"IFC lost data");
        #101000; ifc_n=1; #1000;
        // The unacknowledged head must be retransmitted after addressing.
        send(0,'h43); atn_n=1; wait(oe_tx && !dav_n_o);
        if (dio_n_o!='haa || eoi_n_o || dut.tx_cnt!=1) $fatal(1,"retry");
    endtask
    initial begin
        repeat(4) @(negedge clk);
        repeat_reset(1);
        repeat_reset(2);
        for (integer k=0;k<20;k++) begin
            restart(k,0);
            interrupt_tx(k);
            restart(k,1); // From DAV active, keep IFC across reset.
            #101000; ifc_n=1; #1000;
            if (!oe_hs || dut.ifc || !dut.ev[3]) $fatal(1,"release after IFC");
        end
        $display("RESULT PASS reset phases=20 releases=40 interrupted=2 IFC->TIDS=%.2f..%.2f ns checks=%0d",lo,hi,checks);
        $finish;
    end
endmodule
