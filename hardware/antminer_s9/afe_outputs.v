// Power-up idle before the first clock, no retiming of pulses or watchdog tail.
`timescale 1ns/1ps
module afe_outputs (
    (* X_INTERFACE_PARAMETER = "ASSOCIATED_RESET resetn" *) input wire clk,
    input wire resetn, cmdt_i, adrst_i, adtrg_i,
    output wire cmdt, adrst, adtrg
);
    reg released = 1'b0;
    always @(posedge clk) released <= resetn;
    assign cmdt  = !released || cmdt_i;
    assign adrst = !released || adrst_i;
    assign adtrg = !released || adtrg_i;
endmodule
