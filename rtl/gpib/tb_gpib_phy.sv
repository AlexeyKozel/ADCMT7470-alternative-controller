`timescale 1ns/1ps
// Digital delay experiment, not a SPICE model. Times in ns at the TI test point.
// Terminal bias during the turnaround gap: inactive TX, active holdoff on HS.
// Fast EOI receiver is a counterfactual bound, not a characterized TI minimum.
module tb_gpib_phy;
  reg clk=0, rst_n=0, wr=0, atn_bus=1, c_dav=1;
  reg [7:0] c_dio='1;
  reg [1:0] ready=3, accepted=3;
  reg [3:0] wr_addr=0;
  reg [31:0] wr_data=0;
  wire rd=0, talk_only=0, ifc_n=1, ren_n=1;
  wire [3:0] rd_addr=2;
  wire [4:0] my_addr=5;
  wire [31:0] rd_data;
  wire [7:0] dio_n_o, dio_n_i;
  wire atn_n, eoi_n_i, dav_n_i, nrfd_n_i, ndac_n_i;
  wire dav_n_o, eoi_n_o, nrfd_n_o, ndac_n_o;
  wire te, pe, dc, sc, oe_tx, oe_hs, oe_eoi, srq_n, rem_o, srq_o, irq, get_o;
  z_gpib dut(.*);
  always #10 clk=~clk;
  initial #1000000 $fatal(1,"PHY timeout");

  // 160B and 162B direction latency, bus and terminal sides separately.
  wire tx160, tx162, tx_end, rx160, rx_dav, rx_end, rx_hs;
  assign #(35,32) tx160=te;
  assign #(60,55) tx162=te;
  assign #(60,55) tx_end=te && atn_bus;
  assign #(30,30) rx160=!te;
  assign #(55,55) rx_dav=!te;
  assign #(55,55) rx_end=!(te && atn_bus);
  assign #(55,55) rx_hs=te;
  assign #(20,22) atn_n=atn_bus;
  wire [7:0] b_dio;
  wire b_dav,b_eoi,b_nrfd,b_ndac;
  wire [7:0] data_out;
  wire dav_out,eoi_out,nrfd_out,ndac_out;
  assign #20 data_out=oe_tx ? dio_n_o : 8'hff;
  assign #20 dav_out=!oe_tx || dav_n_o;
  assign #20 eoi_out=!oe_eoi || eoi_n_o;
  assign #(35,20) nrfd_out=oe_hs && nrfd_n_o;
  assign #(35,20) ndac_out=oe_hs && ndac_n_o;
  assign b_dio=tx160 ? data_out : c_dio;
  assign b_dav=tx162 ? dav_out : c_dav;
  assign b_eoi=tx_end ? eoi_out : 1'b1;
  // Open collectors: each listener can hold either line low. No TI
  // spec for TE->OC enable used here. Use a separate assumed delay.
  wire drive_hs;
  assign #(60,0) drive_hs=!te;
  assign b_nrfd=(&ready) && (!drive_hs || nrfd_out);
  assign b_ndac=(&accepted) && (!drive_hs || ndac_out);
  assign #(20,22) dio_n_i=rx160 ? b_dio : 8'hff;
  assign #(20,22) dav_n_i=!rx_dav || b_dav;
  assign #(20,22) eoi_n_i=!rx_end || b_eoi;
  assign #(20,22) nrfd_n_i=!rx_hs || b_nrfd;
  assign #(20,22) ndac_n_i=!rx_hs || b_ndac;

  wire collision=(oe_tx && (rx160 || rx_dav)) || (oe_hs && rx_hs) || (oe_eoi && rx_end);
  wire fast_risk=oe_eoi && !atn_bus;
  // Alternate model with inactive HS defaults during the OE gap.
  wire ndac_unbiased;
  assign #(35,20) ndac_unbiased=!oe_hs || ndac_n_o;
  integer risks=0, transfers=0, i, late=0;
  realtime no_bias_max=0, risk_start=0, longest=0;
  always @(negedge fast_risk) if(rst_n && risks && ($realtime-risk_start)>longest)
    longest=$realtime-risk_start;
  realtime t, worst=0, fastest=1000, last_data=0, least_t1=1e6;
  always @(posedge collision) if(rst_n) $fatal(1,"overlap of terminal enables");
  always @(posedge fast_risk) if(rst_n) begin risks++; risk_start=$realtime; end
  always @(b_dio,b_eoi) last_data=$realtime;
  always @(negedge b_dav) if(tx162 && rst_n) begin
    if($realtime-last_data<2000 || b_dio!==8'haa || b_eoi!==0) $fatal(1,"connector T1/data");
    if($realtime-last_data<least_t1) least_t1=$realtime-last_data;
    transfers++;
  end
  task automatic put(input [3:0] idx,input [31:0] value);
    @(negedge clk); wr_addr=idx; wr_data=value; wr=1;
    @(negedge clk); wr=0;
  endtask
  task automatic address;
    atn_bus=0; #700; c_dio=~8'h45; #2200;
    wait(b_nrfd && !b_ndac); c_dav=0; wait(b_ndac);
    if(b_nrfd!==0) $fatal(1,"NDAC before NRFD");
    #60; c_dav=1; wait(!b_ndac); #700; c_dio='1;
  endtask
  initial begin
    #200; rst_n=1; put(1,1); #1000;
    for(i=0;i<20;i++) begin
      address();
      if(i==0) put(7,'h155);
      ready=1; accepted=0; atn_bus=1; #3000;
      if(!b_dav) $fatal(1,"ignored listener 2");
      ready=3; wait(!b_dav); ready=0; accepted=1; #300;
      if(b_dav || dut.tx_cnt!=1) $fatal(1,"premature acceptance");
      @(posedge clk); #0.5; #(i);
      t=$realtime; atn_bus=0; #60; accepted=3; ready=3;
      wait(b_ndac); wait(!b_ndac); #0.01;
      if($realtime-t>200 || b_nrfd || tx162 || tx160) $fatal(1,"turnaround t2 dt=%0.2f nrfd=%b 162=%b 160=%b",$realtime-t,b_nrfd,tx162,tx160);
      if($realtime-t>worst) worst=$realtime-t;
      if($realtime-t<fastest) fastest=$realtime-t;
      wait(!ndac_unbiased);
      if($realtime-t>200) late++;
      if($realtime-t>no_bias_max) no_bias_max=$realtime-t;
      #600;
      if(te || oe_tx || !oe_hs || dut.tx_cnt!=1) $fatal(1,"interrupted head");
    end
    accepted=0; atn_bus=1; wait(!b_dav); ready=0; accepted=3;
    wait(b_dav); #500;
    if(dut.tx_cnt || transfers!=21) $fatal(1,"bad final acceptance");
    $display("PHY T1 min=%0.1f ATN->NDAC=%0.1f..%0.1f ns (assumed HS enable 60 ns)",least_t1,fastest,worst);
    $display("OPEN immediate EOI receiver assumption: %0d potential overlap windows, max %0.1f ns",risks,longest);
    $display("OPEN inactive HS bias: %0d/20 late, max %0.1f ns",late,no_bias_max);
    $display("PHY PASS delayed terminal enables, two listeners, 20 phases");
    $finish;
  end
endmodule
