`timescale 1ns/1ps
// Independent pin stimuli, production FIFO sizes. Count deviations, never require a bug.
module tb_gpib_audit;
  reg clk=0, rst_n=0, wr=0, atn_n=1, ifc_n=1, ren_n=1, dav_n_i=1, eoi_n_i=1;
  reg nrfd_n_i=1, ndac_n_i=1;
  reg [7:0] dio_n_i='1;
  reg [4:0] my_addr=5;
  reg [3:0] wr_addr=0;
  reg [31:0] wr_data=0;
  wire [7:0] dio_n_o;
  wire oe_tx,oe_eoi,oe_hs;
  wire dav_n_o, eoi_n_o, nrfd_n_o, ndac_n_o, srq_n, te, pe, dc, sc;
  wire rd=0,talk_only=0;
  wire [3:0] rd_addr=2;
  wire [31:0] rd_data;
  wire rem_o,srq_o,irq,get_o;
  z_gpib dut(.*);
`ifdef AH_COMPARE
  wire [15:0] pins;
  wire [31:0] prior_data;
  wire [7:0] prior_dio;
  integer pin_checks=0;
    ref_ah_gpib gold(.rd_data(prior_data),.dio_n_o(prior_dio),
        .oe_tx(pins[0]),.oe_hs(pins[1]),.oe_eoi(pins[2]),.te(pins[3]),
        .pe(pins[4]),.dc(pins[5]),.sc(pins[6]),.dav_n_o(pins[7]),
        .nrfd_n_o(pins[8]),.ndac_n_o(pins[9]),.eoi_n_o(pins[10]),.srq_n(pins[11]),
        .rem_o(pins[12]),.srq_o(pins[13]),.irq(pins[14]),.get_o(pins[15]),.*);
  always @(clk) begin
    #0.1;
    if (rst_n) begin
      if ({get_o,irq,srq_o,rem_o,srq_n,eoi_n_o,ndac_n_o,nrfd_n_o,dav_n_o,
           sc,dc,pe,te,oe_eoi,oe_hs,oe_tx,rd_data,dio_n_o,dut.ah,dut.accept,
           dut.rx_cnt,dut.rx_wp,dut.tx_cnt,dut.ev,dut.clear_epoch} !==
          {pins,prior_data,prior_dio,gold.ah,gold.accept,
           gold.rx_cnt,gold.rx_wp,gold.tx_cnt,gold.ev,gold.clear_epoch})
        $fatal(1,"AH pin mismatch at %t",$time);
      if ({dut.sh,dut.t1,dut.t1_clks,dut.src_byte,dut.src_eoi,dut.src_poll,dut.tx_rp} !==
          {gold.sh,gold.t1,gold.t1_clks,gold.src_byte,gold.src_eoi,gold.src_poll,gold.tx_rp})
        $fatal(1,"SH timer or byte mismatch at %t",$time);
      pin_checks++;
    end
  end
