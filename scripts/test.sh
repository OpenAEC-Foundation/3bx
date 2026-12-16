#!/bin/bash
set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
suite=required
run_only=false
suite_worker=false
build_args=()
for arg in "$@"; do
    case "$arg" in
    --integration) suite=integration ;;
    --compiler-regressions) suite=compiler-regressions ;;
    --run-only) run_only=true ;;
    --suite-worker) run_only=true; suite_worker=true ;;
    *) build_args+=("$arg") ;;
    esac
done
TESTS_DIR="$PROJECT_DIR/tests/$suite"

is_windows=false
execution_timeout_scale=1
case "$(uname -s | tr '[:upper:]' '[:lower:]')" in
    *mingw*|*msys*|*cygwin*)
        is_windows=true
        # Process and on-demand tool startup is substantially slower and more variable under Git Bash.
        execution_timeout_scale=3
        ;;
esac

if ! DYNLEX_TEST_BASH="$(command -v bash)" || [[ ! -f "$DYNLEX_TEST_BASH" ]]; then
    echo "The test suite requires Bash." >&2
    exit 1
fi
if [[ "$is_windows" == "true" ]]; then
    if ! command -v cygpath >/dev/null 2>&1; then
        echo "The Windows test suite requires Git Bash's cygpath." >&2
        exit 1
    fi
    DYNLEX_TEST_BASH="$(cygpath -w "$DYNLEX_TEST_BASH")"
fi
export DYNLEX_TEST_BASH

native_suffix=""
if [[ "$is_windows" == "true" ]]; then
    native_suffix=".exe"
fi
COMPILER="$PROJECT_DIR/build/dynlex$native_suffix"
# Compile one-shot drivers quickly. Each test selects its own fixture optimization flags.
RUN_TOOL=("$COMPILER" -O0 run)
DYNLEX_WATCHDOG="$SCRIPT_DIR/test_process_runner.dl"

# Colors
RED=$'\033[0;31m'
GREEN=$'\033[0;32m'
YELLOW=$'\033[0;33m'
NC=$'\033[0m'

passed=0
failed=0
skipped=0
failures=()
test_output=""

# Known failing tests — these don't count as unexpected failures
KNOWN_FAILURES=""

now_ms() {
    local timestamp="${EPOCHREALTIME:-}"
    if [[ -n "$timestamp" ]]; then
        local fraction="${timestamp#*.}"
        printf -v "$1" '%d' "$(( ${timestamp%.*} * 1000 + 10#${fraction:0:3} ))"
    else
        # The macOS system Bash has SECONDS but no EPOCHREALTIME.
        printf -v "$1" '%d' "$((SECONDS * 1000))"
    fi
}

elapsed_ms_since() {
    local finish_ms
    now_ms finish_ms
    printf -v "$2" '%d' "$((finish_ms - $1))"
}

append_test_output() {
    test_output+="$1"$'\n'
}

append_test_result() {
    local status="$1"
    local color="$2"
    local test_name="$3"
    local detail="${4:-}"
    local elapsed_ms="${5:-}"
    local line="${color}${status}${NC} $test_name"

    if [[ -n "$detail" ]]; then
        line+=" ($detail"
        if [[ -n "$elapsed_ms" ]]; then
            line+=", ${elapsed_ms} ms"
        fi
        line+=")"
    elif [[ -n "$elapsed_ms" ]]; then
        line+=" (${elapsed_ms} ms)"
    fi

    append_test_output "$line"
    if [[ "$status" == "FAIL" ]]; then
        printf '%s\n' "$line" >&2
    fi
}

run_with_timeout() {
    local seconds="$1"
    shift
    local arguments_file=""
    local standard_input_file=""
    local standard_input_bytes_file=""
    local working_directory_file=""
    local environment_file=""
    local isolate_temporaries=false
    local stream_output=false
    while [[ "${1:-}" == --* ]]; do
        if [[ "$1" == --stream-output ]]; then
            stream_output=true
            shift
            continue
        fi
        if [[ $# -lt 2 ]]; then
            echo "run_with_timeout: ${1:-option} requires a path" >&2
            return 125
        fi
        case "$1" in
        --arguments-file) arguments_file="$2" ;;
        --standard-input-bytes-file) standard_input_bytes_file="$2" ;;
        --standard-input-file) standard_input_file="$2" ;;
        --working-directory-file) working_directory_file="$2" ;;
        --environment-file) environment_file="$2" ;;
        --isolate-temporaries) isolate_temporaries="$2" ;;
        *)
            echo "run_with_timeout: unknown option $1" >&2
            return 125
            ;;
        esac
        shift 2
    done
    local -a watchdog=("$DYNLEX_WATCHDOG")
    if [[ "$DYNLEX_WATCHDOG" == *.dl ]]; then watchdog=("${RUN_TOOL[@]}" "$DYNLEX_WATCHDOG" --); fi
    "${watchdog[@]}" "$seconds" "$arguments_file" "$standard_input_file" "$standard_input_bytes_file" "$working_directory_file" "$environment_file" "$PROJECT_DIR" "$isolate_temporaries" "$stream_output" "$@"
}

