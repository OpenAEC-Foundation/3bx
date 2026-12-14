run_only=$3
suite_worker=$4
suite=required
SCRIPT_DIR=$1
PROJECT_DIR=$1
DYNLEX_TEST_BASH=$2
build_args=()
cmake() { printf 'UNEXPECTED_PREBUILD\n'; return 1; }
run_with_timeout() { printf 'TIMED_SUITE:%s\n' "$1"; }