`endif
  always #10 clk=~clk;
  always @(negedge clk) if(rst_n) begin
    if(dut.lads && dut.tads) $fatal(1,"dual addressing");
    if((oe_tx && oe_hs) || (oe_hs && te) || (oe_tx && !te) || (oe_eoi && !oe_tx))
      $fatal(1,"invalid output enables");
  end
  initial #5000000 $fatal(1,"audit timeout");
  integer findings=0, a, i, bad_t=0, bad_l=0, false_get=0, false_sdc=0;
  realtime start_ns, elapsed, lo, hi;
  integer skew, decoded=0;
  task automatic verify(input logic ok,input string what);
    if(ok!==1) $fatal(1,"setup or regression: %s",what);
  endtask
  task automatic audit(input logic ok,input string what);
    if(ok!==1) begin findings++; $display("FINDING %s",what); end
  endtask
  task automatic write_reg(input [3:0] idx,input [31:0] value);
    @(negedge clk); wr_addr=idx; wr_data=value; wr=1;
    @(negedge clk); wr=0;
  endtask
  task automatic init_bus;
    @(negedge clk);
    rst_n=0; atn_n=1; ifc_n=1; ren_n=0; dav_n_i=1; eoi_n_i=1;
    nrfd_n_i=1; ndac_n_i=1; dio_n_i='1;
    repeat(3) @(negedge clk);
    rst_n=1; write_reg(1,1); #800;
    verify({dc,sc,pe,te,srq_n}===5'b10101 && dut.ren,"idle");
  endtask
  task automatic command(input [7:0] code);
    atn_n=0; #600; dio_n_i=~code; #2100;
    wait(!te && nrfd_n_o && !ndac_n_o);
    dav_n_i=0; wait(ndac_n_o); #40;
    verify(!nrfd_n_o && !te,"command handshake");
    dav_n_i=1; wait(!ndac_n_o); #100;
  endtask
  task automatic source_byte(input integer delay_count);
    init_bus(); command('h45); write_reg(12,delay_count);
    write_reg(7,'h155); ndac_n_i=0; #200; atn_n=1;
    wait(te && dio_n_o=='haa && !eoi_n_o); start_ns=$time;
    wait(!dav_n_o); elapsed=$time-start_ns;
    $display("T1 N=%0d DIO/EOI->DAV=%0d ns",delay_count,elapsed);
    audit(elapsed>=2000,"T1 below default connector budget allowed via register");
  endtask
  initial begin
    for(i=0;i<256;i++) begin
      init_bus(); command(i);
      verify({dut.spms,dut.tads,dut.lads}=={(i%128==24),(i%128==69),(i%128==37)}
        && dut.llo==(i%128==17) && dut.rems==(i%128==37)
        && dut.clear_epoch==(i%128==20) && dut.rx_cnt==0,"command from idle");
    end
    $display("COMMAND idle 128 x 2 DIO8 PASS");
    for(a=0;a<31;a++) begin
      my_addr=a; init_bus(); command(64+a);
      verify(rd_data[1:0]==2,"MTA");
      command(32+a); atn_n=1; #700;
      if(rd_data[1:0]!==1 || te || ndac_n_o) bad_t++;
      init_bus(); command(32+a); verify(rd_data[1:0]==1,"MLA");
      command(64+a); if(rd_data[1:0]!==2) bad_l++;
      command(1); verify(rem_o,"GTL after MTA must not act");
      command(8); if(dut.rx_cnt!=0) false_get++;
      command(4); if(dut.clear_epoch!=0) false_sdc++;
      command('h3f); command(64+((a+1)%31));
      verify(rd_data[1:0]==0,"UNL/OTA");
    end
    $display("ROLE bad T->L=%0d L->T=%0d false GET=%0d false SDC=%0d",bad_t,bad_l,false_get,false_sdc);
    audit(!bad_t,"MLA must unaddress talker");
    audit(!bad_l,"MTA must unaddress listener");
    audit(!false_get,"unexpected GET");
    audit(!false_sdc,"unexpected SDC");
    my_addr=5;
    init_bus();
    fork
      command('h25);
      begin wait(dut.accept); write_reg(1,'h80001); end
    join
    audit(!rem_o,"MLA wins over simultaneous local key in LOCS");
    init_bus(); command('h45); write_reg(11,'h26);
    atn_n=1; #500; verify(!te && !dut.tads && !dut.lads,"idle address change releases role");
    command('h26); verify(dut.lads,"new address effective");
    command('h27); verify(dut.lads,"another listener keeps LADS");
    command('h08); verify(dut.rx_cnt==1,"GET retained after multiple listen addresses");
    init_bus(); command('h45); write_reg(1,0);
    // Other devices can complete an OTA handshake while this port is offline.
    dio_n_i=~8'h46; #2400; dav_n_i=0; #600; dav_n_i=1; #700;
    atn_n=1; #900; write_reg(1,1); #500;
    audit(!te,"stale TADS drives after re-enable with another talker");
    init_bus(); command('h45); write_reg(7,'h155);
    ndac_n_i=0; #200; atn_n=1; wait(!eoi_n_o); #800;
    atn_n=0; #600; eoi_n_i=0; #2000;
    verify(!te && dut.tx_cnt==1 && dio_n_o=='hff,"PP0 and SDYS cancel");
    eoi_n_i=1; #800; atn_n=1; wait(!dav_n_o);
    verify(dio_n_o=='haa && !eoi_n_o,"SDYS retry");
    ndac_n_i=1; wait(dav_n_o); #200;
    verify(!dut.tx_cnt,"SDYS retry pop");
    $display("SDYS interruption and PP0 PASS");
    source_byte(0);
    source_byte(100);
    verify(dut.t1_clks==105,"lower bound readback");
    write_reg(1,'h20001);
    audit(!dav_n_o && dio_n_o=='haa && !eoi_n_o,"TX flush truncates STRS");
    verify(rd_data[12],"TX refusal status");
    write_reg(1,0); verify(te && !dav_n_o && dut.en,"refuse disable in STRS");
    write_reg(11,'h26); verify(dut.addr_eff==5,"refuse address change in STRS");
    write_reg(1,'h40001); verify(!rd_data[12],"clear refusal status");
    ndac_n_i=1; wait(dav_n_o); #200; verify(!dut.tx_cnt,"finish after refused flush");
    init_bus(); command('h25); atn_n=1; dio_n_i=8'hac; #2600;
    dav_n_i=0; wait(dut.accept); write_reg(1,'h10001);
    audit(!ndac_n_o || dut.rx_cnt==1,"RX flush drops acknowledged data");
    wait(ndac_n_o);
    verify(rd_data[12] && dut.rx_cnt==1 && dut.rx_head[7:0]=='h53,"RX refusal preserves acknowledged byte");
    dav_n_i=1; #300;
    write_reg(1,'h50001); verify(!dut.rx_cnt && !rd_data[12],"idle flush allowed");
    // Aggregate listener signals. First no listener, then one not ready,
    // then both ready, one holds NDAC until the second acceptance.
    init_bus(); command('h45); write_reg(7,'h155); atn_n=1; #3000;
    verify(te && dav_n_o,"no listener");
    nrfd_n_i=0; ndac_n_i=0; #500; verify(dav_n_o,"NRFD");
    nrfd_n_i=1; wait(!dav_n_o); nrfd_n_i=0; #1000;
    verify(!dav_n_o && dio_n_o=='haa && !eoi_n_o && dut.tx_cnt==1,"NDAC hold");
    ndac_n_i=1; wait(dav_n_o); #100; verify(dut.tx_cnt==0,"pop once");
    $display("SH collective handshake PASS");
    lo=999; hi=0;
    for(i=0;i<20;i++) begin
      init_bus(); command('h45); write_reg(7,'h155); ndac_n_i=0; #200; atn_n=1;
      wait(!dav_n_o); @(posedge clk); #0.5; #(i);
      start_ns=$realtime; atn_n=0; wait(!te); elapsed=$realtime-start_ns;
      if(elapsed<lo) lo=elapsed;
      if(elapsed>hi) hi=elapsed;
      verify(!oe_tx && !oe_eoi,"source terminal release");
      wait(oe_hs && !ndac_n_o); verify($realtime-start_ns<=200 && dut.tx_cnt==1,"ATN interrupt");
    end
    verify(hi<=200,"t2 SH");
    $display("ATN->TE off ns min=%0.1f max=%0.1f (separate EOI release)",lo,hi);
    // 4.12.5: asynchronous control takeover can alias data to commands.
    for(skew=-120;skew<=120;skew=skew+10) begin
      init_bus(); command('h25); atn_n=1; dio_n_i=~8'h14; #2500;
      fork
        begin #125; dav_n_i=0; end
        begin #(125+skew); atn_n=0; end
      join
      #250; if(dut.clear_epoch==1) decoded++;
      dav_n_i=1;
    end
    $display("STRESS ATN-DAV -120..120 ns step 10 DAB 14h -> DCL %0d/25",decoded);
    init_bus(); write_reg(9,'h52); #300; verify(!srq_n,"SRQS");
    command('h18); command('h45); write_reg(7,'h177);
    ndac_n_i=0; #200; atn_n=1; wait(!dav_n_o);
    verify(srq_n && eoi_n_o && dio_n_o==~8'h52,"poll RQS");
    write_reg(9,'h154); #300;
    verify(dio_n_o==~8'h52 && !dav_n_o,"poll stable under STB change");
    ndac_n_i=1; wait(dav_n_o); #300; atn_n=0; #700;
    verify(!srq_n && dut.tx_cnt==1 && dut.spoll_last=='h52,"poll completion");
    command('h19); verify(!dut.spms,"SPD");
    $display("SR poll and pending service PASS");
    init_bus(); command('h25); atn_n=1; #700;
    for(i=0;i<512;i++) begin
      dio_n_i=~i; #2100; wait(nrfd_n_o && !ndac_n_o);
      dav_n_i=0; wait(ndac_n_o); #60; dav_n_i=1; wait(!ndac_n_o);
    end
    #500; verify(!nrfd_n_o && dut.rx_cnt==512,"full 512");
    command('h14); verify(!dut.rx_cnt && dut.clr_hold,"DCL while full");
    $display("AH production FIFO backpressure and DCL PASS");
    init_bus(); start_ns=$time; #1; atn_n=0; wait(!ndac_n_o);
    verify($time-start_ns-1<=200,"t2 AH from idle");
    $display("ATN->NDAC low %0d ns",$time-start_ns-1);
    #2500; dio_n_i=8'hda; #2100; start_ns=$time; dav_n_i=0;
    wait(!nrfd_n_o); elapsed=$time-start_ns; wait(ndac_n_o);
    verify(!nrfd_n_o && $time-start_ns-elapsed>=40,"ACDS hold interval");
    $display("DAV->NRFD %0d ns DAV->NDAC %0d ns",elapsed,$time-start_ns);
    dav_n_i=1; #500; atn_n=1; #600;
    ifc_n=0; start_ns=$time; wait(!dut.lads);
    verify($time-start_ns<100000,"t4 IFC");
    $display("IFC->LIDS %0d ns",$time-start_ns);
    #50000; atn_n=0; #250;
    audit(!ndac_n_o,"AH inactive >200 ns after ATN during IFC");
    #51000; ifc_n=1; #1000;
    verify(!te && rd_data[2:0]==0,"IFC");
    init_bus(); command('h25); command('h11);
    verify(rem_o && dut.llo,"RWLS");
    ren_n=1; start_ns=$time; wait(!rem_o && !dut.llo);
    verify($time-start_ns<100000,"t4 REN");
    $display("REN->LOCS %0d ns",$time-start_ns);
    // DAC fully filtered one cycle before, with or after ATN.
    for(skew=-1;skew<=1;skew++) begin
      source_byte(105); @(negedge clk);
      fork
        begin #40; atn_n=0; end
        begin #(40+20*skew); ndac_n_i=1; end
      join
      #450;
      verify(dut.tx_cnt==(skew<0 ? 0 : 1) && !te,"DAC/ATN priority");
      ndac_n_i=0; #500; atn_n=1; #3000;
      if(skew<0) verify(dav_n_o && !dut.tx_cnt,"no duplicate after DAC");
      else begin
        verify(!dav_n_o && dio_n_o=='haa && !eoi_n_o,"SIWS retry");
        ndac_n_i=1; wait(dav_n_o); #300;
        verify(!dut.tx_cnt,"retry pop");
      end
    end
`ifdef AH_COMPARE
    if (!pin_checks) $fatal(1,"no pin comparisons");
    $display("AH PINS PASS checks=%0d",pin_checks);
`endif
    $display("AUDIT COMPLETE findings=%0d",findings);
    $finish;
  end
endmodule