if [[ "$run_only" != "true" ]]; then
    printf '%s\n' "${YELLOW}Building compiler...${NC}"
    "$SCRIPT_DIR/build.sh" --test-tools "${build_args[@]+"${build_args[@]}"}"
    build_exit=$?
    if [[ $build_exit -ne 0 ]]; then
        printf '%s\n' "${RED}Build failed.${NC}"
        exit $build_exit
    fi
    printf '%s\n' "${GREEN}Compiler build complete.${NC}"
fi

if [[ "$suite" == required && "$suite_worker" != true ]]; then
    run_with_timeout 120 --isolate-temporaries true --stream-output "$DYNLEX_TEST_BASH" "$SCRIPT_DIR/test.sh" --suite-worker
    suite_exit=$?
    if [[ $suite_exit -eq 124 ]]; then
        printf '%s\n' "${RED}Required tests exceeded the 120-second budget.${NC}"
    fi
    exit "$suite_exit"
fi

if ! (cd "$PROJECT_DIR" && "${RUN_TOOL[@]}" "$SCRIPT_DIR/check_no_elf_binaries.dl"); then
    exit 1
fi
if ! TEST_OUTPUT_DIR="$(mktemp -d "${TMPDIR:-/tmp}/dynlex-${suite}-tests.XXXXXX")"; then
    echo "Failed to create the test output directory." >&2
    exit 1
fi

cleanup_test_output() {
    rm -rf -- "$TEST_OUTPUT_DIR"
}
trap cleanup_test_output EXIT

now_ms total_start_ms
DYNLEX_WATCHDOG="$TEST_OUTPUT_DIR/watchdog$native_suffix"
"$COMPILER" "$SCRIPT_DIR/test_process_runner.dl" -O0 -o "$DYNLEX_WATCHDOG" || exit "$?"
export DYNLEX_WATCHDOG
if [[ "$suite" != compiler-regressions ]]; then
    FIXTURE_RUNNER="$TEST_OUTPUT_DIR/fixtures$native_suffix"
    "$COMPILER" "$SCRIPT_DIR/fixture_runner.dl" -O0 -o "$FIXTURE_RUNNER" || exit "$?"
fi

run_fixture_tests() {
    local fixture_shard=${1:-0} fixture_shards=${2:-1}
    local fixture_directory="$TEST_OUTPUT_DIR/fixtures-$fixture_shard"
    "$FIXTURE_RUNNER" \
        "$PROJECT_DIR" "$COMPILER" "$TESTS_DIR" "$fixture_directory" "$suite" \
        "$fixture_shard" "$fixture_shards" "$fixture_directory/results" || return "$?"
    collect_test_results "$fixture_directory/results"
}

source "$SCRIPT_DIR/test_suite_groups.sh"

