// lc_bram_pp.v
// 뱅크 A/B를 담는 simple dual-port RAM. 32bit x 2^(CHUNK_LOG2+1) word.
//   addr[CHUNK_LOG2] = 뱅크 (0 = A, 1 = B)
//   포트 A: 쓰기 전용 (packer), 포트 B: 읽기 전용 (stream_tx)
//   읽기 지연 2 clk: raddr를 준 클록 c -> 클록 c+2에 rdata 유효
//     c 끝: rd1 <= mem[raddr],  c+1 끝: rdata <= rd1
// Vivado는 이 코드를 RAMB36 + 출력 레지스터로 추론한다(기본 64 KiB x 2 = RAMB36 32개).
// 내용은 리셋하지 않는다. FULL 뱅크만 읽으므로 쓰레기 값이 나가지 않는다.
`timescale 1ns / 1ps
`default_nettype none

module lc_bram_pp #(
    parameter integer CHUNK_LOG2 = 14
) (
    input  wire                  clk,
    input  wire                  we,
    input  wire [CHUNK_LOG2:0]   waddr,
    input  wire [31:0]           wdata,
    input  wire [CHUNK_LOG2:0]   raddr,
    output reg  [31:0]           rdata
);

    localparam integer DEPTH = (1 << (CHUNK_LOG2 + 1));

    (* ram_style = "block" *) reg [31:0] mem [0:DEPTH-1];
    reg [31:0] rd1;

    always @(posedge clk) begin
        if (we)
            mem[waddr] <= wdata;
    end

    always @(posedge clk) begin
        rd1   <= mem[raddr];
        rdata <= rd1;
    end

endmodule

`default_nettype wire
