# xsim GUI wave setup: add key signals and run to the end
add_wave_divider "clock / control"
add_wave /tb_logiccap_ip/aclk /tb_logiccap_ip/aresetn
add_wave /tb_logiccap_ip/dut/state /tb_logiccap_ip/dut/run /tb_logiccap_ip/dut/clr /tb_logiccap_ip/dut/flush
add_wave_divider "sampling / bank"
add_wave /tb_logiccap_ip/dut/sample_ce /tb_logiccap_ip/dut/sample
add_wave /tb_logiccap_ip/dut/bram_we /tb_logiccap_ip/dut/bram_waddr /tb_logiccap_ip/dut/bank_done /tb_logiccap_ip/dut/overrun
add_wave /tb_logiccap_ip/dut/wr_bank /tb_logiccap_ip/dut/rd_bank /tb_logiccap_ip/dut/full /tb_logiccap_ip/dut/send_req
add_wave_divider "AXIS"
add_wave /tb_logiccap_ip/tdata /tb_logiccap_ip/tlast /tb_logiccap_ip/tvalid /tb_logiccap_ip/tready
add_wave /tb_logiccap_ip/dut/tx_done /tb_logiccap_ip/dut/chunks_sent
add_wave_divider "AXI-Lite / irq"
add_wave /tb_logiccap_ip/awaddr /tb_logiccap_ip/awvalid /tb_logiccap_ip/awready /tb_logiccap_ip/wdata /tb_logiccap_ip/wvalid /tb_logiccap_ip/wready
add_wave /tb_logiccap_ip/araddr /tb_logiccap_ip/rdata /tb_logiccap_ip/rvalid /tb_logiccap_ip/irq
run all
