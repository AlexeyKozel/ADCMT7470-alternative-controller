// Device-only GPIB. No pad primitives: the board top owns the IOBUFs.
`timescale 1ns/1ps
module gpib_axi (
    (* X_INTERFACE_PARAMETER = "ASSOCIATED_BUSIF s_axi, ASSOCIATED_RESET s_axi_aresetn" *)
    input wire s_axi_aclk, input wire s_axi_aresetn,
    input wire [11:0] s_axi_awaddr, input wire [2:0] s_axi_awprot,
    input wire s_axi_awvalid, output wire s_axi_awready,
    input wire [31:0] s_axi_wdata, input wire [3:0] s_axi_wstrb,
    input wire s_axi_wvalid, output wire s_axi_wready,
    output reg [1:0] s_axi_bresp, output reg s_axi_bvalid, input wire s_axi_bready,
    input wire [11:0] s_axi_araddr, input wire [2:0] s_axi_arprot,
    input wire s_axi_arvalid, output wire s_axi_arready,
    output reg [31:0] s_axi_rdata, output reg [1:0] s_axi_rresp,
    output reg s_axi_rvalid, input wire s_axi_rready,
    input wire [7:0] dio_n_i, output wire [7:0] dio_n_o,
    input wire atn_n, ifc_n, ren_n, eoi_n_i, dav_n_i, nrfd_n_i, ndac_n_i,
    output wire eoi_n_o, dav_n_o, nrfd_n_o, ndac_n_o, srq_n,
    output wire oe_tx, oe_hs, oe_eoi, te, pe, dc, sc, rem_o, srq_o, get_o, irq
);
    reg aw, w, ar, wok, rok, full_word;
    reg [3:0] wa, ra;
    reg [31:0] data;
    wire [31:0] result;
    assign s_axi_awready = s_axi_aresetn && !aw && !s_axi_bvalid;
    assign s_axi_wready  = s_axi_aresetn && !w  && !s_axi_bvalid;
    assign s_axi_arready = s_axi_aresetn && !ar && !s_axi_rvalid;
    // Serialize effects on the register bus. A simultaneous read observes
    // the write on the following cycle. R/B stalls cannot repeat an effect.
    wire write_cycle = aw && w;
    wire read_cycle = ar && !write_cycle;
    wire wr = write_cycle && wok && full_word;
    wire rd = read_cycle && rok;
    always @(posedge s_axi_aclk) begin
        if (!s_axi_aresetn) begin
            aw<=0; w<=0; ar<=0; wok<=0; rok<=0; full_word<=0;
            wa<=0; ra<=0; data<=0;
            s_axi_bresp<=0; s_axi_rresp<=0; s_axi_rdata<=0;
            s_axi_bvalid<=0; s_axi_rvalid<=0;
        end else begin
            if (s_axi_awvalid && s_axi_awready) begin
                aw<=1; wa<=s_axi_awaddr[5:2];
                case (s_axi_awaddr)
                    12'h004,12'h00c,12'h010,12'h01c,12'h024,12'h02c,12'h030,12'h034: wok<=1;
                    default: wok<=0;
                endcase
            end
            if (s_axi_wvalid && s_axi_wready) begin
                w<=1; data<=s_axi_wdata; full_word<=&s_axi_wstrb;
            end
            if (s_axi_arvalid && s_axi_arready) begin
                ar<=1; ra<=s_axi_araddr[5:2];
                rok<=s_axi_araddr<=12'h034 && s_axi_araddr[1:0]==0 && s_axi_araddr!=12'h01c;
            end
            if (s_axi_bready) s_axi_bvalid<=0;
            if (s_axi_rready) s_axi_rvalid<=0;
            if (write_cycle) begin
                aw<=0; w<=0; s_axi_bvalid<=1; s_axi_bresp<=wr ? 0 : 2;
            end
            if (read_cycle) begin
                ar<=0; s_axi_rvalid<=1; s_axi_rresp<=rd ? 0 : 2;
                s_axi_rdata<=rd ? result : 0;
            end
        end
    end

    z_gpib core(.clk(s_axi_aclk),.rst_n(s_axi_aresetn),
        .wr(wr),.wr_addr(wa),.wr_data(data),.rd(rd),.rd_addr(ra),.rd_data(result),
        .my_addr(5'd3),.talk_only(1'b0),
        .dio_n_i(dio_n_i),.dio_n_o(dio_n_o),.atn_n(atn_n),.ifc_n(ifc_n),.ren_n(ren_n),
        .eoi_n_i(eoi_n_i),.eoi_n_o(eoi_n_o),.dav_n_i(dav_n_i),.dav_n_o(dav_n_o),
        .nrfd_n_i(nrfd_n_i),.nrfd_n_o(nrfd_n_o),.ndac_n_i(ndac_n_i),.ndac_n_o(ndac_n_o),
        .srq_n(srq_n),.oe_tx(oe_tx),.oe_hs(oe_hs),.oe_eoi(oe_eoi),.te(te),.pe(pe),.dc(dc),.sc(sc),
        .rem_o(rem_o),.srq_o(srq_o),.get_o(get_o),.irq(irq));
endmodule
