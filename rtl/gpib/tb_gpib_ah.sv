// One-edge comparison against the previous AH after the input filters.
`timescale 1ns/1ps
module tb_gpib_ah;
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
    ref_nrfd_gpib gold(.rd_data(prior_data),.dio_n_o(prior_dio),
        .oe_tx(pins[0]),.oe_hs(pins[1]),.oe_eoi(pins[2]),.te(pins[3]),
        .pe(pins[4]),.dc(pins[5]),.sc(pins[6]),.dav_n_o(pins[7]),
        .nrfd_n_o(pins[8]),.ndac_n_o(pins[9]),.eoi_n_o(pins[10]),.srq_n(pins[11]),
        .rem_o(pins[12]),.srq_o(pins[13]),.irq(pins[14]),.get_o(pins[15]),.*);
    integer s,m,checks=0,advances=0,held=0,waits=0,overlap=0;
    reg active, eligible, take, expected_nrfd;
    // Independently vary filtered inputs, direction history and FIFO room.
`define SEED(u) \
    u.ah=s; u.ah_nrfd=m[12]; u.ah_ndac=m[13]; \
    u.en=m[0]; u.lads=m[1]; u.tads=m[2]; u.sw_sy1=3; \
    u.f_atn.q=m[3]; u.f_dav.q=m[4]; u.f_ifc.q=m[5]; \
    u.rx_cnt=m[6] ? u.RXD : 0; u.dio_sy1=m[7] ? 8'h08 : 8'h23; \
    u.pads.te=m[8]; u.pads.history=m[11:9];

    initial begin
        for (s=0;s<6;s++) for (m=0;m<16384;m++) begin
            rst_n=0; #2; rst_n=1; #1;
            `SEED(dut)
            `SEED(gold)
            #6;
            active=m[0] && (m[3] || (m[1] && !m[2] && !m[5]));
            eligible=active && s==1 && !m[4] && (m[3] || !m[6]);
            take=eligible && !(|m[11:8]);
            // Reference from the registered line actions. Check the value
            // before the direction gate even on a cycle that releases NRFD.
            expected_nrfd=m[12];
            if (!active) expected_nrfd=0;
            else case (s)
                0: expected_nrfd=1;
                2: if (m[4] || (!m[3] && m[6])) expected_nrfd=1;
            endcase
            if (dut.nrfd_pre!==expected_nrfd)
                $fatal(1,"NRFD pre s=%d mask=%h",s,m);
            if (take) expected_nrfd=0;
            if (dut.ah_ready_pre!==eligible || dut.ah_enter_ready!==take ||
                {dut.accept,dut.get_wait,dut.rx_push,get_o} !==
                {gold.accept,gold.get_wait,gold.rx_push,pins[15]})
                $fatal(1,"pre s=%d mask=%h",s,m);
            if (take) advances++;
            if (eligible && !take) held++;
            if (dut.get_wait && s==2 && active) waits++;
            if (take && m[3] && m[5]) overlap++;
            clk=1; #1;
            if (nrfd_n_o!==!expected_nrfd)
                $fatal(1,"NRFD commit s=%d mask=%h",s,m);
            if ({dut.ah,dut.rx_cnt,dut.rx_wp,dut.lads,dut.tads,dut.spms,dut.ev,
                 dut.clear_epoch,nrfd_n_o,ndac_n_o,oe_hs,oe_tx} !==
                {gold.ah,gold.rx_cnt,gold.rx_wp,gold.lads,gold.tads,gold.spms,gold.ev,
                 gold.clear_epoch,pins[8],pins[9],pins[1],pins[0]})
                $fatal(1,"state s=%d mask=%h AH=%h/%h rx=%h/%h role=%b/%b ev=%h/%h hs=%b/%b",s,m,
                    dut.ah,gold.ah,dut.rx_cnt,gold.rx_cnt,{dut.lads,dut.tads,dut.spms},
                    {gold.lads,gold.tads,gold.spms},dut.ev,gold.ev,
                    {nrfd_n_o,ndac_n_o,oe_hs,oe_tx},{pins[8],pins[9],pins[1],pins[0]});
            if (s==1 && (dut.ah!==(active ? (take ? 3'd2 : 3'd1) : 3'd0) ||
                          nrfd_n_o!==(!active || take || !m[12])))
                $fatal(1,"NRDY transition mask=%h",m);
            if (m[5] && (dut.lads || dut.tads || dut.spms || !dut.ev[3]))
                $fatal(1,"IFC priority mask=%h",m);
            checks++;
            #10; clk=0;
        end
        if (!advances || !held || !waits || !overlap) $fatal(1,"coverage");
        $display("AH PASS checks=%0d ready=%0d held=%0d full_GET=%0d ATN_IFC=%0d",
                 checks,advances,held,waits,overlap);
        $finish;
    end
`undef SEED
endmodule
