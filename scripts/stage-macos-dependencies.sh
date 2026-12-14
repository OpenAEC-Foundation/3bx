#!/bin/bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "Usage: $0 <installation-root>" >&2
    exit 2
fi

installation_root="$1"
case "$installation_root" in
/*) ;;
*)
    echo "Error: installation root must be absolute." >&2
    exit 1
    ;;
esac

for command in brew otool install_name_tool shasum; do
    if ! command -v "$command" >/dev/null 2>&1; then
        echo "Error: required macOS dependency staging command is missing: $command" >&2
        exit 1
    fi
done

destination="$installation_root/usr/local/lib/dynlex/dependencies"
if [[ -e "$destination" ]]; then
    echo "Error: macOS dependency destination already exists: $destination" >&2
    exit 1
fi
mkdir -p "$destination/licenses"

bookkeeping="$(mktemp -d "${TMPDIR:-/tmp}/dynlex-macos-stage.XXXXXX")"
trap 'rm -rf "$bookkeeping"' EXIT
mapping_file="$bookkeeping/libraries.tsv"
changes_file="$bookkeeping/dependency-changes.tsv"
licensed_formulae="$bookkeeping/licensed-formulae.txt"
manifest_entries="$bookkeeping/dependency-manifest.txt"
: > "$mapping_file"
: > "$licensed_formulae"
: > "$manifest_entries"

validate_field() {
    local value="$1"
    local description="$2"
    case "$value" in
    *$'\t'*|*$'\n'*)
        echo "Error: $description contains a tab or newline: $value" >&2
        exit 1
        ;;
    esac
}

add_root() {
    local source_path="$1"
    local destination_name="$2"

    validate_field "$source_path" "macOS dependency path"
    validate_field "$destination_name" "macOS dependency destination name"
    printf '%s\t%s\n' "$source_path" "$destination_name" >> "$mapping_file"
}

glfw_source="$(brew --prefix glfw)/lib/libglfw.3.dylib"
freetype_source="$(brew --prefix freetype)/lib/libfreetype.6.dylib"
vulkan_source="$(brew --prefix vulkan-loader)/lib/libvulkan.1.dylib"
moltenvk_prefix="$(brew --prefix molten-vk)"
moltenvk_source="$moltenvk_prefix/lib/libMoltenVK.dylib"
moltenvk_manifest_source="$moltenvk_prefix/etc/vulkan/icd.d/MoltenVK_icd.json"
for source_path in "$glfw_source" "$freetype_source" "$vulkan_source" "$moltenvk_source" "$moltenvk_manifest_source"; do
    if [[ ! -f "$source_path" ]]; then
        echo "Error: required Homebrew artifact is missing: $source_path" >&2
        exit 1
    fi
done
add_root "$glfw_source" "libglfw.dylib"
add_root "$freetype_source" "libfreetype.dylib"
add_root "$vulkan_source" "libvulkan.dylib"
add_root "$moltenvk_source" "libMoltenVK.dylib"

script_directory="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
"$script_directory/../build/dynlex" -O0 run "$script_directory/macos_dependency_closure.dl" -- "$mapping_file" "$changes_file"

while IFS=$'\t' read -r source_path destination_name; do
    cp "$source_path" "$destination/$destination_name"
    chmod u+w "$destination/$destination_name"
done < "$mapping_file"

while IFS=$'\t' read -r source_path destination_name; do
    destination_path="$destination/$destination_name"
    install_name_tool -id "@rpath/$destination_name" "$destination_path"
done < "$mapping_file"
while IFS=$'\t' read -r destination_name dependency replacement_name; do
    install_name_tool -change "$dependency" "@loader_path/$replacement_name" \
        "$destination/$destination_name"
done < "$changes_file"

record_artifact_metadata() {
    local source_path="$1"
    local destination_name="$2"
    local source_directory
    local resolved_source
    local formula_root
    local formula_name
    local formula_version
    local formula_files="$bookkeeping/formula-files.txt"
    local formula_file
    local formula_sha256
    local source_relative
    local license_paths="$bookkeeping/license-paths.txt"
    local license_path
    local license_destination

    source_directory="$(cd -P "$(dirname "$source_path")" && pwd)"
    resolved_source="$source_directory/$(basename "$source_path")"
    formula_root="$source_directory"
    while [[ "$formula_root" != "/" && ! -d "$formula_root/.brew" ]]; do
        formula_root="$(dirname "$formula_root")"
    done
    if [[ ! -d "$formula_root/.brew" ]]; then
        echo "Error: Homebrew artifact has no owning formula root: $resolved_source" >&2
        exit 1
    fi
    formula_name="$(basename "$(dirname "$formula_root")")"
    formula_version="$(basename "$formula_root")"

    validate_field "$formula_name" "Homebrew formula name"
    validate_field "$formula_version" "Homebrew formula version"
    case "$resolved_source" in
    "$formula_root"/*) source_relative="${resolved_source#"$formula_root/"}" ;;
    *)
        echo "Error: Homebrew library is outside its formula root: $resolved_source" >&2
        exit 1
        ;;
    esac

    find "$formula_root/.brew" -maxdepth 1 -type f -name '*.rb' -print \
        | LC_ALL=C sort > "$formula_files"
    if [[ "$(wc -l < "$formula_files" | tr -d '[:space:]')" != "1" ]]; then
        echo "Error: Homebrew formula $formula_name does not contain exactly one formula definition." >&2
        exit 1
    fi
    formula_file="$(sed -n '1p' "$formula_files")"
    formula_sha256="$(shasum -a 256 "$formula_file" | awk '{print $1}')"
    printf '%s\t%s\t%s\t%s\t%s\n' \
        "$destination_name" \
        "$formula_name" \
        "$formula_version" \
        "$source_relative" \
        "$formula_sha256" >> "$manifest_entries"

    if grep -Fqx "$formula_name" "$licensed_formulae"; then
        return
    fi
    find "$formula_root" -maxdepth 3 -type f \
        \( -iname 'license*' -o -iname 'copying*' \) -print \
        | LC_ALL=C sort > "$license_paths"
    if [[ ! -s "$license_paths" ]]; then
        echo "Error: Homebrew formula $formula_name contains no distributable license file." >&2
        exit 1
    fi
    while IFS= read -r license_path; do
        license_destination="$destination/licenses/$formula_name-$(basename "$license_path")"
        if [[ -e "$license_destination" ]]; then
            echo "Error: duplicate Homebrew license destination: $license_destination" >&2
            exit 1
        fi
        cp "$license_path" "$license_destination"
    done < "$license_paths"
    printf '%s\n' "$formula_name" >> "$licensed_formulae"
}

while IFS=$'\t' read -r source_path destination_name; do
    record_artifact_metadata "$source_path" "$destination_name"
done < "$mapping_file"

if [[ "$(grep -Ec '\"library_path\"[[:space:]]*:[[:space:]]*\"[^\"]+\"' "$moltenvk_manifest_source")" != "1" ]]; then
    echo "Error: MoltenVK ICD manifest must contain exactly one library_path field." >&2
    exit 1
fi
sed -E \
    's#("library_path"[[:space:]]*:[[:space:]]*)"[^"]+"#\1"./libMoltenVK.dylib"#' \
    "$moltenvk_manifest_source" > "$destination/MoltenVK_icd.json"
if ! grep -Eq '\"library_path\"[[:space:]]*:[[:space:]]*\"\./libMoltenVK\.dylib\"' \
    "$destination/MoltenVK_icd.json"; then
    echo "Error: failed to make the staged MoltenVK ICD manifest relocatable." >&2
    exit 1
fi
record_artifact_metadata "$moltenvk_manifest_source" "MoltenVK_icd.json"

{
    printf 'schema 2\n'
    printf 'fields artifact formula version source formula_sha256\n'
    LC_ALL=C sort -u "$manifest_entries"
} > "$destination/dependency-manifest.txt"

library_count="$(wc -l < "$mapping_file" | tr -d '[:space:]')"
printf 'Staged %s macOS runtime libraries in %s\n' "$library_count" "$destination"
