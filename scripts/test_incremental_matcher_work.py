"""Fingerprint each matcher request once and visit increasing literal paths."""

import json

from cache_payloads import read_payload
from pathlib import Path


def matcher_records(segment, kinds=None):
    """Inspect selected matcher records without reconstructing compiler objects."""
    packed = segment.read_bytes().split(b"\n", 2)[2]
    header = b"DynLex matcher results v8\n"
    assert packed.startswith(header)
    position = len(header)
    result = {}
    while position < len(packed):
        key = packed[position:position + 64]
        position += 64
        length = shift = 0
        while True:
            byte = packed[position]
            position += 1
            length |= (byte & 127) << shift
            shift += 7
            if not byte & 128:
                break
        value = packed[position:position + length]
        position += length
        assert value
        if kinds is None or value[0] in kinds:
            result[key] = value
    assert position == len(packed)
    return result


def matcher_record_keys(segment, kinds=None):
    return set(matcher_records(segment, kinds))


def matcher_result_keys(segment):
    return matcher_record_keys(segment, {0, 1})


def check_matcher_fingerprint_work(root, build):
    for name, spelling, limit in (("single", "announce", 1), ("sorted", "zulu alpha middle", 10)):
        main = root / f"matcher_fingerprint_{name}.dl"
        declaration = f'to {spelling}: @intrinsic("discard", 0)\n'
        main.write_text(declaration + spelling)
        cold = build(entry=main)
        manifest_path = Path(cold[0]['cache_entry'])
        manifest = json.loads(manifest_path.read_bytes().split(b'\n', 2)[2])
        snapshot = manifest_path.parent / f"matcher-{manifest['matcher_key']}.entry"
        payload = snapshot.read_bytes().split(b'\n', 2)[2]
        descriptors = json.loads(payload)
        assert cold[0]['matcher_snapshot_bytes'] == len(payload) + sum(
            len((snapshot.parent / f"matcher-segment-{entry['payload']}.entry")
                .read_bytes().split(b"\n", 2)[2]) for entry in descriptors.values())
        repeated = build(entry=main)
        assert repeated[0]['frontend_reused']
        assert repeated[0]['matcher_snapshot_bytes'] == 0
        assert cold[0]["matcher_key_computations"] == 1, "recording a matcher result recomputed its input fingerprint"
        assert 0 < cold[0]["matcher_signature_lookups"] <= limit, "signature traversal revisited earlier literals"
        assert cold[1:] == build(False, entry=main)[1:]
        main.write_text(declaration + 'to elsewhere: @intrinsic("discard", 1)\n' + spelling)
        edited = build(entry=main)
        assert edited[0]["matcher_cache_hits"] >= 1, "unrelated definition changed the reference's candidate fingerprint"
        assert edited[1:] == build(False, entry=main)[1:]
    check_matcher_segment_reuse(root, build)
    check_settled_matcher_products(root, build)
    check_mixed_body_resolution_reuse(root, build)
    check_classification_segment_eviction(root, build)
    check_precedence_rematch_work(root, build)
    check_body_matching_on_demand(root, build)
    check_body_check_modes(root, build)
    check_execution_matching_on_demand(root, build)


