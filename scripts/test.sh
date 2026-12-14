#!/bin/bash
set -uo pipefail
# Fixtures, compiler diagnostics and generated shell source use UTF-8 everywhere.
export PYTHONUTF8=1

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

COMPILER="$PROJECT_DIR/build/dynlex"
if [[ "$is_windows" == "true" ]]; then
    COMPILER+=".exe"
fi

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
    python3 -B "$PROJECT_DIR/scripts/test_process_runner.py" "$seconds" "$arguments_file" "$standard_input_file" "$standard_input_bytes_file" "$working_directory_file" "$environment_file" "$PROJECT_DIR" "$isolate_temporaries" "$stream_output" "$@"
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

if ! (cd "$PROJECT_DIR" && python3 -B "$SCRIPT_DIR/check_no_elf_binaries.py"); then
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

run_fixture_tests() {
    local fixture_shard=${1:-0} fixture_shards=${2:-1}
    local fixture_directory="$TEST_OUTPUT_DIR/fixtures-$fixture_shard"
    python3 -B "$SCRIPT_DIR/fixture_runner.py" \
        "$PROJECT_DIR" "$COMPILER" "$TESTS_DIR" "$fixture_directory" "$suite" \
        "$fixture_shard" "$fixture_shards" "$fixture_directory/results" || return "$?"
    collect_test_results "$fixture_directory/results"
}

source "$SCRIPT_DIR/test_suite_groups.sh"

run_auxiliary_test() {
    local test_name="$1"
    local test_suite=integration
    case "$test_name" in
    elf_binary_guard|dl_file_discovery|fixture_compile_budget|fixture_runner|process_runner_contracts|required_focus|suite_groups|diagnostic_expectations|process_error_mode|dependency_installer|runtime_feature_macros|embedded_directory|project_version|llvm_toolchain|build_arguments|entrypoint_checker|numeric_literals|class_layout|llvm_optimizer|compiler_identity|storage_scope_index|incremental_compilation|incremental_required_schedule|incremental_cache_entries|data_declaration_cache|data_declaration_schedule|cache_codec|import_root_consistency|pattern_precedence|associative_grouping|compiler_stack|nested_timeout|timeout_output|project_package_imports|project_package_manager|benchmark_staging|dap_restart)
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
    run_auxiliary_test "llvm_toolchain" 10 python3 -B "$SCRIPT_DIR/test_llvm_toolchain.py"
    run_auxiliary_test "build_arguments" 10 python3 -B "$SCRIPT_DIR/test_build_arguments.py" "$PROJECT_DIR"
}

if [[ "$suite" == required ]]; then
    start_test_group incremental run_auxiliary_test \
        "incremental_compilation" 30 python3 -B "$SCRIPT_DIR/test_incremental_compilation.py" "$PROJECT_DIR" --required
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
        "data_declaration_cache" 30 python3 -B "$SCRIPT_DIR/test_data_declaration_cache.py" "$COMPILER"
    data_declarations_worker=$test_group_worker
    run_auxiliary_test "elf_binary_guard" 10 python3 -B "$SCRIPT_DIR/test_no_elf_binaries.py"
    wait "$data_declarations_worker" || exit "$?"
fi

# Run fixtures concurrently with the independent auxiliary checks in the short gate.
# Integration checks keep their existing single-group memory budget.
if [[ "$suite" == required ]]; then
    fixture_workers=()
    fixture_partitions=$(python3 -c 'import os; print(min(8, os.cpu_count()))') || exit "$?"
    for ((partition=0; partition<fixture_partitions; partition++)); do
        start_test_group "fixture_$partition" run_fixture_tests "$partition" "$fixture_partitions"
        fixture_workers+=("$test_group_worker")
    done
elif [[ "$suite" == integration ]]; then
    run_fixture_tests
fi

for group in base dependencies native; do
    run_auxiliary_test "incremental_regression_$group" 600 \
        python3 -B "$SCRIPT_DIR/test_incremental_compilation.py" "$PROJECT_DIR" "--regression-$group"
done

