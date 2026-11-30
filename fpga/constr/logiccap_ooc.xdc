# Clock for out-of-context (IP only) synthesis.
# In the Block Design the PS pl_clk0 defines the clock, so this file is not used there.
create_clock -period 10.000 -name aclk [get_ports aclk]