def check_settled_matcher_products(root, build):
    def failed_lookups(stats, failed=False):
        manifest_path = Path(stats["cache_entry"])
        if failed:
            manifest_path = manifest_path.with_name(manifest_path.name.replace("program-", "errors-", 1))
        manifest = json.loads(manifest_path.read_bytes().split(b"\n", 2)[2])
        index = manifest_path.parent / f"matcher-{manifest['matcher_key']}.entry"
        failures = []
        for entry in json.loads(index.read_bytes().split(b"\n", 2)[2]).values():
            segment = index.with_name(f"matcher-segment-{entry['payload']}.entry")
            failures.extend(matcher_records(segment, {0}).values())
        return failures

    main = root / "settled_matcher_products.dl"
    source = '''to get [scaled] input:
    @intrinsic("return", @intrinsic("add", input, 1))
to get [doubled] input:
    @intrinsic("return", scaled input)
@intrinsic("discard", "before")
@intrinsic("return", @intrinsic("subtract", doubled 5, 6))
'''
    main.write_text(source)
    cold = build(entry=main)
    assert not failed_lookups(cold[0]), "signature discovery persisted a provisional missing lookup"

    main.write_text(source.replace('"before"', '"after"'))
    edited = build(entry=main)
    assert edited[0]["classification_units_reused"] >= 2
    assert edited[0]["body_resolution_match_computations"] == 0
    assert edited[1:] == build(False, entry=main)[1:]

    main = root / "settled_missing_lookup.dl"
    missing = 'unresolved 1\n@intrinsic("discard", "before")\n'
    main.write_text(missing)
    failed = build(entry=main, success=False)
    assert failed_lookups(failed[0], failed=True) == [b"\0"], "settled miss persisted search observations"
    edited = missing.replace('"before"', '"after"')
    main.write_text(edited)
    reused = build(entry=main, success=False)
    assert reused[0]["matcher_cache_hits"] == 1, "unrelated edit discarded a settled miss"
    assert reused[1:] == build(False, entry=main, success=False)[1:]
    main.write_text(edited + 'to unresolved {value}: @intrinsic("discard", value)\n')
    assert build(entry=main)[1:] == build(False, entry=main)[1:]

    main = root / "settled_missing_compact_lookup.dl"
    expression = '@intrinsic("return", @intrinsic("subtract", area of 3x2 grid, 6))\n'
    main.write_text(expression)
    failed = build(entry=main, success=False)
    assert "This pattern couldn't be resolved" in failed[1]
    main.write_text(expression + 'area of {rows}[x]{columns} grid means: @intrinsic("multiply", rows, columns)\n')
    assert build(entry=main)[1:] == build(False, entry=main)[1:]


def check_mixed_body_resolution_reuse(root, build):
    main = root / "mixed_body_resolution_reuse.dl"
    source = '''to get [normalized] {value}:
    @intrinsic("return", value)
to [mixed] input:
    @intrinsic("discard", normalized input)
    delayed action
@intrinsic("discard", "before")
'''
    main.write_text(source)
    cold = build(entry=main)
    assert cold[0]["body_resolution_match_computations"] > 0

    edited = source.replace('"before"', '"after"')
    main.write_text(edited)
    warm = build(entry=main)
    assert warm[0]["body_resolution_match_computations"] == 0, "unchanged early body matches were recomputed"
    assert warm[1:] == build(False, entry=main)[1:]

    main.write_text(edited + 'mixed 5\n')
    demanded = build(entry=main, success=False)
    assert f"{main.name}:5:5-19:" in demanded[1]
    assert demanded[1:] == build(False, entry=main, success=False)[1:]

    repaired = edited + 'to delayed action: @intrinsic("discard", 0)\nmixed 5\n'
    main.write_text(repaired)
    assert build(entry=main)[1:] == build(False, entry=main)[1:]
    main.write_text(repaired + 'to get [normalized] [input]:\n    @intrinsic("return", 0)\n')
    changed = build(entry=main, success=False)
    assert "'input' isn't a parameter" in changed[1]
    assert changed[1:] == build(False, entry=main, success=False)[1:]


def check_precedence_rematch_work(root, build):
    main = root / "precedence_rematch_work.dl"
    declarations = '''integer means: @intrinsic("type", "int")
function {integer:left} plus {integer:right}:
    replacement: @intrinsic("add", left, right)
function {integer:left} times {integer:right}:
    before: $ plus $
    replacement: @intrinsic("multiply", left, right)
'''
    main.write_text(declarations + '@intrinsic("return", @intrinsic("subtract", 3 times 4, 12))\n')
    cold = build(entry=main)
    assert cold[0]['precedence_rematches'] == 0, "an operator with atomic operands repeated its syntax search"
    assert cold[1:] == build(False, entry=main)[1:]
    main.write_text(declarations + 'to elsewhere: @intrinsic("discard", 1)\n'
                    '@intrinsic("return", @intrinsic("subtract", 3 times 4, 12))\n')
    replayed = build(entry=main)
    assert replayed[0]["matcher_cache_hits"] > 0
    assert replayed[0]["precedence_rematches"] == 0, "replayed atomic operands repeated their syntax search"
    assert replayed[1:] == build(False, entry=main)[1:]

    main.write_text(declarations + '@intrinsic("return", @intrinsic("subtract", 2 plus 3 times 4, 14))\n')
    ordinary = build(entry=main)
    assert ordinary[1:] == build(False, entry=main)[1:]

    reversed_precedence = declarations.replace('    before: $ plus $\n', '    after: $ plus $\n')
    main.write_text(reversed_precedence + '@intrinsic("return", @intrinsic("subtract", 2 plus 3 times 4, 20))\n')
    edited = build(entry=main)
    assert ordinary[0]['precedence_rematches'] + edited[0]['precedence_rematches'] > 0, \
        "no syntax rematch repaired the operand rejected by precedence"
    assert edited[1:] == build(False, entry=main)[1:]