run_auxiliary_test() {
    local test_name="$1"
    local test_suite=integration
    case "$test_name" in
    elf_binary_guard|dl_file_discovery|fixture_compile_budget|fixture_runner|process_runner_contracts|required_focus|suite_groups|diagnostic_expectations|process_error_mode|timeout_process_tree_build|dependency_installer|runtime_feature_macros|embedded_directory|project_version|llvm_toolchain|build_arguments|entrypoint_checker|numeric_literals|class_layout|llvm_optimizer|compiler_identity|storage_scope_index|incremental_compilation|incremental_required_schedule|incremental_cache_entries|data_declaration_cache|data_declaration_schedule|cache_codec|import_root_consistency|pattern_precedence|associative_grouping|compiler_stack|nested_timeout|timeout_output|project_package_imports|project_package_manager|benchmark_staging|dap_restart)
        test_suite=required ;;
    incremental_regression_base|incremental_regression_dependencies|incremental_regression_native)
        test_suite=compiler-regressions ;;
    esac
    if [[ "$suite" != "$test_suite" && !( "$suite" == integration && "$test_suite" == compiler-regressions ) ]]; then
        return
    fi
    local base_timeout_seconds="$2"
    local timeout_seconds=$((base_timeout_seconds * execution_timeout_scale))
    shift 2

    local test_start_ms
    local auxiliary_output
    local auxiliary_exit
    local test_elapsed_ms
    echo "Testing $test_name..."
    now_ms test_start_ms
    auxiliary_output=$(run_with_timeout "$timeout_seconds" "$@" 2>&1)
    auxiliary_exit=$?
    elapsed_ms_since "$test_start_ms" test_elapsed_ms
    local progress="Auxiliary check $test_name finished in $test_elapsed_ms ms (exit $auxiliary_exit)."
    if [[ $auxiliary_exit -ne 0 && -n "$auxiliary_output" ]]; then
        progress+=$'\n'"$auxiliary_output"
    fi
    printf '%s\n' "$progress" >&2
    if [[ $auxiliary_exit -eq 0 ]]; then
        append_test_result "PASS" "$GREEN" "$test_name" "" "$test_elapsed_ms"
        ((passed++))
    else
        append_test_result "FAIL" "$RED" "$test_name" "exit $auxiliary_exit" "$test_elapsed_ms"
        [[ -n "$auxiliary_output" ]] && append_test_output "  $auxiliary_output"
        ((failed++)) || true
        failures+=("$test_name")
    fi
    return 0
}

run_toolchain_checks() {
    run_auxiliary_test "llvm_toolchain" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_llvm_toolchain.dl" -- "$PROJECT_DIR"
    run_auxiliary_test "build_arguments" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_build_arguments.dl" -- "$PROJECT_DIR"
}

if [[ "$suite" == required ]]; then
    start_test_group incremental run_auxiliary_test \
        "incremental_compilation" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_incremental_compilation.dl" -- "$PROJECT_DIR" "$COMPILER" --required
    incremental_worker=$test_group_worker
    start_test_group toolchain run_toolchain_checks
    toolchain_worker=$test_group_worker
    # Finish this short serial edit sequence before fixture and cache-edit
    # fanout competes for compiler/linker startup within its own time budget.
    wait "$incremental_worker" || exit "$?"
fi

if [[ "$suite" == required ]]; then
    # Keep these short edit sequences ahead of fixture fanout while the
    # independent source-only guard runs against the checkout.
    start_test_group data_declarations run_auxiliary_test \
        "data_declaration_cache" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_data_declaration_cache.dl" -- "$PROJECT_DIR" "$COMPILER"
    data_declarations_worker=$test_group_worker
    run_auxiliary_test "elf_binary_guard" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_no_elf_binaries.dl"
    wait "$data_declarations_worker" || exit "$?"
fi

