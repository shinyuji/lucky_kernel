// lc_packer.v
// 샘플 4개를 32bit word 하나로 모아 BRAM에 쓴다.
//   word = {s3, s2, s1, s0}  (s0가 [7:0], DDR에서 먼저 오는 바이트)
// 한 뱅크 = 2^CHUNK_LOG2 word (기본 14 -> 16,384 word = 64 KiB).
// 쓰려는 순간 그 뱅크가 아직 FULL(전송 전)이면 쓰지 않고 overrun 펄스.
// 출력은 모두 레지스터(1 clk 뒤 BRAM에 기록).
`timescale 1ns / 1ps
`default_nettype none

module lc_packer #(
    parameter integer CHUNK_LOG2 = 14
) (
    input  wire                  clk,
    input  wire                  rst,
    input  wire                  clr,
    input  wire                  sample_ce,
    input  wire [7:0]            sample,
    input  wire                  wr_bank,        // bank_ctrl: 지금 쓰는 뱅크
    input  wire                  bank_full_wr,   // bank_ctrl: full[wr_bank]
    output reg                   bram_we,
    output reg  [CHUNK_LOG2:0]   bram_waddr,     // {wr_bank, word_idx}
    output reg  [31:0]           bram_wdata,
    output reg                   bank_done,      // 뱅크 마지막 word 기록 클록에 1
    output reg                   overrun         // 1 clk 펄스
);

    localparam [CHUNK_LOG2-1:0] LAST_WORD = {CHUNK_LOG2{1'b1}};

    reg [1:0]            lane;
    reg [23:0]           buf24;      // lane 0~2 바이트 보관
    reg [CHUNK_LOG2-1:0] word_idx;

    wire word_ready = sample_ce && (lane == 2'd3);

    always @(posedge clk) begin
        if (rst || clr) begin
            lane       <= 2'd0;
            buf24      <= 24'd0;
            word_idx   <= {CHUNK_LOG2{1'b0}};
            bram_we    <= 1'b0;
            bram_waddr <= {(CHUNK_LOG2+1){1'b0}};
            bram_wdata <= 32'd0;
            bank_done  <= 1'b0;
            overrun    <= 1'b0;
        end else begin
            bram_we   <= 1'b0;
            bank_done <= 1'b0;
            overrun   <= 1'b0;

            if (sample_ce) begin
                lane <= lane + 2'd1;
                case (lane)
                    2'd0: buf24[7:0]   <= sample;
                    2'd1: buf24[15:8]  <= sample;
                    2'd2: buf24[23:16] <= sample;
                    default: ;
                endcase
            end

            if (word_ready) begin
                if (!bank_full_wr) begin
                    bram_we    <= 1'b1;
                    bram_waddr <= {wr_bank, word_idx};
                    bram_wdata <= {sample, buf24};
                    word_idx   <= word_idx + 1'b1;
                    bank_done  <= (word_idx == LAST_WORD);
                end else begin
                    // 보내는 중인 뱅크를 덮어쓰지 않는다. 데이터는 버리고 알림.
                    overrun <= 1'b1;
                end
            end
        end
    end

endmodule

`default_nettype wire
