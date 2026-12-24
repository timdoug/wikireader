# Quartus II 11.0 project for core_fit.v on the OneChipBook-12's FPGA.
# Run from a directory holding core_fit.v, core_fit.sdc, c33_core.sv, c33_float.sv and
# c33_decode.svh (core-fit.sh stages them).
load_package flow
project_new core_fit -overwrite
set_global_assignment -name FAMILY Cyclone
set_global_assignment -name DEVICE EP1C12Q240C8
set_global_assignment -name TOP_LEVEL_ENTITY core_fit
set_global_assignment -name VERILOG_FILE core_fit.v
set_global_assignment -name SYSTEMVERILOG_FILE c33_core.sv
set_global_assignment -name SYSTEMVERILOG_FILE c33_float.sv
set_global_assignment -name SEARCH_PATH .
set_global_assignment -name SDC_FILE core_fit.sdc
set_global_assignment -name USE_TIMEQUEST_TIMING_ANALYZER ON
set_global_assignment -name OPTIMIZATION_TECHNIQUE SPEED
set_global_assignment -name FITTER_EFFORT "STANDARD FIT"
set_global_assignment -name NUM_PARALLEL_PROCESSORS ALL
execute_flow -compile
project_close
