# Commands run by the real suite grouping functions, with synchronized test workers.
set -uo pipefail
TEST_OUTPUT_DIR=$1
worker=$2
SCRIPT_DIR=$3
scenario=$4
source "$SCRIPT_DIR/test_suite_groups.sh"
source "$TEST_OUTPUT_DIR/runner-functions.sh"
passed=11; failed=7; skipped=9; test_output="parent"; failures=(parent)

case "$scenario" in
schedule)
    suite=required; PROJECT_DIR=$TEST_OUTPUT_DIR; COMPILER=unused; RUN_TOOL=(unused); native_suffix=""
    run_auxiliary_test() {
        "$worker" --worker "$TEST_OUTPUT_DIR" plan "$1" || return
        passed=$((passed+1))
    }
    run_fixture_tests() {
        "$worker" --worker "$TEST_OUTPUT_DIR" plan fixture
    }
    passed=0; failed=0; skipped=0; test_output=""; failures=()

    source "$TEST_OUTPUT_DIR/required-plan.sh"

    run_auxiliary_test ordinary || exit
    collect_required_tests || exit
    [[ -f "$TEST_OUTPUT_DIR/build-arguments-started" ]] || exit 1
    printf '%s/%s/%s\n' "$passed" "$failed" "$skipped"
    ;;
rendezvous)
    run_fixture_tests() {
        "$worker" --worker "$TEST_OUTPUT_DIR" rendezvous fixture || return
        passed=$((passed+2)); failed=$((failed+1)); skipped=$((skipped+1))
        test_output=$'fixture output\nsecond line\n'
        failures=("fixture with whitespace")
    }
    run_incremental_tests() {
        "$worker" --worker "$TEST_OUTPUT_DIR" rendezvous incremental || return
        passed=$((passed+3)); skipped=$((skipped+2))
        test_output=$'incremental output\n'
    }
    start_test_group fixture run_fixture_tests
    fixture_worker=$test_group_worker
    start_test_group incremental run_incremental_tests
    incremental_worker=$test_group_worker
    "$worker" --worker "$TEST_OUTPUT_DIR" rendezvous auxiliary || exit
    passed=1; failed=1; skipped=0
    test_output=$'auxiliary output\n'; failures=(auxiliary)
    collect_test_group incremental "$incremental_worker" || exit
    collect_test_group fixture "$fixture_worker" || exit
    printf '%s/%s/%s\n%s' "$passed" "$failed" "$skipped" "$test_output"
    printf 'failure:%s\n' "${failures[@]}"
    ;;
crash)
    crash() { return 17; }
    start_test_group crashing crash
    collect_test_group crashing "$test_group_worker"
    ;;
workers)
    checks() {
        "$worker" --worker "$TEST_OUTPUT_DIR" workers "$1" || return
        passed=$2; failed=1; skipped=1
        test_output="$1 output"$'\n'
        failures=("$1 failure with whitespace")
    }
    passed=9; failed=9; skipped=9
    start_test_group one checks one 2
    one_worker=$test_group_worker
    start_test_group two checks two 3
    two_worker=$test_group_worker
    passed=1; failed=0; skipped=0; test_output=""; failures=()
    collect_test_group one "$one_worker" || exit
    collect_test_group two "$two_worker" || exit
    printf '%s/%s/%s\n%s' "$passed" "$failed" "$skipped" "$test_output"
    printf 'failure:%s\n' "${failures[@]}"
    ;;
statuses)
    suite=required; execution_timeout_scale=1; GREEN=""; RED=""
    now_ms() { printf -v "$1" 0; }
    elapsed_ms_since() { printf -v "$2" 0; }
    run_with_timeout() { shift; "$@"; }
    append_test_result() { :; }
    append_test_output() { :; }
    passed=0; failed=0; skipped=0; test_output=""; failures=()
    start_test_group passing run_auxiliary_test incremental_compilation 10 true
    passing_worker=$test_group_worker
    collect_test_group passing "$passing_worker" || exit
    failing_check() { printf 'first failure detail\nsecond failure detail\n' >&2; return 1; }
    start_test_group failing run_auxiliary_test incremental_compilation 10 failing_check
    failing_worker=$test_group_worker
    collect_test_group failing "$failing_worker" || exit
    printf '%s/%s/%s\n' "$passed" "$failed" "$skipped"
    printf 'failure:%s\n' "${failures[@]}"
    ;;
fixture-error|cache-error|toolchain-error|compiler-error)
    crashed() { return 17; }
    completed() { passed=2; test_output="completed output"; }
    passed=0; failed=0; skipped=0; test_output=""; failures=()
    fixture_workers=()
    fixture_job=completed; cache_job=completed; toolchain_job=completed; compiler_job=completed
    case "$scenario" in
        fixture-error) fixture_job=crashed ;;
        cache-error) cache_job=crashed ;;
        toolchain-error) toolchain_job=crashed ;;
        compiler-error) compiler_job=crashed ;;
    esac
    start_test_group fixture_0 "$fixture_job"
    fixture_workers+=("$test_group_worker")
    for partition in 1 2 3; do
        start_test_group "fixture_$partition" completed
        fixture_workers+=("$test_group_worker")
    done
    start_test_group incremental completed
    incremental_worker=$test_group_worker
    start_test_group toolchain "$toolchain_job"
    toolchain_worker=$test_group_worker
    start_test_group data_declarations "$cache_job"
    data_declarations_worker=$test_group_worker
    start_test_group compiler "$compiler_job"
    compiler_worker=$test_group_worker
    status=0
    collect_required_tests || status=$?
    printf '%s/%s/%s\n' "$status" "$passed" "$test_output"
    ;;
*) exit 2 ;;
esac
