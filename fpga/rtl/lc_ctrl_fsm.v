// lc_ctrl_fsm.v
// 제어 FSM. STATE 값 0~5는 STATE 레지스터로 드라이버에 그대로 보인다.
//
//   0 IDLE     정지. 설정 쓰기 가능
//   1 INIT     설정 래치, 카운터·뱅크·플래그 초기화 (1 clk)
//   2 FILL     수집 중, 아직 보낸 청크 0
//   3 RUN      수집 + 전송
//   4 STOPPING 입력 차단, 출력 flush -> tx_idle 이면 IDLE
//   5 ERROR    오버런. 새 샘플 기록 중단, 진행 중 패킷만 완결
//
// 우선순위: cmd_stop > overrun > 그 외
// err_set (1 clk 펄스): [0] OVERRUN, [1] BAD_CONFIG, [2] BAD_COMMAND
// STOPPING 중 STOP 재발행: 무시(오류 아님)
`timescale 1ns / 1ps
`default_nettype none

module lc_ctrl_fsm (
    input  wire        clk,
    input  wire        rst,
    input  wire        cmd_start,
    input  wire        cmd_stop,
    input  wire [15:0] cfg_div,
    input  wire [7:0]  cfg_mask,
    input  wire        cfg_src,
    input  wire        overrun,
    input  wire        tx_done,
    input  wire        tx_idle,
    output reg  [2:0]  state,
    output wire        run,
    output wire        clr,
    output wire        flush,
    output wire        allow_new,
    output reg  [15:0] div,
    output reg         src_sel,
    output reg  [2:0]  err_set
);

    localparam [2:0] S_IDLE     = 3'd0,
                     S_INIT     = 3'd1,
                     S_FILL     = 3'd2,
                     S_RUN      = 3'd3,
                     S_STOPPING = 3'd4,
                     S_ERROR    = 3'd5;

    localparam integer E_OVERRUN = 0, E_BAD_CONFIG = 1, E_BAD_COMMAND = 2;

    wire cfg_ok    = (cfg_div != 16'd0) && (cfg_mask == 8'hFF);
    wire both_cmd  = cmd_start && cmd_stop;
    wire start_req = cmd_start && !cmd_stop;

    always @(posedge clk) begin
        if (rst) begin
            state   <= S_IDLE;
            div     <= 16'd10;
            src_sel <= 1'b0;
            err_set <= 3'b000;
        end else begin
            err_set <= 3'b000;

            // START와 STOP을 한 번에 쓰면 STOP만 처리하고 BAD_COMMAND
            if (both_cmd)
                err_set[E_BAD_COMMAND] <= 1'b1;

            case (state)
                S_IDLE: begin
                    if (start_req) begin
                        if (cfg_ok) begin
                            state   <= S_INIT;
                            div     <= cfg_div;
                            src_sel <= cfg_src;
                        end else begin
                            err_set[E_BAD_CONFIG] <= 1'b1;
                        end
                    end
                    // IDLE에서 STOP: 아무 동작 없음
                end

                S_INIT: begin
                    if (cmd_stop)        state <= S_STOPPING;
                    else                 state <= S_FILL;
                    if (start_req)       err_set[E_BAD_COMMAND] <= 1'b1;
                end

                S_FILL: begin
                    if (cmd_stop)        state <= S_STOPPING;
                    else if (overrun) begin
                        state <= S_ERROR;
                        err_set[E_OVERRUN] <= 1'b1;
                    end else if (tx_done) state <= S_RUN;
                    if (start_req)       err_set[E_BAD_COMMAND] <= 1'b1;
                end

                S_RUN: begin
                    if (cmd_stop)        state <= S_STOPPING;
                    else if (overrun) begin
                        state <= S_ERROR;
                        err_set[E_OVERRUN] <= 1'b1;
                    end
                    if (start_req)       err_set[E_BAD_COMMAND] <= 1'b1;
                end

                S_STOPPING: begin
                    if (tx_idle)         state <= S_IDLE;
                    if (start_req)       err_set[E_BAD_COMMAND] <= 1'b1;
                end

                S_ERROR: begin
                    if (cmd_stop)        state <= S_STOPPING;
                    if (start_req)       err_set[E_BAD_COMMAND] <= 1'b1;
                end

                default: state <= S_IDLE;
            endcase
        end
    end

    // 상태 디코드 (Moore)
    assign run       = (state == S_FILL) || (state == S_RUN);
    assign clr       = (state == S_INIT);
    assign flush     = (state == S_INIT) || (state == S_STOPPING);
    assign allow_new = (state == S_FILL) || (state == S_RUN);

endmodule

`default_nettype wire