def check_body_matching_on_demand(root, build):
    main = root / "body_matching_on_demand.dl"
    declarations = """function set variable to value:
    replacement: @intrinsic("store", variable, value)
to get [scaled] input:
    set factor to 2
    @intrinsic("return", @intrinsic("multiply", input, factor))
to [unused operation]:
    this expression has no matching pattern
"""
    run_scaled = '@intrinsic("return", @intrinsic("subtract", scaled 6, 12))\n'
    main.write_text(declarations + run_scaled)
    cold = build(entry=main)
    assert cold[0]["body_references_deferred_to_inference"] > 0
    assert 0 < cold[0]["body_references_matched_on_demand"] < cold[0]["body_references_deferred_to_inference"]
    assert cold[1:] == build(False, entry=main)[1:]
    assert cold[1:] == build(entry=main)[1:]

    main.write_text(declarations + "unused operation\n" + run_scaled)
    demanded = build(entry=main, success=False)
    assert "This pattern couldn't be resolved" in demanded[1]
    assert demanded[1:] == build(False, entry=main, success=False)[1:]

    main.write_text(declarations.replace("this expression has no matching pattern", '@intrinsic("discard", 0)')
                    + "unused operation\n" + run_scaled)
    repaired = build(entry=main)
    assert repaired[1:] == build(False, entry=main)[1:]

    signature = root / "body_matching_implicit_parameter.dl"
    signature.write_text("to [unused signature] input:\n    there is no pattern consuming input\n")
    implicit = build(entry=signature, success=False)
    assert "This pattern couldn't be resolved" in implicit[1]
    assert implicit[1:] == build(False, entry=signature, success=False)[1:]

    signature.write_text(signature.read_text().replace("] input:", "] {input}:"))
    explicit = build(entry=signature)
    assert explicit[0]["body_references_deferred_to_inference"] == 1
    assert explicit[0]["body_references_matched_on_demand"] == 0
    assert explicit[1:] == build(False, entry=signature)[1:]


