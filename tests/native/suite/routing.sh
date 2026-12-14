now_ms() { printf -v "$1" 0; }
elapsed_ms_since() { printf -v "$2" 0; }
run_with_timeout() { return 0; }
append_test_result() { :; }
execution_timeout_scale=1
passed=0
failed=0
