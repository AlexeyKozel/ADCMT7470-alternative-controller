
//



//        (spec §2.2, CONFIRMED).






`timescale 1ns / 1ps
module afe_dm_rx #(
    parameter integer CLK_HZ = 50_000_000,
    parameter integer NCELLS = 34,
    parameter integer FRAMED = 1
) (
    input  wire        clk,
    input  wire        rst,
    input  wire        enable,
    input  wire        line_async,
    output reg         start,
    output reg         done,
    output reg         ok,
    output reg  [31:0] data
);
    localparam integer H100     = CLK_HZ / 30_000;
    localparam integer SHORT_MIN = H100 * 60  / 10_000;
    localparam integer SHORT_MAX = H100 * 144 / 10_000;
    localparam integer LONG_MIN  = H100 * 156 / 10_000;
    localparam integer LONG_MAX  = H100 * 252 / 10_000;
    localparam integer FINAL     = H100 * 258 / 10_000;
    localparam integer ABORT     = H100 * 300 / 10_000;

    (* ASYNC_REG = "TRUE" *) reg s1, s2;
    reg        prev, busy, mid, quiet;
    reg [5:0]  ci;
    reg [7:0]  cnt;
    reg [33:0] sh;

    wire       edge_now = s2 ^ prev;
    wire [7:0] iv       = cnt + 8'd1;
    wire       is_short = (iv >= SHORT_MIN) && (iv <= SHORT_MAX);
    wire       is_long  = (iv >= LONG_MIN)  && (iv <= LONG_MAX);

    task finish;
        input b;
        reg [33:0] full;
        begin
            full = {sh[32:0], b};
            done <= 1'b1; busy <= 1'b0; mid <= 1'b0;
            if (FRAMED) begin
                ok   <= (full[NCELLS-1] == 1'b0) && (b == 1'b0);
                data <= full[NCELLS-2:1];
            end else begin
                ok   <= 1'b1;
                data <= full[31:0] & ((NCELLS >= 32) ? 32'hFFFF_FFFF : ((32'd1 << NCELLS) - 32'd1));
            end
        end
    endtask

    task fail;
        begin done <= 1'b1; ok <= 1'b0; busy <= 1'b0; mid <= 1'b0; quiet <= 1'b1; end
    endtask

    task take;
        input b;
        begin
            mid <= 1'b0;
            if (ci == NCELLS - 1) finish(b);
            else begin sh <= {sh[32:0], b}; ci <= ci + 6'd1; end
        end
    endtask

    always @(posedge clk) begin
        s1 <= line_async; s2 <= s1; prev <= s2;
        start <= 1'b0; done <= 1'b0;
        if (rst || !enable) begin
            s1 <= 1'b1; s2 <= 1'b1; prev <= 1'b1; busy <= 1'b0; mid <= 1'b0; quiet <= 1'b0;
            ci <= 6'd0; cnt <= 8'd0; sh <= 34'd0; ok <= 1'b0; data <= 32'd0;
        end else if (quiet) begin
            if (!s2) cnt <= 8'd0;
            else if (iv >= ABORT) begin quiet <= 1'b0; cnt <= 8'd0; end
            else cnt <= cnt + 8'd1;
        end else if (!busy) begin
            if (prev && !s2) begin
                busy <= 1'b1; start <= 1'b1; mid <= 1'b0; ci <= 6'd0; cnt <= 8'd0; sh <= 34'd0;
            end
        end else if (edge_now) begin
            cnt <= 8'd0;
            if (mid) begin
                if (is_short) take(1'b1); else fail;
            end else if (is_short) mid <= 1'b1;
            else if (is_long)      take(1'b0);
            else                   fail;
        end else begin
            if (cnt != 8'hFF) cnt <= cnt + 8'd1;
            if (ci == NCELLS - 1 && iv >= FINAL) begin
                if (s2) finish(mid); else fail;
            end else if (iv >= ABORT) fail;
        end
    end
endmodule