def check_body_check_modes(root, build):
    project = root / "body_check_modes"
    library = project / ".dynlex/packages/sample"
    library.mkdir(parents=True)
    metadata = {"schema": 1, "dependencies": {"sample": {"path": "../sample"}}}
    (project / "dynlex.json").write_text(json.dumps(metadata))
    (project / "dynlex.lock").write_text(json.dumps({
        "schema": 1,
        "requests": metadata["dependencies"],
        "dependencies": {"sample": "sample"},
        "packages": {"sample": {
            "root": ".dynlex/packages/sample",
            "exports": {"index.dl": "index.dl"},
            "dependencies": {},
        }},
    }))
    (library / "index.dl").write_text("import ./helper.dl\n")
    helper = library / "helper.dl"
    local = project / "local.dl"
    main = project / "main.dl"
    imports = "import sample\nimport ./local.dl\n"
    main.write_text(imports)
    library_good = 'to [unused library helper] {item}: @intrinsic("discard", item)\n'
    library_bad = "to [unused library helper] {item}: missing library operation on item\n"
    local_bad = "to [unused local helper] {item}: missing local operation on item\n"
    helper.write_text(library_bad)
    local.write_text(local_bad)

    def verify(mode, *expected, cache_root=root / "cache"):
        options = {"entry": main, "flags": [f"--check={mode}"], "success": not expected}
        result = build(cache_root=cache_root, **options)
        assert result[1:] == build(cache_root=cache_root, **options)[1:], "warm build changed diagnostics"
        assert result[1:] == build(False, **options)[1:], "cache changed diagnostics"
        errors = [line for line in result[1].splitlines() if ": Error:" in line]
        for filename in (local.name, helper.name):
            assert any(f"{filename}:" in line for line in errors) == (filename in expected), result[1]

    verify("needed")
    verify("project", local.name)
    verify("all", local.name, helper.name)
    verify("needed")  # An exhaustive check must not change the result of a fast build.

    local.write_text(local_bad.replace("missing local operation on item", '@intrinsic("discard", item)'))
    verify("project")
    verify("all", helper.name)
    main.write_text(imports + "unused library helper 1\n")
    verify("needed", helper.name)
    verify("project", helper.name)

    helper.write_text(library_good)
    verify("needed")
    helper.write_text(library_bad)
    main.write_text(imports)
    verify("needed")  # Simultaneously introduce a body error and remove its final call.
    verify("needed", cache_root=root / "fresh-body-check-cache")
    verify("project")
    verify("all", helper.name)
    helper.write_text(library_bad.replace("{item}", "item"))
    verify("needed", helper.name)
    verify("project", helper.name)


def check_execution_matching_on_demand(root, build):
    main = root / "execution_matching_on_demand.dl"
    header = 'flex section whenever condition:\n    replacement: @intrinsic("if", condition)\n'
    dead = '@intrinsic("equal", 1, 0)'
    live = '@intrinsic("equal", 1, 1)'
    bad = "there is no matching pattern here"

    def verify(text, mode="needed", success=True):
        main.write_text(header + text)
        args = {"entry": main, "flags": [f"--check={mode}"], "success": success}
        changed = build(**args)
        assert changed[1:] == build(False, **args)[1:]
        assert changed[1:] == build(**args)[1:]
        if not success:
            assert "This pattern couldn't be resolved" in changed[1]
        return changed

    for source in (f"whenever CONDITION:\n    {bad}\n",
                   f"to run:\n    whenever CONDITION:\n        {bad}\nrun\n",
                   f"to run:\n    whenever {live}:\n        whenever CONDITION:\n            {bad}\nrun\n"):
        verify(source.replace("CONDITION", dead))
        verify(source.replace("CONDITION", dead), "project", success=False)
        verify(source.replace("CONDITION", dead), "all", success=False)
        verify(source.replace("CONDITION", live), success=False)
        verify(source.replace("CONDITION", '@intrinsic("equal", @intrinsic("command line argument count"), 1)'),
               success=False)
        verify(source.replace("CONDITION", dead))

    result = verify(f"""to run:
    @intrinsic("store", {{guard}}, {dead})
    whenever guard:
        {bad}
run
""")
    assert result[0]["execution_references_left_unmatched"] > 0

    verify(f"""to run:
    whenever {live}:
        @intrinsic("store", item, 1)
        @intrinsic("discard", item)
run
""")
    # The outer branch can settle bindings for the inner branch without
    # constructing an instantiated body for the unselected inner branch.
    verify(f"""to run:
    whenever {live}:
        @intrinsic("store", shared, 0)
        whenever {dead}:
            @intrinsic("store", item, 1)
            @intrinsic("store", shared, item)
        @intrinsic("discard", shared)
run
""")
    # A later build can request the cached typed body for a constant call.
    # Its unentered branch stays unmaterialized across that round trip.
    select = f"""to get pick {{item}}:
    whenever {dead}:
        {bad}
    @intrinsic("return", item)
"""
    verify(select + '@intrinsic("discard", pick @intrinsic("command line argument count"))\n')
    verify(select + '@intrinsic("return", @intrinsic("subtract", pick 7, 7))\n')

    # A branch reference can contribute the identity of an enclosing implicit
    # binding, so a change in branch reachability cannot remove that reference.
    verify(f"""to run:
    whenever {dead}:
        @intrinsic("store", item, 1)
        {bad}
    @intrinsic("discard", item)
run
""", success=False)


