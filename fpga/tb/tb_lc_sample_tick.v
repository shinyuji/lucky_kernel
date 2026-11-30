// tb_lc_sample_tick.v : sample_ce 간격 검사 (div = 1, 4, 10)
`timescale 1ns / 1ps

module tb_lc_sample_tick;

    reg clk = 1'b0;
    always #5 clk = ~clk;

    reg        rst = 1'b1, clr = 1'b0, en = 1'b0;
    reg [15:0] div = 16'd10;
    wire       ce;

    lc_sample_tick dut (.clk(clk), .rst(rst), .clr(clr), .en(en), .div(div), .sample_ce(ce));

    integer errors = 0;
    integer last_t, n_ce, gap;

    task run_div;
        input [15:0] d;
        integer k;
        begin
            @(posedge clk); en <= 1'b0; div <= d; clr <= 1'b1;
            @(posedge clk); clr <= 1'b0; en <= 1'b1;
            // en이 켜진 첫 클록에 ce = 1 이어야 함
            @(posedge clk);
            if (ce !== 1'b1) begin errors = errors + 1; $display("FAIL div=%0d: no ce on first cycle", d); end
            last_t = 0; n_ce = 1;
            for (k = 1; k <= 20 * d + 5; k = k + 1) begin
                @(posedge clk);
                if (ce === 1'b1) begin
                    gap = k - last_t;
                    if (gap != ((d == 0) ? 1 : d)) begin
                        errors = errors + 1;
                        $display("FAIL div=%0d: gap %0d", d, gap);
                    end
                    last_t = k; n_ce = n_ce + 1;
                end
            end
            $display("div=%0d: %0d sample_ce pulses checked", d, n_ce);
            en <= 1'b0;
        end
    endtask

    initial begin
        repeat (3) @(posedge clk);
        rst <= 1'b0;
        run_div(16'd1);
        run_div(16'd4);
        run_div(16'd10);
        // en = 0 이면 ce 없음
        @(posedge clk); en <= 1'b0;
        repeat (30) begin
            @(posedge clk);
            if (ce !== 1'b0) begin errors = errors + 1; $display("FAIL: ce while en=0"); end
        end
        if (errors == 0) $display("==== PASS: tb_lc_sample_tick ====");
        else             $display("==== FAIL: %0d errors ====", errors);
        $finish;
    end

endmodule