run_compiler_checks() {
    run_auxiliary_test "entrypoint_checker" 60 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_entrypoint_checker.dl" -- "$COMPILER"
    run_auxiliary_test "numeric_literals" 30 "$PROJECT_DIR/build/dynlex_numeric_literal_test$native_suffix"
    run_auxiliary_test "class_layout" 30 "$PROJECT_DIR/build/dynlex_class_layout_test$native_suffix"
    run_auxiliary_test "llvm_optimizer" 10 "$PROJECT_DIR/build/dynlex_llvm_optimizer_test$native_suffix"
    run_auxiliary_test "compiler_identity" 10 "$PROJECT_DIR/build/dynlex_compiler_identity_test$native_suffix"
    run_auxiliary_test "storage_scope_index" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_storage_scope_index.dl" -- "$PROJECT_DIR" "$COMPILER"
    run_auxiliary_test "incremental_cache_entries" 600 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_incremental_cache_entries.dl" -- "$PROJECT_DIR"
    run_auxiliary_test "cache_codec" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_cache_codec.dl" -- "$PROJECT_DIR"
    run_auxiliary_test "import_root_consistency" 60 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_import_roots.dl" -- "$PROJECT_DIR" "$COMPILER"
    run_auxiliary_test "project_package_imports" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_package_imports.dl" -- "$PROJECT_DIR" "$COMPILER"
    run_auxiliary_test "project_package_manager" 30 node --test "$PROJECT_DIR"/packages/tests/*.test.mjs
    run_auxiliary_test "pattern_precedence" 60 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_pattern_precedence.dl" -- "$COMPILER" "$PROJECT_DIR/tests/native/precedence/operators.dl"
    run_auxiliary_test "associative_grouping" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_associative_grouping.dl" -- "$COMPILER"
    run_auxiliary_test "compiler_stack" 45 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_compiler_stack.dl" -- "$COMPILER"
}

# Keep the compiler checks independent of suite infrastructure and process tests.
# Integration checks keep their existing single-group memory budget.
if [[ "$suite" == required ]]; then
    start_test_group compiler run_compiler_checks
    compiler_worker=$test_group_worker
    fixture_workers=()
    fixture_partitions=$(source "$SCRIPT_DIR/llvm_toolchain.sh" && dynlex_parallel_jobs) || exit "$?"
    if ((fixture_partitions > 8)); then fixture_partitions=8; fi
    for ((partition=0; partition<fixture_partitions; partition++)); do
        start_test_group "fixture_$partition" run_fixture_tests "$partition" "$fixture_partitions"
        fixture_workers+=("$test_group_worker")
    done
elif [[ "$suite" == integration ]]; then
    run_fixture_tests
fi

for group in base dependencies native; do
    run_auxiliary_test "incremental_regression_$group" 600 \
        "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_incremental_compilation.dl" -- "$PROJECT_DIR" "$COMPILER" "--regression-$group"
done

run_auxiliary_test "dl_file_discovery" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_dl_files.dl"
run_auxiliary_test "fixture_compile_budget" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_fixture_options.dl"
run_auxiliary_test "fixture_runner" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_fixture_runner.dl"
run_auxiliary_test "process_runner_contracts" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_process_runner_contracts.dl"
run_auxiliary_test "required_focus" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_required_focus.dl" -- "$PROJECT_DIR"
run_auxiliary_test "suite_groups" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_suite_groups.dl" -- "$PROJECT_DIR"
run_auxiliary_test "data_declaration_schedule" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_data_declaration_schedule.dl"
run_auxiliary_test "incremental_required_schedule" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_incremental_required_schedule.dl"
run_auxiliary_test "diagnostic_expectations" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_diagnostic_expectations.dl"
run_auxiliary_test "process_error_mode" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_process_error_mode.dl"
run_auxiliary_test "dependency_installer" 15 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_install.dl" -- "$PROJECT_DIR"
run_auxiliary_test "runtime_feature_macros" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_runtime_feature_macros.dl" -- "$PROJECT_DIR"
run_auxiliary_test "vulkan_test_environment" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_vulkan_test_environment.dl"
run_auxiliary_test "benchmark_staging" 10 python3 -X utf8 -B "$SCRIPT_DIR/test_benchmark_staging.py" "$PROJECT_DIR"
if [[ "$is_windows" == "true" ]]; then
    run_auxiliary_test \
        "windows_dependency_installer" 10 \
        pwsh -NoProfile -File "$SCRIPT_DIR/test_windows_toolchain.ps1"
else
    run_auxiliary_test \
        "macos_dependency_staging" 10 \
        "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_macos_dependency_staging.dl" -- "$PROJECT_DIR"
    run_auxiliary_test "process_posix_write" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_process_posix_write.dl" -- "$PROJECT_DIR"
fi
run_auxiliary_test "embedded_directory" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_embedded_directory.dl" -- "$PROJECT_DIR"
run_auxiliary_test "project_version" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_project_version.dl" -- "$PROJECT_DIR"
run_auxiliary_test "incremental_module_partition" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/native_test.dl" -- "$PROJECT_DIR" dynlex_incremental_module_partition_test 1
run_auxiliary_test "incremental_compilation_integration" 600 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_incremental_compilation.dl" -- "$PROJECT_DIR" "$COMPILER" --integration
run_auxiliary_test "address_provenance" 600 "${RUN_TOOL[@]}" "$SCRIPT_DIR/native_test.dl" -- "$PROJECT_DIR" dynlex_address_provenance_test "${CMAKE_BUILD_PARALLEL_LEVEL:-1}"
run_auxiliary_test "expression_ownership" 600 "${RUN_TOOL[@]}" "$SCRIPT_DIR/native_test.dl" -- "$PROJECT_DIR" dynlex_expression_ownership_test "${CMAKE_BUILD_PARALLEL_LEVEL:-1}"
run_auxiliary_test "path_utils" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/native_test.dl" -- "$PROJECT_DIR" dynlex_path_utils_test "${CMAKE_BUILD_PARALLEL_LEVEL:-1}"
run_auxiliary_test "native_target" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/native_test.dl" -- "$PROJECT_DIR" dynlex_native_target_test "${CMAKE_BUILD_PARALLEL_LEVEL:-1}"
if [[ "$is_windows" != "true" ]]; then
    run_auxiliary_test \
        "vulkan_graphics_runtime" 120 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_graphics_runtime_vulkan.dl" -- "$PROJECT_DIR" "$COMPILER"
fi
run_auxiliary_test "macos_signature_verifier" 10 "${RUN_TOOL[@]}" "$PROJECT_DIR/tests/release/test_macos_signature.dl" -- "$PROJECT_DIR"
run_auxiliary_test "release_executable_architecture" 10 "${RUN_TOOL[@]}" "$PROJECT_DIR/tests/release/test_executable_architecture.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "release_ref" 20 "${RUN_TOOL[@]}" "$PROJECT_DIR/tests/release/test_release_ref.dl" -- "$PROJECT_DIR"
run_auxiliary_test "release_fixture_runner" 10 "${RUN_TOOL[@]}" "$PROJECT_DIR/tests/release/test_installed_fixtures.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "release_script" 45 "${RUN_TOOL[@]}" "$PROJECT_DIR/tests/release/test_release_script.dl" -- "$PROJECT_DIR"
run_auxiliary_test "windows_runtime_dependencies" 10 "${RUN_TOOL[@]}" "$PROJECT_DIR/tests/release/test_windows_runtime_dependencies.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "windows_upgrade_metadata_cmake" 10 cmake -P "$PROJECT_DIR/tests/release/windows_upgrade_metadata.cmake"
run_auxiliary_test "windows_package" 15 "${RUN_TOOL[@]}" "$PROJECT_DIR/tests/release/test_windows_package.dl" -- "$PROJECT_DIR"
run_auxiliary_test "windows_upgrade_metadata" 10 "${RUN_TOOL[@]}" "$PROJECT_DIR/tests/release/test_windows_upgrade_metadata.dl" -- "$PROJECT_DIR"
run_auxiliary_test "release_distribution" 30 node "$PROJECT_DIR/tests/release/distribution.mjs"
run_auxiliary_test "calendar_version" 10 node "$PROJECT_DIR/tests/release/calendar_version.mjs"
run_auxiliary_test "nested_timeout" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_nested_timeout.dl" -- "$PROJECT_DIR"
run_auxiliary_test "timeout_output" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_timeout_output.dl" -- "$PROJECT_DIR"
run_auxiliary_test "completion_visibility" 15 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_completion_visibility.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test \
    "lifecycle_codegen" 15 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_lifecycle_codegen.dl" -- "$COMPILER" \
    "$TESTS_DIR/lifecycle_codegen_allocations/main.dl"
run_auxiliary_test \
    "callable_lifecycle_codegen" 15 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_callable_lifecycle_codegen.dl" -- "$COMPILER" \
    "$TESTS_DIR/callable_managed_argument/main.dl"
run_auxiliary_test \
    "inequality_codegen" 15 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_inequality_codegen.dl" -- "$COMPILER" \
    "$TESTS_DIR/inequality_uses_overloaded_equality/main.dl"
run_auxiliary_test "spirv_main_return" 15 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_spirv_main_return.dl" -- "$COMPILER"
run_auxiliary_test "spirv_call_abi" 60 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_spirv_call_abi.dl" -- "$COMPILER" "$PROJECT_DIR"
run_auxiliary_test "if_chain_shader" 30 node "$PROJECT_DIR/tests/web/if_chain_shader.mjs" "$COMPILER"
run_auxiliary_test "program_results" 10 node "$PROJECT_DIR/tests/web/program_results.mjs"
run_auxiliary_test "web_runtime_heap" 10 node "$PROJECT_DIR/tests/web/runtime_heap.mjs"
run_auxiliary_test "web_runtime_filesystem" 10 node "$PROJECT_DIR/tests/web/runtime_filesystem.mjs"
run_auxiliary_test "web_runtime_host" 10 node "$PROJECT_DIR/tests/web/runtime_host.mjs"
run_auxiliary_test "web_path_library" 30 node "$PROJECT_DIR/tests/web/path_library.mjs" "$COMPILER"
run_auxiliary_test "web_file_search" 30 node "$PROJECT_DIR/tests/web/file_search.mjs" "$COMPILER"
run_auxiliary_test "web_memory_layout" 30 node "$PROJECT_DIR/tests/web/memory_layout.mjs" "$COMPILER"
run_auxiliary_test "web_runtime_math" 30 node "$PROJECT_DIR/tests/web/runtime_math.mjs" "$COMPILER"
run_auxiliary_test "web_host_callbacks" 30 node "$PROJECT_DIR/tests/web/host_callbacks.mjs" "$COMPILER"
run_auxiliary_test "unicode_property_data" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/generate_unicode_properties.dl" -- --check --project "$PROJECT_DIR"
run_auxiliary_test "path_host_runtime" 20 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_path_host_runtime.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test \
    "filesystem_transaction_runtime" 20 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_filesystem_transaction_runtime.dl" -- "$PROJECT_DIR"
run_auxiliary_test "process_windows_lifecycle" 20 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_process_windows_lifecycle.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "command_line_argument_targets" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_command_line_argument_targets.dl" -- "$COMPILER"
run_auxiliary_test "shader_intrinsic_targets" 20 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_shader_intrinsic_targets.dl" -- "$COMPILER" "$PROJECT_DIR"
run_auxiliary_test "shader_vertex_inputs" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_shader_vertex_inputs.dl" -- "$COMPILER" "$PROJECT_DIR"
run_auxiliary_test "shader_interpolants" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_shader_interpolants.dl" -- "$COMPILER" "$PROJECT_DIR"
run_auxiliary_test "shader_uniforms" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_shader_uniforms.dl" -- "$COMPILER" "$PROJECT_DIR"
run_auxiliary_test "shader_resources" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_shader_resources.dl" -- "$COMPILER" "$PROJECT_DIR"
run_auxiliary_test "shader_integer_semantics" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_shader_integer_semantics.dl" -- "$COMPILER" "$PROJECT_DIR"
run_auxiliary_test "shader_derivatives" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_shader_derivatives.dl" -- "$COMPILER" "$PROJECT_DIR"
run_auxiliary_test "command_line_source" 120 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_command_line.dl" -- "$COMPILER"
run_auxiliary_test "debug_info" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_debug_info.dl" -- "$PROJECT_DIR" "$COMPILER"
if [[ "$suite" == required && "$(uname -s)" == Linux ]] && command -v gdb >/dev/null 2>&1; then
    run_auxiliary_test "dap_restart" 20 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_dap_restart.dl" -- "$COMPILER"
fi
run_auxiliary_test "native_platform_targets" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_native_platform_targets.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "incremental_grouping_revision" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_incremental_grouping_revision.dl" -- "$COMPILER"
run_auxiliary_test "nested_operand_grouping" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_nested_operand_grouping.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "string_literal_boundaries" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_string_literal_boundaries.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "codegen_options" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_codegen_options.dl" -- "$COMPILER" "$PROJECT_DIR/tests/native/codegen_options"
run_auxiliary_test "object_output" 20 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_object_output.dl" -- "$COMPILER" "$PROJECT_DIR/tests/native/object_output"
run_auxiliary_test "native_pointer_calls" 20 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_native_pointer_calls.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "native_abi_tools" 10 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_native_abi_tools.dl"
run_auxiliary_test "typed_callbacks" 120 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_typed_callbacks.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "native_atomics" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_native_atomics.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "json_integer64" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_json_integer64.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "json_decimal_oracle" 60 node "$PROJECT_DIR/tests/web/json_numbers.mjs" "$COMPILER"
if [[ "$suite" == integration ]]; then
    run_auxiliary_test "loop_cleanup_targets" 60 node "$PROJECT_DIR/tests/web/compiler_loops.mjs" "$COMPILER" --shipped
    for fixture in sequence_values unicode_stream workspace_edit_text workspace_text_plan unicode_properties text_search vector_math vector_components grouped_arithmetic function_groups; do
        # Three native compilations (30 seconds each), then a cold browser
        # compiler (60 seconds), plus execution and process startup.
        run_auxiliary_test "${fixture}_targets" 180 node "$PROJECT_DIR/tests/web/library_values.mjs" "$COMPILER" "--case=$fixture" --shipped
    done
    run_auxiliary_test "literal_search_targets" 60 node "$PROJECT_DIR/tests/web/text_search.mjs" "$COMPILER" --shipped
    run_auxiliary_test "vector_shaders" 20 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_vector_shaders.dl" -- "$COMPILER" "$PROJECT_DIR"
fi
run_auxiliary_test "wide_integers_wasm" 60 node "$PROJECT_DIR/tests/web/wide_integers.mjs" "$COMPILER"
run_auxiliary_test "wide_integer_values" 60 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_wide_integers.dl" -- "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "float_math_codegen" 20 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_float_math_codegen.dl" -- "$COMPILER"
run_auxiliary_test "unary_arithmetic_types" 20 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_unary_arithmetic_types.dl" -- "$COMPILER"
run_auxiliary_test "mersenne_twister64_native_abi" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_random_native.dl" -- "$PROJECT_DIR" "$COMPILER" mersenne_twister64
run_auxiliary_test "normal_distribution_native_abi" 30 "${RUN_TOOL[@]}" "$SCRIPT_DIR/test_random_native.dl" -- "$PROJECT_DIR" "$COMPILER" normal_distribution

if [[ "$suite" == required ]]; then
    timeout_fixture="$TEST_OUTPUT_DIR/timeout-process-tree$native_suffix"
    run_auxiliary_test "timeout_process_tree_build" 20 "$COMPILER" "$SCRIPT_DIR/test_timeout_process_tree.dl" -o "$timeout_fixture"
    echo "Testing timeout_process_tree..."
    now_ms timeout_test_start_ms
    timeout_test_output=$(run_with_timeout 1 "$timeout_fixture" 2>&1)
    timeout_test_exit=$?
    elapsed_ms_since "$timeout_test_start_ms" timeout_test_elapsed_ms
    if [[ $timeout_test_exit -eq 124 && $timeout_test_elapsed_ms -lt 10000 ]]; then
        append_test_result "PASS" "$GREEN" "timeout_process_tree" "" "$timeout_test_elapsed_ms"
        ((passed++))
    else
        append_test_result \
            "FAIL" "$RED" "timeout_process_tree" \
            "expected timeout exit 124 within 10000 ms, got exit $timeout_test_exit" "$timeout_test_elapsed_ms"
        [[ -n "$timeout_test_output" ]] && append_test_output "  $timeout_test_output"
        ((failed++)) || true
        failures+=("timeout_process_tree")
    fi
fi

if [[ "$suite" == integration ]]; then
    lsp_runner="$TEST_OUTPUT_DIR/test-lsp$native_suffix"
    run_auxiliary_test "lsp_test_build" 120 "$COMPILER" "$SCRIPT_DIR/test_lsp.dl" -o "$lsp_runner"
    if [[ -f "$lsp_runner" ]]; then
        run_auxiliary_test "lsp_integration" 30 "$DYNLEX_TEST_BASH" "$SCRIPT_DIR/test_lsp.sh" "$lsp_runner"
    fi
fi

if [[ "$suite" == required ]]; then
    collect_required_tests || { status=$?; printf '%s' "$test_output"; exit "$status"; }
fi

elapsed_ms_since "$total_start_ms" total_elapsed_ms

# Only show per-test details if there are failures
if [[ $failed -gt 0 ]]; then
    printf '%s' "$test_output"
fi

echo "Results: ${passed} passed, ${failed} failed, ${skipped} skipped (${total_elapsed_ms} ms total)"
if [[ "$suite" == required && $total_elapsed_ms -gt 120000 ]]; then
    printf '%s\n' "${RED}Required tests exceeded the 120-second budget.${NC}"
    exit 1
fi

if [[ ${#failures[@]} -gt 0 ]]; then
    # Separate known vs unexpected failures
    unexpected=()
    known=()
    for f in "${failures[@]}"; do
        if [[ " $KNOWN_FAILURES " == *" $f "* ]]; then
            known+=("$f")
        else
            unexpected+=("$f")
        fi
    done

    if [[ ${#known[@]} -gt 0 ]]; then
        printf '%s\n' "${YELLOW}Known failing tests: ${known[*]}${NC}"
    fi
    if [[ ${#unexpected[@]} -gt 0 ]]; then
        printf '%s\n' "${RED}Unexpected failures: ${unexpected[*]}${NC}"
        exit 1
    fi
fi