def check_matcher_segment_reuse(root, build):
    main = root / "matcher_segments.dl"
    source = ('to alpha: @intrinsic("discard", 1)\n'
              'to beta: @intrinsic("discard", 2)\n'
              'to gamma: @intrinsic("discard", 3)\nalpha\nbeta\ngamma\n')

    def segments(result):
        manifest_path = Path(result[0]["cache_entry"])
        manifest = json.loads(manifest_path.read_bytes().split(b"\n", 2)[2])
        index = manifest_path.parent / f"matcher-{manifest['matcher_key']}.entry"
        descriptors = json.loads(index.read_bytes().split(b"\n", 2)[2])
        return {manifest_path.parent / f"matcher-segment-{entry['payload']}.entry"
                for entry in descriptors.values()}, index

    main.write_text(source)
    cold = build(entry=main)
    before, index = segments(cold)
    assert cold[0]["matcher_segments_built"] == len(before) > 1
    assert cold[0]["matcher_segments_reused"] == 0
    assert cold[0]["matcher_snapshot_bytes"] == sum(
        len(path.read_bytes().split(b"\n", 2)[2]) for path in before | {index})
    original_entries = {path: (path.stat().st_ino, path.read_bytes()) for path in before}
    main.write_text(source.replace('"discard", 1', '"discard", 4'))
    edited = build(entry=main)
    after, _ = segments(edited)
    assert edited[0]["matcher_segments_reused"] > 0, "body edit rewrote every matcher segment"
    assert edited[0]["matcher_segments_built"] < len(after)
    for path in before & after:
        assert original_entries[path] == (path.stat().st_ino, path.read_bytes()), \
            "body edit rewrote a retained matcher segment"
    assert edited[1:] == build(False, entry=main)[1:]

    # Segment filenames are content hashes. Arbitrarily deleting half can
    # remove every lookup while retaining only metadata, depending on paths.
    lookup_segments = {path for path in after if matcher_result_keys(path)}
    assert lookup_segments, "the fixture must contain cached matcher results"
    retained_lookup = min(lookup_segments)
    for path in after - {retained_lookup}:
        path.unlink()
    main.write_text(source.replace('"discard", 1', '"discard", 5'))
    evicted = build(entry=main)
    assert evicted[0]["matcher_segments_missing"] > 0
    assert evicted[0]["matcher_cache_hits"] > 0, "partial eviction discarded other matcher segments"
    assert evicted[1:] == build(False, entry=main)[1:]
    final, _ = segments(evicted)
    saved = {path: path.read_bytes() for path in final}
    try:
        for path, data in saved.items():
            path.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
        main.write_text(source.replace('"discard", 1', '"discard", 6'))
        failed = build(entry=main, success=False)
        assert "corrupt cache entry" in failed[1], "edited build ignored matcher segment corruption"
    finally:
        for path, data in saved.items():
            path.write_bytes(data)


def check_classification_segment_eviction(root, build):
    main = root / "classification_segment_eviction.dl"
    source = ('to consume {input}: @intrinsic("discard", input)\nconsume 1\n')
    main.write_text(source)
    cold = build(entry=main)
    manifest_path = Path(cold[0]["cache_entry"])
    directory = manifest_path.parent
    manifest = json.loads(manifest_path.read_bytes().split(b"\n", 2)[2])
    projection = read_payload(directory / f"payload-{manifest['payload_keys']['all_function_projection']}.entry")
    topology = projection["matcher_projection"]["classifications"]
    index = json.loads((directory / f"matcher-{manifest['matcher_key']}.entry")
                       .read_bytes().split(b"\n", 2)[2])
    assert len(index) > 1
    for prefix, entry in index.items():
        if prefix != topology[:2]:
            (directory / f"matcher-segment-{entry['payload']}.entry").unlink()
    main.write_text(source.replace('"discard", input', '"discard", @intrinsic("add", input, 1)'))
    edited = build(entry=main)
    assert edited[0]["matcher_segments_missing"] > 0
    assert edited[1:] == build(False, entry=main)[1:], "classification metadata eviction changed compilation"
