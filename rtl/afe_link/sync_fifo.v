


`timescale 1ns / 1ps
module sync_fifo #(
    parameter integer DW = 32,
    parameter integer AW = 6
) (
    input  wire          clk,
    input  wire          rst,
    input  wire          flush,
    input  wire          we,
    input  wire [DW-1:0] din,
    input  wire          re,
    output wire [DW-1:0] dout,
    output reg           empty,
    output reg           full,
    output reg  [AW:0]   level
);
    reg [DW-1:0] mem [0:(1<<AW)-1];
    reg [AW-1:0] wp, rp;

    localparam [AW:0] LAST = {1'b0,{AW{1'b1}}};
    assign dout  = mem[rp];

    wire do_w = we && !full;
    wire do_r = re && !empty;

    always @(posedge clk) begin
        if (rst || flush) begin
            wp <= 0; rp <= 0; level <= 0;
            empty <= 1; full <= 0;
        end else begin
            if (do_w) begin mem[wp] <= din; wp <= wp + 1'b1; end
            if (do_r) rp <= rp + 1'b1;
            // Flags and count advance together on accepted operations.
            // At either boundary a simultaneous request accepts only one.
            case ({do_w, do_r})
                2'b10: begin
                    level <= level + 1'b1;
                    empty <= 0;
                    full <= level == LAST;
                end
                2'b01: begin
                    level <= level - 1'b1;
                    empty <= level == 1;
                    full <= 0;
                end
                default: ; // both accepted or neither accepted
            endcase
        end
    end
endmodule
