// ADCMT7470 adaptation from V7-49_Evo_Claude b4401b8a, hw/rtl/axil_slave.v
// axil_slave.v - AXI4-Lite slave -> simple 32-bit register bus for the Zynq PL modules.
// Verilog-2001, one transaction at a time, OKAY responses only.
//   write: wr pulse (1 clk) with wr_addr (word index), wr_data, wr_strb;
//   read:  rd pulse (1 clk) with rd_addr; rd_data (combinational in the parent for rd_addr)
//          is sampled on the same edge, so read side effects (FIFO pop, clear-on-read)
//          take effect after the value is captured.
// Write channels are independent (AXI4-Lite allows AW before W, W before AW, or both in
// the same cycle): each is accepted on its own handshake and held; the register write and
// BVALID follow only after both handshakes have completed. AWREADY/WREADY are high while
// idle and the channel is empty, so a handshake never depends on the other channel.
// A read is started only when no write is half accepted; while a response is pending
// (BVALID or RVALID) no new address is accepted.
module axil_slave #(
    parameter AW = 4                    // word address bits (registers 0 .. 2^AW-1)
) (
    input  wire          aclk,
    input  wire          aresetn,
    input  wire [AW+1:0] s_awaddr,
    input  wire          s_awvalid,
    output wire          s_awready,
    input  wire [31:0]   s_wdata,
    input  wire [3:0]    s_wstrb,
    input  wire          s_wvalid,
    output wire          s_wready,
    output wire [1:0]    s_bresp,
    output reg           s_bvalid,
    input  wire          s_bready,
    input  wire [AW+1:0] s_araddr,
    input  wire          s_arvalid,
    output reg           s_arready,
    output reg  [31:0]   s_rdata,
    output wire [1:0]    s_rresp,
    output reg           s_rvalid,
    input  wire          s_rready,
    output reg           wr,
    output reg  [AW-1:0] wr_addr,
    output reg  [31:0]   wr_data,
    output reg  [3:0]    wr_strb,
    output wire          rd,
    output reg  [AW-1:0] rd_addr,
    input  wire [31:0]   rd_data
);
    localparam S_IDLE = 2'd0, S_RD = 2'd1, S_RRESP = 2'd2, S_BRESP = 2'd3;
    reg [1:0]    st;
    reg          aw_full, w_full;       // channel accepted and held
    reg [AW-1:0] aw_q;
    reg [31:0]   w_q;
    reg [3:0]    ws_q;

    wire idle  = (st == S_IDLE);
    assign s_awready = idle & ~aw_full;
    assign s_wready  = idle & ~w_full;
    wire aw_hs = s_awvalid & s_awready;
    wire w_hs  = s_wvalid & s_wready;
    assign s_bresp = 2'b00;
    assign s_rresp = 2'b00;
    assign rd = (st == S_RD);

    always @(posedge aclk or negedge aresetn)
        if (!aresetn) begin
            st <= S_IDLE; aw_full <= 1'b0; w_full <= 1'b0;
            aw_q <= {AW{1'b0}}; w_q <= 32'd0; ws_q <= 4'd0;
            s_bvalid <= 1'b0; s_arready <= 1'b0; s_rvalid <= 1'b0; s_rdata <= 32'd0;
            wr <= 1'b0; wr_addr <= {AW{1'b0}}; wr_data <= 32'd0; wr_strb <= 4'd0; rd_addr <= {AW{1'b0}};
        end else begin
            wr <= 1'b0; s_arready <= 1'b0;
            case (st)
            S_IDLE: begin
                if (aw_hs) begin aw_full <= 1'b1; aw_q <= s_awaddr[AW+1:2]; end
                if (w_hs)  begin w_full <= 1'b1; w_q <= s_wdata; ws_q <= s_wstrb; end
                if ((aw_full | aw_hs) && (w_full | w_hs)) begin       // both handshakes done
                    wr      <= 1'b1;
                    wr_addr <= aw_hs ? s_awaddr[AW+1:2] : aw_q;
                    wr_data <= w_hs ? s_wdata : w_q;
                    wr_strb <= w_hs ? s_wstrb : ws_q;
                    aw_full <= 1'b0; w_full <= 1'b0;
                    s_bvalid <= 1'b1;                                // after both handshakes
                    st <= S_BRESP;
                end else if (!aw_full && !w_full && !s_awvalid && !s_wvalid && s_arvalid) begin
                    s_arready <= 1'b1;                               // handshake in S_RD
                    rd_addr <= s_araddr[AW+1:2];
                    st <= S_RD;
                end
            end
            S_RD: begin
                s_rdata <= rd_data; s_rvalid <= 1'b1;
                st <= S_RRESP;
            end
            S_RRESP:
                if (s_rready) begin s_rvalid <= 1'b0; st <= S_IDLE; end
            S_BRESP:
                if (s_bready) begin s_bvalid <= 1'b0; st <= S_IDLE; end
            default: st <= S_IDLE;
            endcase
        end
endmodule