run_auxiliary_test "dl_file_discovery" 10 python3 -B "$SCRIPT_DIR/test_dl_files.py"
run_auxiliary_test "fixture_compile_budget" 10 python3 -B "$SCRIPT_DIR/test_fixture_options.py"
run_auxiliary_test "fixture_runner" 10 python3 -B "$SCRIPT_DIR/test_fixture_runner.py"
run_auxiliary_test "process_runner_contracts" 10 python3 -B "$SCRIPT_DIR/test_process_runner_contracts.py"
run_auxiliary_test "required_focus" 10 python3 -B "$SCRIPT_DIR/test_required_focus.py"
run_auxiliary_test "suite_groups" 10 python3 -B "$SCRIPT_DIR/test_suite_groups.py"
run_auxiliary_test "data_declaration_schedule" 10 python3 -B "$SCRIPT_DIR/test_data_declaration_schedule.py"
run_auxiliary_test "incremental_required_schedule" 10 python3 -B "$SCRIPT_DIR/test_incremental_required_schedule.py"
run_auxiliary_test "diagnostic_expectations" 10 python3 -B "$SCRIPT_DIR/test_diagnostic_expectations.py"
run_auxiliary_test "process_error_mode" 10 python3 -B "$SCRIPT_DIR/test_process_error_mode.py"
run_auxiliary_test "dependency_installer" 10 python3 -B "$SCRIPT_DIR/test_install.py"
run_auxiliary_test "runtime_feature_macros" 10 python3 -B "$SCRIPT_DIR/test_runtime_feature_macros.py"
run_auxiliary_test "vulkan_test_environment" 10 python3 -B "$SCRIPT_DIR/test_vulkan_test_environment.py"
run_auxiliary_test "benchmark_staging" 10 python3 -B "$SCRIPT_DIR/test_benchmark_staging.py" "$PROJECT_DIR"
if [[ "$is_windows" == "true" ]]; then
    run_auxiliary_test \
        "windows_dependency_installer" 10 \
        pwsh -NoProfile -File "$SCRIPT_DIR/test_windows_toolchain.ps1"
else
    run_auxiliary_test \
        "macos_dependency_staging" 10 \
        python3 -B "$SCRIPT_DIR/test_macos_dependency_staging.py"
    run_auxiliary_test "process_posix_write" 10 python3 -B "$SCRIPT_DIR/test_process_posix_write.py"
fi
run_auxiliary_test "embedded_directory" 10 python3 -B "$SCRIPT_DIR/test_embedded_directory.py"
run_auxiliary_test "project_version" 10 python3 -B "$SCRIPT_DIR/test_project_version.py"
run_auxiliary_test "entrypoint_checker" 60 python3 -B "$SCRIPT_DIR/test_entrypoint_checker.py" "$COMPILER"
run_auxiliary_test "numeric_literals" 30 python3 -B "$SCRIPT_DIR/test_numeric_literals.py" "$PROJECT_DIR"
run_auxiliary_test "class_layout" 30 python3 -B "$SCRIPT_DIR/test_class_layout.py" "$PROJECT_DIR"
run_auxiliary_test "llvm_optimizer" 10 python3 -B "$SCRIPT_DIR/test_llvm_optimizer.py" "$PROJECT_DIR"
run_auxiliary_test "compiler_identity" 10 python3 -B "$SCRIPT_DIR/test_compiler_identity.py" "$PROJECT_DIR"
run_auxiliary_test "storage_scope_index" 10 python3 -B "$SCRIPT_DIR/test_storage_scope_index.py" "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "incremental_module_partition" 30 python3 -B "$SCRIPT_DIR/test_incremental_module_partition.py" "$PROJECT_DIR"
run_auxiliary_test "incremental_cache_entries" 600 python3 -B "$SCRIPT_DIR/test_incremental_cache_entries.py" "$PROJECT_DIR"
run_auxiliary_test "cache_codec" 10 python3 -B "$SCRIPT_DIR/test_cache_codec.py" "$PROJECT_DIR"
run_auxiliary_test "incremental_compilation_integration" 600 python3 -B "$SCRIPT_DIR/test_incremental_compilation.py" "$PROJECT_DIR" --integration
run_auxiliary_test "address_provenance" 600 python3 -B "$SCRIPT_DIR/test_address_provenance.py" "$PROJECT_DIR"
run_auxiliary_test "expression_ownership" 600 python3 -B "$SCRIPT_DIR/test_expression_ownership.py" "$PROJECT_DIR"
run_auxiliary_test "path_utils" 30 python3 -B "$SCRIPT_DIR/test_path_utils.py" "$PROJECT_DIR"
run_auxiliary_test "native_target" 30 python3 -B "$SCRIPT_DIR/test_native_target.py" "$PROJECT_DIR"
if [[ "$is_windows" != "true" ]]; then
    run_auxiliary_test \
        "vulkan_graphics_runtime" 120 python3 -B "$SCRIPT_DIR/test_graphics_runtime_vulkan.py" "$PROJECT_DIR" "$COMPILER"
