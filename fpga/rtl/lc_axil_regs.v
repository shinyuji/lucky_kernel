// lc_axil_regs.v
// AXI4-Lite slave 레지스터 (32bit, 주소 4 KB). 인터페이스 명세 3절과 같은 맵.
//
//   0x000 IP_ID         RO   0x4C4B4C41 "LKLA"
//   0x004 ABI_VERSION   RO   0x00020000
//   0x008 CAPABILITIES  RO   0x00000003  bit0 counter8, bit1 ERR irq
//   0x00C ACLK_HZ       RO   C_ACLK_HZ
//   0x010 CHUNK_BYTES   RO   4 << CHUNK_LOG2 (65,536)
//   0x014 CONTROL       WO   bit0 START, bit1 STOP (1 clk 펄스), 읽기 0
//   0x018 SAMPLE_DIV    RW   [15:0], 리셋 10
//   0x01C CHANNEL_MASK  RW   [7:0],  리셋 0xFF
//   0x020 SRC_SEL       RW   [0],    리셋 0
//   0x024 STATE         RO   [2:0] state, [8] wr_bank, [9] rd_bank, [11:10] full
//   0x028 ERR_FLAGS     RW1C bit0 OVERRUN, bit1 BAD_CONFIG, bit2 BAD_COMMAND
//   0x02C IRQ_STATUS    RW1C bit0 ERR
//   0x030 IRQ_ENABLE    RW   bit0 ERR, 리셋 0
//   0x034 CHUNKS_SENT   RO
//   0x038~0x044         예약 (읽기 0)
//   0x048 SCRATCH       RW   MMIO 시험용
//
// 규칙
//   - 응답은 항상 OKAY. 미사용 주소: 읽기 0, 쓰기 무시
//   - AW와 W는 따로 와도 된다. 둘 다 받은 뒤 기록하고 B 응답
//   - WSTRB 바이트 단위 반영 (CONTROL은 wstrb[0]일 때만)
//   - 설정 레지스터(SAMPLE_DIV, CHANNEL_MASK, SRC_SEL)는 STATE == IDLE일 때만 반영,
//     그 외에는 무시하고 BAD_COMMAND
//   - ERR_FLAGS는 clr(INIT)에서 0. 같은 클록의 set이 clear보다 우선
//   - IRQ_STATUS.ERR은 err_set이 1인 클록에 set
//   - irq = |(IRQ_STATUS & IRQ_ENABLE), level-high
`timescale 1ns / 1ps
`default_nettype none

