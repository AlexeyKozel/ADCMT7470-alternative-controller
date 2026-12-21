
//






`timescale 1ns / 1ps
module afe_cmdt_tx #(
    parameter integer CLK_HZ  = 50_000_000,
    parameter integer HALF_HZ = 3_000_000
) (
    input  wire        clk,
    input  wire        rst,
    input  wire        start,
    input  wire [15:0] word,
    output reg         busy,
    output reg         done,
    output reg         line
);
    reg [15:0] w;
    reg [5:0]  half;
    reg [31:0] acc;

    function edge_at;
        input [5:0] i;
        input [15:0] v;
        begin
            if (i < 6'd32) edge_at = i[0] ? v[15 - (i >> 1)] : 1'b1;
            else           edge_at = ^v;
        end
    endfunction

    always @(posedge clk) begin
        done <= 1'b0;
        if (rst) begin
            busy <= 1'b0; line <= 1'b1; half <= 6'd0; acc <= 32'd0; w <= 16'd0;
        end else if (!busy) begin
            line <= 1'b1;
            if (start) begin
                w <= word; half <= 6'd0; acc <= 32'd0; busy <= 1'b1;
            end
        end else if (acc + HALF_HZ >= CLK_HZ) begin
            acc <= acc + HALF_HZ - CLK_HZ;
            if (edge_at(half, w)) line <= ~line;
            if (half == 6'd32) begin
                busy <= 1'b0; done <= 1'b1;
            end else half <= half + 6'd1;
        end else begin
            acc <= acc + HALF_HZ;
        end
    end
endmodule
