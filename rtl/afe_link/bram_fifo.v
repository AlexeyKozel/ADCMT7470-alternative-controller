




`timescale 1ns / 1ps
module bram_fifo #(
    parameter integer DW = 128,
    parameter integer AW = 8,
    parameter integer NEXT_HEAD = 0
) (
    input  wire          clk,
    input  wire          rst,
    input  wire          flush,
    input  wire          we,
    input  wire [DW-1:0] din,
    input  wire          re,
    output wire [DW-1:0] dout,
    output wire          empty,
    output wire          full,
    output reg  [AW:0]   level
);
    (* ram_style = "block" *) reg [DW-1:0] mem [0:(1<<AW)-1];
    reg  [AW-1:0] wp, rp;

    assign empty = (level == 0);
    assign full  = (level == (1 << AW));

    wire          do_w  = we && !full;
    wire          do_r  = re && !empty;
    // With NEXT_HEAD, rp holds (head + 1) modulo depth, even while stalled.
    // The live POP only enables the read. The event FIFO keeps its old mode.
    wire [AW-1:0] raddr = NEXT_HEAD ? rp : (do_r ? rp + 1'b1 : rp);


    reg [DW-1:0] rd_q, byp_d;
    reg          byp;
    always @(posedge clk) begin
        if (do_w) mem[wp] <= din;
        if (!NEXT_HEAD || do_r) rd_q <= mem[raddr];
    end
    always @(posedge clk) begin
        if (!NEXT_HEAD) begin
            byp   <= do_w && (wp == raddr);
            byp_d <= din;
        end else if (empty || do_r) begin
            // First word or single-word replacement. Never use BRAM
            // collision data. Hold both the select and payload on stalls.
            byp <= do_w && (empty || level == 1);
            byp_d <= din;
        end
    end
    assign dout = byp ? byp_d : rd_q;

    always @(posedge clk) begin
        if (rst || flush) begin
            wp <= 0; rp <= NEXT_HEAD ? 1 : 0; level <= 0;
        end else begin
            if (do_w) wp <= wp + 1'b1;
            if (do_r) rp <= rp + 1'b1;
            case ({do_w, do_r})
                2'b10: level <= level + 1'b1;
                2'b01: level <= level - 1'b1;
                default: ;
            endcase
        end
    end
endmodule