module lc_axil_regs #(
    parameter integer C_ACLK_HZ  = 100000000,
    parameter integer CHUNK_LOG2 = 14,
    parameter integer ADDR_W     = 12
) (
    input  wire              clk,
    input  wire              rst,

    // AXI4-Lite slave
    input  wire [ADDR_W-1:0] s_axi_awaddr,
    input  wire              s_axi_awvalid,
    output wire              s_axi_awready,
    input  wire [31:0]       s_axi_wdata,
    input  wire [3:0]        s_axi_wstrb,
    input  wire              s_axi_wvalid,
    output wire              s_axi_wready,
    output wire [1:0]        s_axi_bresp,
    output reg               s_axi_bvalid,
    input  wire              s_axi_bready,
    input  wire [ADDR_W-1:0] s_axi_araddr,
    input  wire              s_axi_arvalid,
    output wire              s_axi_arready,
    output reg  [31:0]       s_axi_rdata,
    output wire [1:0]        s_axi_rresp,
    output reg               s_axi_rvalid,
    input  wire              s_axi_rready,

    // 코어 쪽
    input  wire [2:0]        state,
    input  wire [3:0]        bank_status,   // {full[1], full[0], rd_bank, wr_bank}
    input  wire [2:0]        err_set,
    input  wire              clr,
    input  wire [31:0]       chunks_sent,
    output reg               cmd_start,
    output reg               cmd_stop,
    output reg  [15:0]       cfg_div,
    output reg  [7:0]        cfg_mask,
    output reg               cfg_src,
    output wire              irq
);

    localparam [31:0] IP_ID_VAL = 32'h4C4B4C41;
    localparam [31:0] ABI_VAL   = 32'h00020000;
    localparam [31:0] CAPS_VAL  = 32'h00000003;
    localparam [31:0] ACLK_VAL  = C_ACLK_HZ;
    localparam [31:0] CHUNK_VAL = (32'd4 << CHUNK_LOG2);

    localparam [9:0] A_IP_ID    = 10'd0,   // 워드 인덱스 = 주소[11:2]
                     A_ABI      = 10'd1,
                     A_CAPS     = 10'd2,
                     A_ACLK     = 10'd3,
                     A_CHUNK    = 10'd4,
                     A_CONTROL  = 10'd5,
                     A_DIV      = 10'd6,
                     A_MASK     = 10'd7,
                     A_SRC      = 10'd8,
                     A_STATE    = 10'd9,
                     A_ERR      = 10'd10,
                     A_IRQ_STAT = 10'd11,
                     A_IRQ_EN   = 10'd12,
                     A_CHUNKS   = 10'd13,
                     A_SCRATCH  = 10'd18;   // 0x048

    reg [2:0]  err_flags;
    reg        irq_status;
    reg        irq_enable;
    reg [31:0] scratch;

    // ---------------- 쓰기 채널 ----------------
    reg              aw_hold, w_hold;
    reg [ADDR_W-1:0] aw_addr;
    reg [31:0]       w_data;
    reg [3:0]        w_strb;

    assign s_axi_awready = !aw_hold && !s_axi_bvalid;
    assign s_axi_wready  = !w_hold  && !s_axi_bvalid;
    assign s_axi_bresp   = 2'b00;

    wire       do_write = aw_hold && w_hold && !s_axi_bvalid;
    wire [9:0] widx     = aw_addr[11:2];
    wire       idle     = (state == 3'd0);

    function [31:0] apply_strb;
        input [31:0] old;
        input [31:0] new_v;
        input [3:0]  strb;
        begin
            apply_strb[7:0]   = strb[0] ? new_v[7:0]   : old[7:0];
            apply_strb[15:8]  = strb[1] ? new_v[15:8]  : old[15:8];
            apply_strb[23:16] = strb[2] ? new_v[23:16] : old[23:16];
            apply_strb[31:24] = strb[3] ? new_v[31:24] : old[31:24];
        end
    endfunction

    wire [31:0] div_new  = apply_strb({16'd0, cfg_div},  w_data, w_strb);
    wire [31:0] mask_new = apply_strb({24'd0, cfg_mask}, w_data, w_strb);

    // 쓰기 때문에 생기는 BAD_COMMAND (IDLE 아닐 때 설정 쓰기)
    wire cfg_write   = do_write && ((widx == A_DIV) || (widx == A_MASK) || (widx == A_SRC));
    wire wr_bad_cmd  = cfg_write && !idle;
    // W1C 값 (wstrb[0]일 때만 의미 있음: 해당 비트가 모두 [7:0] 안에 있음)
    wire [2:0] err_w1c = (do_write && widx == A_ERR      && w_strb[0]) ? w_data[2:0] : 3'b000;
    wire       irq_w1c = (do_write && widx == A_IRQ_STAT && w_strb[0]) ? w_data[0]   : 1'b0;

    always @(posedge clk) begin
        if (rst) begin
            aw_hold      <= 1'b0;
            w_hold       <= 1'b0;
            aw_addr      <= {ADDR_W{1'b0}};
            w_data       <= 32'd0;
            w_strb       <= 4'd0;
            s_axi_bvalid <= 1'b0;
            cmd_start    <= 1'b0;
            cmd_stop     <= 1'b0;
            cfg_div      <= 16'd10;
            cfg_mask     <= 8'hFF;
            cfg_src      <= 1'b0;
            irq_enable   <= 1'b0;
            scratch      <= 32'd0;
        end else begin
            cmd_start <= 1'b0;
            cmd_stop  <= 1'b0;

            if (s_axi_awvalid && s_axi_awready) begin
                aw_hold <= 1'b1;
                aw_addr <= s_axi_awaddr;
            end
            if (s_axi_wvalid && s_axi_wready) begin
                w_hold <= 1'b1;
                w_data <= s_axi_wdata;
                w_strb <= s_axi_wstrb;
            end

            if (do_write) begin
                aw_hold      <= 1'b0;
                w_hold       <= 1'b0;
                s_axi_bvalid <= 1'b1;
                case (widx)
                    A_CONTROL: if (w_strb[0]) begin
                        cmd_start <= w_data[0];
                        cmd_stop  <= w_data[1];
                    end
                    A_DIV:     if (idle) cfg_div  <= div_new[15:0];
                    A_MASK:    if (idle) cfg_mask <= mask_new[7:0];
                    A_SRC:     if (idle && w_strb[0]) cfg_src <= w_data[0];
                    A_IRQ_EN:  if (w_strb[0]) irq_enable <= w_data[0];
                    A_SCRATCH: scratch <= apply_strb(scratch, w_data, w_strb);
                    default: ;
                endcase
            end else if (s_axi_bvalid && s_axi_bready) begin
                s_axi_bvalid <= 1'b0;
            end
        end
    end

    // ERR_FLAGS / IRQ_STATUS : set 우선, 그 다음 clear
    wire [2:0] err_set_all = err_set | {wr_bad_cmd, 2'b00};

    always @(posedge clk) begin
        if (rst) begin
            err_flags  <= 3'b000;
            irq_status <= 1'b0;
        end else begin
            if (clr)
                err_flags <= err_set_all;
            else
                err_flags <= (err_flags & ~err_w1c) | err_set_all;

            irq_status <= (irq_status & ~irq_w1c) | (|err_set_all);
        end
    end

    assign irq = irq_status & irq_enable;

    // ---------------- 읽기 채널 ----------------
    assign s_axi_arready = !s_axi_rvalid;
    assign s_axi_rresp   = 2'b00;

    reg [31:0] rmux;
    always @(*) begin
        case (s_axi_araddr[11:2])
            A_IP_ID:    rmux = IP_ID_VAL;
            A_ABI:      rmux = ABI_VAL;
            A_CAPS:     rmux = CAPS_VAL;
            A_ACLK:     rmux = ACLK_VAL;
            A_CHUNK:    rmux = CHUNK_VAL;
            A_DIV:      rmux = {16'd0, cfg_div};
            A_MASK:     rmux = {24'd0, cfg_mask};
            A_SRC:      rmux = {31'd0, cfg_src};
            A_STATE:    rmux = {20'd0, bank_status[3:2], bank_status[1], bank_status[0], 5'd0, state};
            A_ERR:      rmux = {29'd0, err_flags};
            A_IRQ_STAT: rmux = {31'd0, irq_status};
            A_IRQ_EN:   rmux = {31'd0, irq_enable};
            A_CHUNKS:   rmux = chunks_sent;
            A_SCRATCH:  rmux = scratch;
            default:    rmux = 32'd0;   // CONTROL, 예약, 미사용
        endcase
    end

    always @(posedge clk) begin
        if (rst) begin
            s_axi_rvalid <= 1'b0;
            s_axi_rdata  <= 32'd0;
        end else if (s_axi_arvalid && s_axi_arready) begin
            s_axi_rvalid <= 1'b1;
            s_axi_rdata  <= rmux;
        end else if (s_axi_rvalid && s_axi_rready) begin
            s_axi_rvalid <= 1'b0;
        end
    end

endmodule

`default_nettype wire
