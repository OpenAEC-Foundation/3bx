import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import path from "node:path";
import {pathToFileURL} from "node:url";

const directory = path.resolve(process.argv[2]);
const {default: create} = await import(pathToFileURL(path.join(directory, "dynlex_web.js")));
const factory = () => create({locateFile: name => path.join(directory, name)});
const ide = await factory();
const clean = await factory();
const reset = () => ide.ccall("dynlex_web_init_incremental", null);
reset();

function build(module, sources, entry, mode) {
  const get = name => module.ccall("dynlex_web_get_" + name, "string");
  function set(name, value) {
    assert.equal(module.ccall("dynlex_web_set_" + name, "number", ["string"], [value]), 0);
  }
  set("import_sources", JSON.stringify(sources));
  set("entry_file", entry);
  const shader = mode === "vertex" || mode === "fragment";
  const status = shader
    ? module.ccall("dynlex_web_compile_and_emit_shader_spirv", "number", ["string"], [mode])
    : module.ccall("dynlex_web_compile_and_emit_" + mode, "number");
  const result = {
    status, diagnostics: JSON.parse(get("diagnostics_json")), wasm: get("output_wasm_base64"),
    shader: get("output_shader_spirv_base64"), reflection: get("shader_reflection_json")
  };
  return {result, stats: JSON.parse(get("compiler_log_json")).incremental};
}

function check(sources, {entry = "main.dl", mode = "wasm", status = 0} = {}) {
  const {result, stats} = build(ide, sources, entry, mode);
  clean.ccall("dynlex_web_init", null);
  assert.deepEqual(result, build(clean, sources, entry, mode).result);
  assert.equal(result.status, status, JSON.stringify(result.diagnostics));
  return {result, stats};
}

function execute({result}) {
  const module = new WebAssembly.Module(Buffer.from(result.wasm, "base64"));
  const instance = new WebAssembly.Instance(module, {env: {
    __linear_memory: new WebAssembly.Memory({initial: 150}),
    record_text() {}, read_number: () => 5
  }});
  return instance.exports.main();
}

const main = `import provider.dl
integer means: @intrinsic("type", "int")
to get stable item:
    @intrinsic("return", @intrinsic("add", item, 10))
@intrinsic("call", "env", "record_text", @intrinsic("type", "nothing"), "stable data")
@intrinsic("store", number, @intrinsic("call", "env", "read_number", integer))
@intrinsic("return", @intrinsic("add", base number, stable number))
`;
const project = {"main.dl": main, "provider.dl": 'to get base item:\n    @intrinsic("return", @intrinsic("add", item, 1))\n'};
const first = check(project);
assert.equal(execute(first), 21);
assert.equal(first.stats.outputReused, false);
assert.ok(first.stats.objectsBuilt > 1);
function patch(changes) {
  return ide.ccall("dynlex_web_update_import_sources", "number", ["string"], [JSON.stringify(changes)]);
}
assert.equal(patch({"provider.dl/nested": "cannot be a file and directory"}), 1);
assert.equal(patch({"provider.dl": null, "provider.dl/nested": ""}), 0);
assert.equal(ide.ccall("dynlex_web_compile_and_emit_wasm", "number"), 1);
assert.equal(ide.ccall("dynlex_web_get_output_wasm_len", "number"), 0);
assert.equal(patch({"provider.dl/nested": null, "provider.dl": project["provider.dl"]}), 0);
assert.equal(ide.ccall("dynlex_web_compile_and_emit_wasm", "number"), 0);
assert.ok(JSON.parse(ide.ccall("dynlex_web_get_compiler_log_json", "string")).incremental.outputReused);
assert.ok(check({...project, "unused.dl": "unrelated"}).stats.outputReused);
project["provider.dl"] = project["provider.dl"].replace("item, 1", "item, 2");
const edited = check(project);
assert.equal(execute(edited), 22);
assert.notEqual(edited.result.wasm, first.result.wasm);
assert.ok(edited.stats.expressionsReused > 0 && edited.stats.definitionsReused > 0);
assert.ok(edited.stats.matcherHits > 0);
assert.ok(edited.stats.objectsReused > 0 && edited.stats.objectsBuilt > 0);
assert.ok(check(project).stats.outputReused);
assert.equal(check({...project, "provider.dl": "broken provider"}, {status: 1}).result.wasm, "");
project["provider.dl"] = project["provider.dl"].replace("item, 2", "item, 3");
const corrected = check(project);
assert.equal(execute(corrected), 23);
assert.equal(corrected.stats.outputReused, false);
assert.notEqual(corrected.result.wasm, edited.result.wasm);
assert.equal(check({"main.dl": main}, {status: 1}).result.wasm, "");
assert.ok(check(project).stats.outputReused);
assert.equal(check({...project, "config.dl": "invalid configuration"}, {status: 1}).result.wasm, "");
assert.ok(check(project).stats.outputReused);
assert.equal(check(project, {mode: "wasm_traced"}).stats.outputReused, false);
assert.ok(check(project, {mode: "wasm_traced"}).stats.outputReused);
assert.ok(check(project).stats.outputReused);
assert.equal(check({...project, "other.dl": main}, {entry: "other.dl"}).stats.outputReused, false);
reset();
assert.equal(check(project).stats.matcherHits, 0);
const square = "import lib/std.dl\n\nsquare value means: value * value\n\nprint line square ";
const eight = check({"main.dl": square + "8"});
const nine = check({"main.dl": square + "9"});
assert.notEqual(eight.result.wasm, nine.result.wasm);
assert.ok(nine.stats.matcherHits > 0);
assert.ok(check({"main.dl": "# comment\n" + square + "9"}).stats.moduleReused);
const fragment = await readFile(new URL("../runtime/graphics_shaders/bit_reverse.dl", import.meta.url), "utf8");
const shaders = {"shader.dl": fragment};
const options = {entry: "shader.dl", mode: "fragment"};
assert.equal(check(shaders, options).stats.outputReused, false);
assert.ok(check(shaders, options).stats.outputReused);
console.log("IDE edit, dependency invalidation, recovery and output reuse match clean builds.");
