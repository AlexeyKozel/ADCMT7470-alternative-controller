// Count sampled clocks from each async pin, including the two synchronizers.
// Talk-only keeps the request live across IFC without readdressing the device.
`timescale 1ns/1ps
module tb_gpib_filters;
    reg clk=0, rst_n=0, wr=0, atn_n=1, ifc_n=1;
    wire te, oe_tx, oe_hs, oe_eoi;
    integer edges=0, short_pulses=0;
    always #10 clk=~clk;
    z_gpib dut(.clk(clk), .rst_n(rst_n), .wr(wr), .wr_addr(4'd1), .wr_data(32'd1),
        .rd(1'b0), .rd_addr(4'd0), .my_addr(5'd3), .talk_only(1'b1),
        .atn_n(atn_n), .ifc_n(ifc_n), .ren_n(1'b1), .dav_n_i(1'b1), .eoi_n_i(1'b1),
        .dio_n_i(8'hff), .ndac_n_i(1'b1), .nrfd_n_i(1'b1),
        .rd_data(), .dio_n_o(), .dav_n_o(), .nrfd_n_o(), .ndac_n_o(),
        .eoi_n_o(), .srq_n(), .pe(), .dc(), .sc(), .rem_o(), .srq_o(), .irq(), .get_o(),
        .te(te), .oe_tx(oe_tx), .oe_hs(oe_hs), .oe_eoi(oe_eoi));

    task automatic drive(input bit slow, asserted);
        if (slow) ifc_n=!asserted;
        else atn_n=!asserted;
    endtask
    task automatic check_edge(input bit slow, asserted, input integer phase);
        integer n;
        n=slow ? 25 : 3;
        @(negedge clk); #(phase+0.25);
        drive(slow,asserted);
        #0.1;
        if (!slow && asserted && oe_eoi) $fatal(1,"EOI still enabled on physical ATN");
        for (integer k=1;k<=n+2;k++) begin
            @(posedge clk); #0.1;
            if ((slow ? dut.ifc : dut.atn)!==(k==n+2 ? asserted : !asserted))
                $fatal(1,"filter edge slow=%b asserted=%b phase=%d k=%d",slow,asserted,phase,k);
            if (te!==asserted) $fatal(1,"early TE");
        end
        if (oe_hs || oe_tx) $fatal(1,"late terminal disable");
        // First falling edge changes TE. The third subsequent shift enables the pins.
        for (integer j=0;j<=3;j++) begin
            @(negedge clk); #0.1;
            if (te!==!asserted || oe_hs!==(asserted && j==3) ||
                oe_tx!==(!asserted && j==3) || oe_eoi!==oe_tx)
                $fatal(1,"turnaround slow=%b phase=%d shift=%d",slow,phase,j);
        end
        edges++;
    endtask
    task automatic reject_short(input bit slow, input integer phase);
        integer n;
        n=slow ? 25 : 3;
        @(negedge clk); #(phase+0.25);
        drive(slow,1);
        for (integer k=1;k<=2*n+3;k++) begin
            @(posedge clk); #0.1;
            if (k==n-1) drive(slow,0);
            if (dut.atn || dut.ifc || !te || !oe_tx || oe_hs)
                $fatal(1,"short pulse passed slow=%b phase=%d",slow,phase);
        end
        short_pulses++;
    endtask
    initial begin
        repeat (3) @(negedge clk);
        rst_n=1; wr=1; @(negedge clk); wr=0;
        repeat (10) @(negedge clk);
        if (!oe_tx || !oe_eoi) $fatal(1,"talk-only setup");
        for (integer i=0;i<20;i++) for (integer s=0;s<2;s++) begin
            reject_short(s,i);
            check_edge(s,1,i);
            check_edge(s,0,i);
        end
        $display("FILTER PASS edges=%0d short=%0d phases=20 ATN=5 IFC=27 guard=3",edges,short_pulses);
        $finish;
    end
endmodule
