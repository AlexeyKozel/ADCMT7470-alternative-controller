// STA only: registered stimulus and observation. No protocol or board model.
`timescale 1ns/1ps
module gpib_fixture (
    input wire clk, resetn,
    output wire [7:0] dio_n_i, input wire [7:0] dio_n_o,
    output wire atn_n, ifc_n, ren_n, eoi_n_i, dav_n_i, nrfd_n_i, ndac_n_i,
    input wire eoi_n_o, dav_n_o, nrfd_n_o, ndac_n_o, srq_n,
    input wire oe_tx, oe_hs, oe_eoi, te, pe, dc, sc, rem_o, srq_o, get_o
);
    reg [19:0] pattern;
    always @(posedge clk) begin
        if (!resetn) pattern<=20'hfffff;
        else pattern<={pattern[18:0],pattern[19]^pattern[16]} ^
            {dio_n_o,eoi_n_o,dav_n_o,nrfd_n_o,ndac_n_o,srq_n,te,pe,dc,sc,rem_o,srq_o,get_o} ^
            {17'b0,oe_tx,oe_hs,oe_eoi};
    end
    assign {dio_n_i,atn_n,ifc_n,ren_n,eoi_n_i,dav_n_i,nrfd_n_i,ndac_n_i}=pattern[14:0];
endmodule
