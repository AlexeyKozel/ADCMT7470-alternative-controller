// Flags for the event FIFO only. Mirror bram_fifo admission on this edge.
// No delayed copy of empty/full: the flags and level advance together.
`timescale 1ns/1ps
module event_flags #(parameter integer AW=8) (
    input wire clk, rst, flush, push, pop,
    input wire [AW:0] level,
    output reg empty_q, full_q, last_q
);
    localparam [AW:0] LAST = {1'b0,{AW{1'b1}}};
    always @(posedge clk) begin
        if (rst || flush) begin
            empty_q <= 1;
            full_q <= 0;
            last_q <= 0;
        end else case ({push,pop})
            2'b10: begin
                empty_q <= 0;
                full_q <= last_q;
                last_q <= level == LAST-1'b1;
            end
            2'b01: begin
                empty_q <= level == 1;
                full_q <= 0;
                last_q <= full_q;
            end
            default: ; // both accepted or neither accepted
        endcase
    end
endmodule
