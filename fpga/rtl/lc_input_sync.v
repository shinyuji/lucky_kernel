// lc_input_sync.v
// 외부 비동기 입력 din을 aclk에 맞춘다. 채널마다 FF 2단.
// - FF1은 IOB에 배치(채널 간 배선 편차 감소), FF1·FF2 모두 ASYNC_REG
// - 지연 2 clk, 리셋 없음(값이 매 클록 덮어써짐)
`timescale 1ns / 1ps
`default_nettype none

module lc_input_sync #(
    parameter integer W = 8
) (
    input  wire         clk,
    input  wire [W-1:0] din_async,
    output wire [W-1:0] din_sync
);

    (* ASYNC_REG = "TRUE", IOB = "TRUE" *) reg [W-1:0] sync1 = {W{1'b0}};
    (* ASYNC_REG = "TRUE" *)               reg [W-1:0] sync2 = {W{1'b0}};

    always @(posedge clk) begin
        sync1 <= din_async;
        sync2 <= sync1;
    end

    assign din_sync = sync2;

endmodule

`default_nettype wire
