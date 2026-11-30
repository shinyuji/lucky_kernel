// logiccap_ip.v  (= lc_top)
// KR260 로직 분석기 수집 IP 최상위. 하위 모듈 9개를 연결만 한다.
//
// 포트 이름은 Vivado IP Packager가 자동 인식하도록 s_axi_* / m_axis_* 규칙을 따른다.
//   aclk     : 100 MHz (PS pl_clk0)
//   aresetn  : active-low, aclk 동기 해제
//   s_axi_*  : AXI4-Lite slave, 32bit, 주소 12bit(4 KB)
//   m_axis_* : AXI4-Stream master, 32bit -> AXI DMA S_AXIS_S2MM
//   irq      : level-high
//   din[7:0] : Pmod 8채널 (비동기)
//
// 파라미터
//   C_ACLK_HZ  : ACLK_HZ 레지스터 값. 실제 pl_clk0 주파수와 같아야 한다
//   CHUNK_LOG2 : 청크(=AXIS 패킷) word 수의 log2. 14 -> 16,384 word = 64 KiB (고정 약속)
//                시뮬레이션에서만 작게 줄여 빠르게 돌린다
`timescale 1ns / 1ps
`default_nettype none

module logiccap_ip #(
    parameter integer C_ACLK_HZ          = 100000000,
    parameter integer CHUNK_LOG2         = 14,
    parameter integer C_S_AXI_ADDR_WIDTH = 12
) (
    input  wire                          aclk,
    input  wire                          aresetn,

    // AXI4-Lite slave
    input  wire [C_S_AXI_ADDR_WIDTH-1:0] s_axi_awaddr,
    input  wire                          s_axi_awvalid,
    output wire                          s_axi_awready,
    input  wire [31:0]                   s_axi_wdata,
    input  wire [3:0]                    s_axi_wstrb,
    input  wire                          s_axi_wvalid,
    output wire                          s_axi_wready,
    output wire [1:0]                    s_axi_bresp,
    output wire                          s_axi_bvalid,
    input  wire                          s_axi_bready,
    input  wire [C_S_AXI_ADDR_WIDTH-1:0] s_axi_araddr,
    input  wire                          s_axi_arvalid,
    output wire                          s_axi_arready,
    output wire [31:0]                   s_axi_rdata,
    output wire [1:0]                    s_axi_rresp,
    output wire                          s_axi_rvalid,
    input  wire                          s_axi_rready,

    // AXI4-Stream master
    output wire [31:0]                   m_axis_tdata,
    output wire [3:0]                    m_axis_tkeep,
    output wire                          m_axis_tlast,
    output wire                          m_axis_tvalid,
    input  wire                          m_axis_tready,

    output wire                          irq,
    input  wire [7:0]                    din
);

    // 내부 리셋: aresetn을 한 번 레지스터로 받아 active-high 동기 리셋으로 사용
    reg rst = 1'b1;
    always @(posedge aclk) rst <= ~aresetn;

    // ---------------- 신호 ----------------
    wire [7:0]  din_sync;
    wire        sample_ce;
    wire [7:0]  sample;

    wire        bram_we;
    wire [CHUNK_LOG2:0] bram_waddr, bram_raddr;
    wire [31:0] bram_wdata, bram_rdata;

    wire        bank_done, overrun;
    wire        wr_bank, rd_bank, bank_full_wr, send_req;
    wire [1:0]  full;

    wire        tx_done, tx_idle;
    wire [31:0] chunks_sent;

    wire [2:0]  state;
    wire        run, clr, flush, allow_new;
    wire [15:0] div;
    wire        src_sel;
    wire [2:0]  err_set;

    wire        cmd_start, cmd_stop;
    wire [15:0] cfg_div;
    wire [7:0]  cfg_mask;
    wire        cfg_src;

    // ---------------- 데이터 경로 ----------------
    lc_input_sync #(.W(8)) u_input_sync (
        .clk       (aclk),
        .din_async (din),
        .din_sync  (din_sync)
    );

    lc_sample_tick u_sample_tick (
        .clk       (aclk),
        .rst       (rst),
        .clr       (clr),
        .en        (run),
        .div       (div),
        .sample_ce (sample_ce)
    );

    lc_src_mux u_src_mux (
        .clk       (aclk),
        .rst       (rst),
        .clr       (clr),
        .sample_ce (sample_ce),
        .src_sel   (src_sel),
        .din_sync  (din_sync),
        .sample    (sample)
    );

    lc_packer #(.CHUNK_LOG2(CHUNK_LOG2)) u_packer (
        .clk          (aclk),
        .rst          (rst),
        .clr          (clr),
        .sample_ce    (sample_ce),
        .sample       (sample),
        .wr_bank      (wr_bank),
        .bank_full_wr (bank_full_wr),
        .bram_we      (bram_we),
        .bram_waddr   (bram_waddr),
        .bram_wdata   (bram_wdata),
        .bank_done    (bank_done),
        .overrun      (overrun)
    );

    lc_bram_pp #(.CHUNK_LOG2(CHUNK_LOG2)) u_bram_pp (
        .clk   (aclk),
        .we    (bram_we),
        .waddr (bram_waddr),
        .wdata (bram_wdata),
        .raddr (bram_raddr),
        .rdata (bram_rdata)
    );

    lc_bank_ctrl u_bank_ctrl (
        .clk          (aclk),
        .rst          (rst),
        .clr          (clr | flush),   // INIT, STOPPING: 뱅크 장부 비움
        .bank_done    (bank_done),
        .tx_done      (tx_done),
        .wr_bank      (wr_bank),
        .rd_bank      (rd_bank),
        .bank_full_wr (bank_full_wr),
        .send_req     (send_req),
        .full_o       (full)
    );

    lc_stream_tx #(.CHUNK_LOG2(CHUNK_LOG2)) u_stream_tx (
        .clk           (aclk),
        .rst           (rst),
        .clr           (clr),
        .flush         (flush),
        .send_req      (send_req),
        .allow_new     (allow_new),
        .rd_bank       (rd_bank),
        .bram_raddr    (bram_raddr),
        .bram_rdata    (bram_rdata),
        .m_axis_tdata  (m_axis_tdata),
        .m_axis_tkeep  (m_axis_tkeep),
        .m_axis_tlast  (m_axis_tlast),
        .m_axis_tvalid (m_axis_tvalid),
        .m_axis_tready (m_axis_tready),
        .tx_done       (tx_done),
        .tx_idle       (tx_idle),
        .chunks_sent   (chunks_sent)
    );

    // ---------------- 제어 ----------------
    lc_ctrl_fsm u_ctrl_fsm (
        .clk       (aclk),
        .rst       (rst),
        .cmd_start (cmd_start),
        .cmd_stop  (cmd_stop),
        .cfg_div   (cfg_div),
        .cfg_mask  (cfg_mask),
        .cfg_src   (cfg_src),
        .overrun   (overrun),
        .tx_done   (tx_done),
        .tx_idle   (tx_idle),
        .state     (state),
        .run       (run),
        .clr       (clr),
        .flush     (flush),
        .allow_new (allow_new),
        .div       (div),
        .src_sel   (src_sel),
        .err_set   (err_set)
    );

    lc_axil_regs #(
        .C_ACLK_HZ  (C_ACLK_HZ),
        .CHUNK_LOG2 (CHUNK_LOG2),
        .ADDR_W     (C_S_AXI_ADDR_WIDTH)
    ) u_axil_regs (
        .clk           (aclk),
        .rst           (rst),
        .s_axi_awaddr  (s_axi_awaddr),
        .s_axi_awvalid (s_axi_awvalid),
        .s_axi_awready (s_axi_awready),
        .s_axi_wdata   (s_axi_wdata),
        .s_axi_wstrb   (s_axi_wstrb),
        .s_axi_wvalid  (s_axi_wvalid),
        .s_axi_wready  (s_axi_wready),
        .s_axi_bresp   (s_axi_bresp),
        .s_axi_bvalid  (s_axi_bvalid),
        .s_axi_bready  (s_axi_bready),
        .s_axi_araddr  (s_axi_araddr),
        .s_axi_arvalid (s_axi_arvalid),
        .s_axi_arready (s_axi_arready),
        .s_axi_rdata   (s_axi_rdata),
        .s_axi_rresp   (s_axi_rresp),
        .s_axi_rvalid  (s_axi_rvalid),
        .s_axi_rready  (s_axi_rready),
        .state         (state),
        .bank_status   ({full, rd_bank, wr_bank}),
        .err_set       (err_set),
        .clr           (clr),
        .chunks_sent   (chunks_sent),
        .cmd_start     (cmd_start),
        .cmd_stop      (cmd_stop),
        .cfg_div       (cfg_div),
        .cfg_mask      (cfg_mask),
        .cfg_src       (cfg_src),
        .irq           (irq)
    );

endmodule

`default_nettype wire