fi
run_auxiliary_test "macos_signature_verifier" 10 python3 -B "$SCRIPT_DIR/test_verify_macos_signature.py"
run_auxiliary_test "release_executable_architecture" 10 python3 -B "$PROJECT_DIR/tests/release/test_executable_architecture.py"
run_auxiliary_test "release_ref" 10 python3 -B "$PROJECT_DIR/tests/release/test_release_ref.py"
run_auxiliary_test "release_fixture_runner" 10 python3 -B "$PROJECT_DIR/tests/release/test_installed_fixtures.py"
run_auxiliary_test "release_script" 45 python3 -B "$PROJECT_DIR/tests/release/test_release_script.py"
run_auxiliary_test "windows_runtime_dependencies" 10 python3 -B "$PROJECT_DIR/tests/release/test_windows_runtime_dependencies.py"
run_auxiliary_test "windows_upgrade_metadata_cmake" 10 cmake -P "$PROJECT_DIR/tests/release/windows_upgrade_metadata.cmake"
run_auxiliary_test "windows_package" 15 python3 -B "$PROJECT_DIR/tests/release/test_windows_package.py"
run_auxiliary_test "windows_upgrade_metadata" 10 python3 -B "$PROJECT_DIR/tests/release/test_windows_upgrade_metadata.py"
run_auxiliary_test "release_distribution" 30 node "$PROJECT_DIR/tests/release/distribution.mjs"
run_auxiliary_test "calendar_version" 10 node "$PROJECT_DIR/tests/release/calendar_version.mjs"
run_auxiliary_test "import_root_consistency" 60 python3 -B "$SCRIPT_DIR/test_import_roots.py" "$COMPILER"
run_auxiliary_test "project_package_imports" 30 python3 -B "$SCRIPT_DIR/test_package_imports.py" "$COMPILER"
run_auxiliary_test "project_package_manager" 30 node --test "$PROJECT_DIR"/packages/tests/*.test.mjs
run_auxiliary_test "pattern_precedence" 60 python3 -B "$SCRIPT_DIR/test_pattern_precedence.py" "$COMPILER"
run_auxiliary_test "associative_grouping" 30 python3 -B "$SCRIPT_DIR/test_associative_grouping.py" "$COMPILER"
run_auxiliary_test "compiler_stack" 45 python3 -B "$SCRIPT_DIR/test_compiler_stack.py" "$COMPILER"
run_auxiliary_test "nested_timeout" 10 python3 -B "$SCRIPT_DIR/test_nested_timeout.py"
run_auxiliary_test "timeout_output" 10 python3 -B "$SCRIPT_DIR/test_timeout_output.py"
run_auxiliary_test "completion_visibility" 15 python3 -B "$SCRIPT_DIR/test_completion_visibility.py" "$COMPILER"
run_auxiliary_test \
    "lifecycle_codegen" 15 python3 -B "$SCRIPT_DIR/test_lifecycle_codegen.py" "$COMPILER" \
    "$TESTS_DIR/lifecycle_codegen_allocations/main.dl"
run_auxiliary_test \
    "callable_lifecycle_codegen" 15 python3 -B "$SCRIPT_DIR/test_callable_lifecycle_codegen.py" "$COMPILER" \
    "$TESTS_DIR/callable_managed_argument/main.dl"
run_auxiliary_test \
    "inequality_codegen" 15 python3 -B "$SCRIPT_DIR/test_inequality_codegen.py" "$COMPILER" \
    "$TESTS_DIR/inequality_uses_overloaded_equality/main.dl"
run_auxiliary_test "spirv_main_return" 15 python3 -B "$SCRIPT_DIR/test_spirv_main_return.py" "$COMPILER"
run_auxiliary_test "spirv_call_abi" 60 python3 -B "$SCRIPT_DIR/test_spirv_call_abi.py" "$COMPILER"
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
run_auxiliary_test "unicode_property_data" 10 python3 -B "$SCRIPT_DIR/generate_unicode_properties.py" --check
run_auxiliary_test "path_host_runtime" 20 python3 -B "$SCRIPT_DIR/test_path_host_runtime.py"
run_auxiliary_test \
    "filesystem_transaction_runtime" 20 python3 -B "$SCRIPT_DIR/test_filesystem_transaction_runtime.py"
run_auxiliary_test "process_windows_quoting" 10 python3 -B "$SCRIPT_DIR/test_process_windows_quoting.py"
run_auxiliary_test "process_windows_lifecycle" 20 python3 -B "$SCRIPT_DIR/test_process_windows_lifecycle.py" "$COMPILER"
run_auxiliary_test "command_line_argument_targets" 10 python3 -B "$SCRIPT_DIR/test_command_line_argument_targets.py" "$COMPILER"
run_auxiliary_test "shader_intrinsic_targets" 20 python3 -B "$SCRIPT_DIR/test_shader_intrinsic_targets.py" "$COMPILER"
run_auxiliary_test "shader_vertex_inputs" 30 python3 -B "$SCRIPT_DIR/test_shader_vertex_inputs.py" "$COMPILER"
run_auxiliary_test "shader_interpolants" 30 python3 -B "$SCRIPT_DIR/test_shader_interpolants.py" "$COMPILER"
run_auxiliary_test "shader_uniforms" 30 python3 -B "$SCRIPT_DIR/test_shader_uniforms.py" "$COMPILER"
run_auxiliary_test "shader_resources" 30 python3 -B "$SCRIPT_DIR/test_shader_resources.py" "$COMPILER"
run_auxiliary_test "shader_integer_semantics" 30 python3 -B "$SCRIPT_DIR/test_shader_integer_semantics.py" "$COMPILER"
run_auxiliary_test "shader_derivatives" 30 python3 -B "$SCRIPT_DIR/test_shader_derivatives.py" "$COMPILER"
run_auxiliary_test "command_line_source" 120 python3 -B "$SCRIPT_DIR/test_command_line.py" "$COMPILER"
run_auxiliary_test "debug_info" 10 python3 -B "$SCRIPT_DIR/test_debug_info.py" "$COMPILER"
if [[ "$suite" == required && "$(uname -s)" == Linux ]] && command -v gdb >/dev/null 2>&1; then
    run_auxiliary_test "dap_restart" 20 python3 -B "$SCRIPT_DIR/test_dap_restart.py" "$COMPILER"
fi
run_auxiliary_test "native_platform_targets" 30 python3 -B "$SCRIPT_DIR/test_native_platform_targets.py" "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "nested_operand_grouping" 30 python3 -B "$SCRIPT_DIR/test_nested_operand_grouping.py" "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "string_literal_boundaries" 10 python3 -B "$SCRIPT_DIR/test_string_literal_boundaries.py" "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "codegen_options" 30 python3 -B "$SCRIPT_DIR/test_codegen_options.py" "$COMPILER"
run_auxiliary_test "object_output" 20 python3 -B "$SCRIPT_DIR/test_object_output.py" "$COMPILER"
run_auxiliary_test "native_pointer_calls" 20 python3 -B "$SCRIPT_DIR/test_native_pointer_calls.py" "$COMPILER"
run_auxiliary_test "native_abi_tools" 10 python3 -B "$SCRIPT_DIR/test_native_abi_tools.py"
run_auxiliary_test "typed_callbacks" 120 python3 -B "$SCRIPT_DIR/test_typed_callbacks.py" "$PROJECT_DIR" "$COMPILER"
run_auxiliary_test "native_atomics" 30 python3 -B "$SCRIPT_DIR/test_native_atomics.py" "$COMPILER"
run_auxiliary_test "json_integer64" 30 python3 -B "$SCRIPT_DIR/test_json_integer64.py" "$COMPILER"
run_auxiliary_test "json_decimal_oracle" 60 node "$PROJECT_DIR/tests/web/json_numbers.mjs" "$COMPILER"
if [[ "$suite" == integration ]]; then
    run_auxiliary_test "loop_cleanup_targets" 60 node "$PROJECT_DIR/tests/web/compiler_loops.mjs" "$COMPILER" --shipped
    for fixture in sequence_values unicode_stream workspace_edit_text workspace_text_plan unicode_properties text_search vector_math vector_components; do
        # Three native compilations (30 seconds each), then a cold browser
        # compiler (60 seconds), plus execution and process startup.
        run_auxiliary_test "${fixture}_targets" 180 node "$PROJECT_DIR/tests/web/library_values.mjs" "$COMPILER" "--case=$fixture" --shipped
    done
    run_auxiliary_test "literal_search_targets" 60 node "$PROJECT_DIR/tests/web/text_search.mjs" "$COMPILER" --shipped
    run_auxiliary_test "vector_shaders" 20 python3 -B "$SCRIPT_DIR/test_vector_shaders.py" "$COMPILER"
fi
run_auxiliary_test "wide_integers_wasm" 60 node "$PROJECT_DIR/tests/web/wide_integers.mjs" "$COMPILER"
run_auxiliary_test "wide_integer_values" 60 python3 -B "$SCRIPT_DIR/test_wide_integers.py" "$COMPILER"
run_auxiliary_test "float_math_codegen" 20 python3 -B "$SCRIPT_DIR/test_float_math_codegen.py" "$COMPILER"
run_auxiliary_test "unary_arithmetic_types" 20 python3 -B "$SCRIPT_DIR/test_unary_arithmetic_types.py" "$COMPILER"
run_auxiliary_test "mersenne_twister64_native_abi" 30 python3 -B "$SCRIPT_DIR/test_mersenne_twister64.py" "$COMPILER"
run_auxiliary_test "normal_distribution_native_abi" 30 python3 -B "$SCRIPT_DIR/test_normal_distribution.py" "$COMPILER"

if [[ "$suite" == required ]]; then
    echo "Testing timeout_process_tree..."
    now_ms timeout_test_start_ms
    timeout_test_output=$(run_with_timeout 1 python3 -B "$SCRIPT_DIR/test_timeout_process_tree.py" 2>&1)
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
    echo "Testing lsp_integration..."
    now_ms lsp_test_start_ms
    lsp_shell="$BASH"
    if [[ "$is_windows" == "true" ]] && command -v cygpath >/dev/null 2>&1; then
        lsp_shell=$(cygpath -w "$lsp_shell")
    fi
    lsp_test_output=$(run_with_timeout 30 "$lsp_shell" "$SCRIPT_DIR/test_lsp.sh" 2>&1)
    lsp_test_exit=$?
    elapsed_ms_since "$lsp_test_start_ms" lsp_test_elapsed_ms
    if [[ $lsp_test_exit -eq 0 ]]; then
        append_test_result "PASS" "$GREEN" "lsp_integration" "" "$lsp_test_elapsed_ms"
        ((passed++))
    else
        append_test_result "FAIL" "$RED" "lsp_integration" "exit $lsp_test_exit" "$lsp_test_elapsed_ms"
        [[ -n "$lsp_test_output" ]] && append_test_output "  $lsp_test_output"
        ((failed++)) || true
        failures+=("lsp_integration")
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
