import assert from "node:assert/strict";
import path from "node:path";
import { readFile } from "node:fs/promises";
import { pathToFileURL } from "node:url";
import {
  buildRuntimeImports,
  createRuntimeFilesystem,
  inspectRuntimeWasmLayout,
  isSupportedRuntimeImport
} from "../../src/web/ide/public/compiler/runtimeImports.js";
import { createWgslTranslator } from "../../web/wgsl-translator.js";

const buildDir = process.argv[2] ? path.resolve(process.argv[2]) : path.resolve("build-web");
const modulePath = path.join(buildDir, "dynlex_web.js");
const translator = await createWgslTranslator(
  await readFile(path.join(buildDir, "dynlex_wgsl_translator.wasm"))
);
const moduleGlue = await readFile(modulePath, "utf8");
if (!moduleGlue.includes("__cxa_begin_catch")) {
  throw new Error("Browser compiler was built without C++ exception catching");
}

const imported = await import(pathToFileURL(modulePath).href);
const createModule = imported.default ?? imported;
if (typeof createModule !== "function") {
  throw new Error(`Expected module factory export from ${modulePath}`);
}

const moduleInstance = await createModule({
  locateFile(fileName) {
    return path.join(buildDir, fileName);
  }
});

moduleInstance.ccall("dynlex_web_init", null, [], []);

let nextLspRequestId = 1;
function exchangeLsp(message) {
  const json = moduleInstance.ccall(
    "dynlex_web_lsp_exchange_json",
    "string",
    ["string"],
    [JSON.stringify(message)]
  );
  const messages = JSON.parse(json);
  assert.ok(Array.isArray(messages), `LSP exchange must return an array, got: ${json}`);
  return messages;
}

function settleLspMessages(messages) {
  for (const message of messages) {
    if (typeof message?.method === "string" && Object.hasOwn(message, "id")) {
      const response = message.method === "workspace/semanticTokens/refresh"
        ? { jsonrpc: "2.0", id: message.id, result: null }
        : {
            jsonrpc: "2.0",
            id: message.id,
            error: { code: -32601, message: `Unsupported test client method: ${message.method}` }
          };
      settleLspMessages(exchangeLsp(response));
    }
  }
  return messages;
}

function requestLsp(method, params) {
  const id = nextLspRequestId++;
  const messages = settleLspMessages(exchangeLsp({ jsonrpc: "2.0", id, method, params }));
  const response = messages.find((message) => message?.id === id && !message.method);
  assert.ok(response, `LSP request ${method} returned no response: ${JSON.stringify(messages)}`);
  if (response.error) {
    throw new Error(`LSP request ${method} failed: ${JSON.stringify(response.error)}`);
  }
  return response.result;
}

function notifyLsp(method, params) {
  return settleLspMessages(exchangeLsp({ jsonrpc: "2.0", method, params }));
}

const initializeResult = requestLsp("initialize", {
  processId: null,
  rootUri: "file:///workspace",
  capabilities: {}
});
assert.equal(initializeResult.capabilities.textDocumentSync, 2);
assert.equal(initializeResult.capabilities.definitionProvider, true);
assert.equal(initializeResult.capabilities.hoverProvider, true);
assert.equal(initializeResult.capabilities.documentSymbolProvider, true);
assert.equal(initializeResult.capabilities.codeActionProvider, true);
assert.ok(initializeResult.capabilities.completionProvider);
assert.ok(initializeResult.capabilities.semanticTokensProvider);
notifyLsp("initialized", {});

const mainUri = "file:///workspace/main.dl";
const mainSource = `import lib/std.dl

to get value squared:
    return value * value

print line 8 squared
`;
moduleInstance.ccall("dynlex_web_set_main_source", null, ["string"], [mainSource]);
const didOpenMessages = notifyLsp("textDocument/didOpen", {
  textDocument: {
    uri: mainUri,
    languageId: "dynlex",
    version: 1,
    text: mainSource
  }
});
const publishedDiagnostics = didOpenMessages.find(
  (message) => message?.method === "textDocument/publishDiagnostics" && message.params?.uri === mainUri
);
assert.ok(publishedDiagnostics, `didOpen published no diagnostics: ${JSON.stringify(didOpenMessages)}`);
assert.deepEqual(publishedDiagnostics.params.diagnostics, []);

const nestedImportUri = "file:///workspace/nested-import.dl";
const nestedImportSource = "import nested/helpers.dl\n";
const runFixture = (name) => readFile(new URL(`../integration/run_statement/${name}`, import.meta.url), "utf8");
assert.equal(moduleInstance.ccall("dynlex_web_set_import_sources", "number", ["string"], [JSON.stringify({
  "nested/helpers.dl": "this deliberately unresolved fixture reports an imported diagnostic\n",
  "child.dl": await runFixture("child.dl")
})]), 0);
const nestedImportMessages = notifyLsp("textDocument/didOpen", {
  textDocument: {
    uri: nestedImportUri,
    languageId: "dynlex",
    version: 1,
    text: nestedImportSource
  }
});
const nestedImportDiagnosticUris = nestedImportMessages
  .filter((message) => message?.method === "textDocument/publishDiagnostics")
  .map((message) => message.params?.uri);
assert.ok(
  nestedImportDiagnosticUris.some((uri) => uri?.endsWith("/nested/helpers.dl")),
  `Nested web import did not publish the expected library diagnostic: ${JSON.stringify(nestedImportMessages)}`
);
for (const uri of nestedImportDiagnosticUris) {
  assert.match(uri, /^file:\/\/\/[^/]/, `LSP published a non-canonical document URI: ${uri}`);
}
notifyLsp("textDocument/didClose", { textDocument: { uri: nestedImportUri } });

const status = moduleInstance.ccall("dynlex_web_compile_and_emit_wasm", "number", [], []);
const diagnosticsJson = moduleInstance.ccall("dynlex_web_get_diagnostics_json", "string", [], []);
const diagnosticsPayload = JSON.parse(diagnosticsJson);
if (!Array.isArray(diagnosticsPayload.diagnostics)) {
  throw new Error("Diagnostics payload is missing diagnostics array");
}

const wasmLength = moduleInstance.ccall("dynlex_web_get_output_wasm_len", "number", [], []);
const wasmBase64 = moduleInstance.ccall("dynlex_web_get_output_wasm_base64", "string", [], []);
if (status !== 0) {
  throw new Error(`Compile status ${status}. Diagnostics: ${diagnosticsJson}`);
}
if (diagnosticsPayload.diagnostics.length > 0) {
  throw new Error(`Expected no diagnostics, got: ${diagnosticsJson}`);
}
if (!(wasmLength > 8)) {
  throw new Error(`Expected emitted wasm length > 8, got ${wasmLength}`);
}
if (typeof wasmBase64 !== "string" || wasmBase64.length === 0) {
  throw new Error("Expected emitted wasm base64 payload");
}

const textDocument = { uri: mainUri };
const hoverPayload = requestLsp("textDocument/hover", {
  textDocument,
  position: { line: 5, character: 14 }
});
assert.ok(hoverPayload?.contents, `Expected hover payload, got: ${JSON.stringify(hoverPayload)}`);

const importPathDefinition = requestLsp("textDocument/definition", {
  textDocument,
  position: { line: 0, character: 12 }
});
assert.equal(importPathDefinition?.uri, "file:///lib/std.dl");
assert.deepEqual(importPathDefinition.range, {start: {line: 0, character: 0}, end: {line: 0, character: 0}});
const definitionPayload = requestLsp("textDocument/definition", {
  textDocument,
  position: { line: 5, character: 14 }
});
assert.equal(definitionPayload?.uri, mainUri);
const importedDefinitionPayload = requestLsp("textDocument/definition", {
  textDocument,
  position: { line: 5, character: 2 }
});
assert.notEqual(importedDefinitionPayload?.uri, mainUri);
assert.equal(
  typeof requestLsp("dynlex/readDocument", { uri: importedDefinitionPayload.uri }),
  "string"
);

const completionPayload = requestLsp("textDocument/completion", {
  textDocument,
  position: { line: 5, character: 3 }
});
assert.ok(Array.isArray(completionPayload?.items) && completionPayload.items.length > 0);

const documentSymbols = requestLsp("textDocument/documentSymbol", { textDocument });
assert.ok(Array.isArray(documentSymbols) && documentSymbols.some((symbol) => symbol.name.includes("squared")));

const semanticTokensPayload = requestLsp("textDocument/semanticTokens/full", { textDocument });
if (!Array.isArray(semanticTokensPayload.data) || semanticTokensPayload.data.length === 0) {
  throw new Error(`Expected semantic token data, got: ${JSON.stringify(semanticTokensPayload)}`);
}
if (semanticTokensPayload.data.length % 5 !== 0) {
  throw new Error(`Semantic token payload must be groups of 5, got ${semanticTokensPayload.data.length}`);
}
assert.ok(Array.isArray(initializeResult.capabilities.semanticTokensProvider.legend.tokenTypes));

const renderedSemanticTokens = requestLsp("dynlex/renderSemanticTokens", textDocument);
assert.equal(typeof renderedSemanticTokens, "string");
assert.ok(renderedSemanticTokens.length > mainSource.length);

const instantiations = requestLsp("dynlex/instantiationsInDocument", textDocument);
assert.ok(Array.isArray(instantiations));
assert.ok(
  instantiations.some((entry) => (
    entry.options.some((option) => option.label === "{a 32-bit integer:value} squared")
  )),
  `Expected typed squared-value instantiation label, got: ${JSON.stringify(instantiations)}`
);

const instanceHoverUri = "file:///workspace/hover-instances.dl";
const instanceHoverSource = await readFile(new URL("../lsp/hover_instances/main.dl", import.meta.url), "utf8");
notifyLsp("textDocument/didOpen", { textDocument: {
  uri: instanceHoverUri, languageId: "dynlex", version: 1, text: instanceHoverSource
} });
for (const [version, expected] of [[1, "a 32-bit integer"], [2, "a pointer to a byte"]]) {
  if (version === 2) {
    notifyLsp("textDocument/didChange", { textDocument: { uri: instanceHoverUri, version },
      contentChanges: [{ text: instanceHoverSource.replace("echo 7)", 'echo "updated")') }] });
  }
  for (const position of [{line: 0, character: 16}, {line: 2, character: 29}]) {
    const hover = requestLsp("textDocument/hover", {textDocument: {uri: instanceHoverUri}, position});
    assert.ok(hover.contents.value.includes(expected), JSON.stringify(hover));
  }
}
notifyLsp("textDocument/didClose", {textDocument: {uri: instanceHoverUri}});

const ownershipHoverCases = JSON.parse(await readFile(new URL("../lsp/hover_ownership/expected.json", import.meta.url), "utf8"));
for (const test of ownershipHoverCases) {
  const source = await readFile(new URL("../lsp/hover_ownership/" + test.source, import.meta.url), "utf8");
  const uri = "file:///workspace/hover-ownership-" + test.source;
  notifyLsp("textDocument/didOpen", {textDocument: {uri, languageId: "dynlex", version: 1, text: source}});
  const data = requestLsp("textDocument/semanticTokens/full", {textDocument: {uri}}).data;
  const tokens = [];
  let line = 0, column = 0;
  for (let index = 0; index < data.length; index += 5) {
    const [deltaLine, deltaColumn, length, kind, modifiers] = data.slice(index, index + 5);
    line += deltaLine; column = deltaLine ? deltaColumn : column + deltaColumn;
    tokens.push({line, column, length, kind, modifiers});
  }
  for (const point of test.points) {
    const position = {line: point.line, character: source.split('\n')[point.line].lastIndexOf(point.word) + 1};
    const result = requestLsp("textDocument/hover", {textDocument: {uri}, position});
    if (Object.hasOwn(point, "value")) assert.deepEqual(result.contents, {kind: "markdown", value: point.value});
    else assert.ok(result.contents.value.startsWith("type:\n\n```dynlex\n" + point.type + "\n```"), JSON.stringify(result));
    if (Object.hasOwn(point, "constant")) {
      const legend = initializeResult.capabilities.semanticTokensProvider.legend;
      const token = tokens.find(token => token.line === position.line &&
        token.column <= position.character && position.character < token.column + token.length);
      assert.equal(legend.tokenTypes[token.kind], "variable");
      assert.equal(Boolean(token.modifiers & (1 << legend.tokenModifiers.indexOf("constant"))), point.constant);
      assert.equal(Boolean(token.modifiers & (1 << legend.tokenModifiers.indexOf("definition"))), point.definition);
    }
  }
  notifyLsp("textDocument/didClose", {textDocument: {uri}});
}

const markupHoverUri = "file:///workspace/hover-markup.dl";
const markupHoverSource = await readFile(new URL("../lsp/hover_markup/main.dl", import.meta.url), "utf8");
const markupHoverExpected = JSON.parse(await readFile(new URL("../lsp/hover_markup/expected.json", import.meta.url), "utf8"));
notifyLsp("textDocument/didOpen", {textDocument: {uri: markupHoverUri, languageId: "dynlex", version: 1, text: markupHoverSource}});
for (const {line, character, value} of markupHoverExpected) {
  const result = requestLsp("textDocument/hover", {textDocument: {uri: markupHoverUri}, position: {line, character}});
  assert.deepEqual(result.contents, {kind: "markdown", value});
}
notifyLsp("textDocument/didClose", {textDocument: {uri: markupHoverUri}});

const riverCallUri = "file:///workspace/river-calls.dl";
const riverCallSource = "import lib/std.dl\n\nclass:\n    patterns:\n        a passenger\n    members:\n        identifier as an integer\n\nthe sheep means: @intrinsic(\"construct\", a passenger, 1)\nthe wolf means: @intrinsic(\"construct\", a passenger, 2)\nthe hay means: @intrinsic(\"construct\", a passenger, 3)\n\nfunction get {a passenger:passenger} in the boat:\n    execute:\n        print line passenger's identifier\n\nto row to the other side:\n    print line \"row\"\n\nget the sheep in the boat and row to the other side\n";
notifyLsp("textDocument/didOpen", {
  textDocument: {
    uri: riverCallUri,
    languageId: "dynlex",
    version: 1,
    text: riverCallSource
  }
});
const riverCallExpressions = requestLsp("dynlex/callExpressions", { uri: riverCallUri });
const riverCommandSources = riverCallExpressions
  .filter((call) => (
    call.returnType === "nothing"
    && call.definition.uri === riverCallUri
  ))
  .map((call) => {
    assert.equal(call.range.start.line, call.range.end.line);
    const line = riverCallSource.split("\n")[call.range.start.line];
    return line.slice(call.range.start.character, call.range.end.character);
  });
assert.deepEqual(riverCommandSources, [
  "get the sheep in the boat",
  "row to the other side"
]);
notifyLsp("textDocument/didClose", { textDocument: { uri: riverCallUri } });

notifyLsp("dynlex/activeCursorChanged", {
  clientId: "web-smoke",
  uri: mainUri,
  version: 1,
  position: { line: 5, character: 14 }
});

const documentText = requestLsp("dynlex/readDocument", textDocument);
assert.equal(documentText, mainSource);
const standardLibraryText = requestLsp("dynlex/readDocument", { uri: "file:///lib/std.dl" });
assert.match(standardLibraryText, /function|flex|import/);

const quickFixDiagnostic = {
  range: {
    start: { line: 5, character: 0 },
    end: { line: 5, character: 5 }
  },
  severity: 1,
  message: "synthetic quick fix",
  data: {
    quickFixes: [
      {
        title: "Replace print",
        replacement: "print",
        range: {
          start: { line: 5, character: 0 },
          end: { line: 5, character: 5 }
        },
        uri: mainUri
      }
    ]
  }
};
const codeActions = requestLsp("textDocument/codeAction", {
  textDocument,
  range: quickFixDiagnostic.range,
  context: { diagnostics: [quickFixDiagnostic] }
});
assert.equal(codeActions.length, 1);
assert.equal(codeActions[0].title, "Replace print");
assert.equal(codeActions[0].edit.changes[mainUri][0].newText, "print");

const changedSource = mainSource.replace("8 squared", "9 squared");
const didChangeMessages = notifyLsp("textDocument/didChange", {
  textDocument: { uri: mainUri, version: 2 },
  contentChanges: [
    {
      range: {
        start: { line: 5, character: 11 },
        end: { line: 5, character: 12 }
      },
      text: "9"
    }
  ]
});
assert.ok(
  didChangeMessages.some((message) => message?.method === "workspace/semanticTokens/refresh"),
  "Incremental document sync must request semantic-token refresh"
);
assert.equal(requestLsp("dynlex/readDocument", textDocument), changedSource);

moduleInstance.ccall("dynlex_web_set_main_source", null, ["string"], [
  `import lib/shader_art.dl

set pulse to the shader time
set pulse to the sine of pulse
set pulse to pulse saturated
set the fragment color with a red channel of pulse, a green channel of 0.2, a blue channel of 0.8 and an alpha channel of 1.0
`
]);
const shaderStatus = moduleInstance.ccall(
  "dynlex_web_compile_and_emit_shader_spirv",
  "number",
  ["string"],
  ["fragment"]
);
const shaderDiagnosticsJson = moduleInstance.ccall("dynlex_web_get_diagnostics_json", "string", [], []);
const shaderSpirvBase64 = moduleInstance.ccall(
  "dynlex_web_get_output_shader_spirv_base64",
  "string",
  [],
  []
);
const shaderReflectionJson = moduleInstance.ccall("dynlex_web_get_shader_reflection_json", "string", [], []);
if (shaderStatus !== 0) {
  throw new Error(`Shader compile status ${shaderStatus}. Diagnostics: ${shaderDiagnosticsJson}`);
}
const shaderWgsl = translator.translate(Uint8Array.from(Buffer.from(shaderSpirvBase64, "base64")));
if (!shaderWgsl.includes("@fragment") || !shaderWgsl.includes("fn main")) {
  throw new Error(`Expected WebGPU fragment source, got: ${shaderWgsl}`);
}
const shaderUniforms = JSON.parse(shaderReflectionJson);
if (!Array.isArray(shaderUniforms.uniforms) || shaderUniforms.uniforms.length !== 1) {
  throw new Error(`Expected one reflected shader uniform, got: ${shaderReflectionJson}`);
}
if (
  shaderUniforms.uniforms[0].name !== "time"
  || shaderUniforms.uniforms[0].group !== 0
  || shaderUniforms.uniforms[0].binding !== 0
) {
  throw new Error(`Unexpected reflected shader uniform: ${shaderReflectionJson}`);
}

const bitReverseSource = await readFile(new URL('../runtime/graphics_shaders/bit_reverse.dl', import.meta.url), 'utf8');
moduleInstance.ccall('dynlex_web_set_main_source', null, ['string'], [bitReverseSource]);
assert.equal(moduleInstance.ccall('dynlex_web_compile_and_emit_shader_spirv', 'number', ['string'], ['fragment']), 0,
  moduleInstance.ccall('dynlex_web_get_diagnostics_json', 'string'));
const bitReverseBytes = Uint8Array.from(Buffer.from(moduleInstance.ccall('dynlex_web_get_output_shader_spirv_base64', 'string'), 'base64'));
const bitReverseStages = translator.translateBoth(bitReverseBytes, 'fragment');
assert(bitReverseStages.webgpu.includes('reverseBits('), 'WebGPU retains its supported bit reversal');
assert(!bitReverseStages.webgl.includes('bitfieldReverse'), 'WebGL 2 must receive ES 3.00 operations');
assert.deepEqual(bitReverseStages.bindings, []);
assert.equal(bitReverseStages.uniforms[0].binding, 0);

moduleInstance.ccall("dynlex_web_set_main_source", null, ["string"], [
  `import lib/shader.dl

set the output position with x the vertex x, y the vertex y, z the vertex z and w the vertex w
`
]);
const vertexShaderStatus = moduleInstance.ccall(
  "dynlex_web_compile_and_emit_shader_spirv",
  "number",
  ["string"],
  ["vertex"]
);
const vertexShaderDiagnosticsJson = moduleInstance.ccall(
  "dynlex_web_get_diagnostics_json",
  "string",
  [],
  []
);
const vertexShaderSpirvBase64 = moduleInstance.ccall(
  "dynlex_web_get_output_shader_spirv_base64",
  "string",
  [],
  []
);
if (vertexShaderStatus !== 0) {
  throw new Error(
    `Vertex shader compile status ${vertexShaderStatus}. Diagnostics: ${vertexShaderDiagnosticsJson}`
  );
}
const vertexShaderWgsl = translator.translate(
  Uint8Array.from(Buffer.from(vertexShaderSpirvBase64, "base64"))
);
if (!vertexShaderWgsl.includes("@vertex") || !vertexShaderWgsl.includes("@builtin(position)")) {
  throw new Error(`Expected WebGPU vertex source, got: ${vertexShaderWgsl}`);
}

moduleInstance.ccall("dynlex_web_set_main_source", null, ["string"], [
  `import lib/shader.dl

if this is a vertex shader:
    set the smooth shader interpolant named "surface" at location 0 to ([(the vertex x), (the vertex y), (the vertex z), 1.0] as an aggregate of 4 floating-point number values)
    set the output position with x (the vertex x), y (the vertex y), z (the vertex z) and w (the vertex w)

if this is a fragment shader:
    set shade to the element at 0 in (the smooth shader interpolant named "surface" at location 0 of type an aggregate of 4 floating-point number values)
    set the fragment color with a red channel of shade, a green channel of shade, a blue channel of shade and an alpha channel of 1.0
`
]);
const interpolantWgsl = {};
for (const stage of ["fragment", "vertex"]) {
  const status = moduleInstance.ccall(
    "dynlex_web_compile_and_emit_shader_spirv",
    "number",
    ["string"],
    [stage]
  );
  const diagnostics = moduleInstance.ccall("dynlex_web_get_diagnostics_json", "string", [], []);
  if (status !== 0) {
    throw new Error(`Shader interpolant ${stage} compile failed: ${diagnostics}`);
  }
  const spirvBase64 = moduleInstance.ccall(
    "dynlex_web_get_output_shader_spirv_base64",
    "string",
    [],
    []
  );
  interpolantWgsl[stage] = translator.translate(
    Uint8Array.from(Buffer.from(spirvBase64, "base64"))
  );
}
const surfaceInterpolantName = "dynlex_interpolant_73757266616365";
if (
  !interpolantWgsl.vertex.includes(surfaceInterpolantName)
  || !interpolantWgsl.fragment.includes(surfaceInterpolantName)
) {
  throw new Error(`Named shader interpolant did not survive WebGPU translation: ${
    JSON.stringify(interpolantWgsl)
  }`);
}

moduleInstance.ccall("dynlex_web_set_main_source", null, ["string"], [
  `an integer means: @intrinsic("type", "int")
class:
    patterns:
        a type-only resource
    members:
        value as an integer
    retain:
        @intrinsic("discard", @intrinsic("lifecycle value"))
    release:
        @intrinsic("call", "libc", "abort", @intrinsic("type", "nothing"))
@intrinsic("discard", @intrinsic("size of", a type-only resource))
to increase value:
    @intrinsic("store", value, @intrinsic("add", value, 1.0))
function run:
    globals: number
    execute:
        @intrinsic("store", local, 0.5)
        increase local
        increase number
@intrinsic("store", number, @intrinsic("extract element", @intrinsic("shader input", "FragCoord"), 0))
run
@intrinsic("shader output", @intrinsic("construct", @intrinsic("vector", 4), number, 0.0, 0.0, 1.0))
`
]);
const globalReferenceStatus = moduleInstance.ccall(
  "dynlex_web_compile_and_emit_shader_spirv", "number", ["string"], ["fragment"]
);
assert.equal(
  globalReferenceStatus, 0,
  moduleInstance.ccall("dynlex_web_get_diagnostics_json", "string", [], [])
);
const globalReferenceSpirv = moduleInstance.ccall("dynlex_web_get_output_shader_spirv_base64", "string", [], []);
const globalReferenceWgsl = translator.translate(Uint8Array.from(Buffer.from(globalReferenceSpirv, "base64")));
assert.match(globalReferenceWgsl, /@fragment/);

moduleInstance.ccall("dynlex_web_set_main_source", null, ["string"], ["this shader does not compile"]);
const invalidShaderStatus = moduleInstance.ccall(
  "dynlex_web_compile_and_emit_shader_spirv",
  "number",
  ["string"],
  ["fragment"]
);
const invalidShaderSpirv = moduleInstance.ccall(
  "dynlex_web_get_output_shader_spirv_base64",
  "string",
  [],
  []
);
if (invalidShaderStatus === 0) {
  throw new Error("Invalid shader source compiled successfully");
}
if (invalidShaderSpirv !== "") {
  throw new Error("A failed shader compilation retained a stale SPIR-V artifact");
}

const wasmBytes = Uint8Array.from(Buffer.from(wasmBase64, "base64"));
const wasmModule = await WebAssembly.compile(wasmBytes);
const importSpecs = WebAssembly.Module.imports(wasmModule);
assert.ok(importSpecs.every(isSupportedRuntimeImport), "Program imports must be supported by the runtime");
const stdoutChunks = [];
const runtimeFilesystem = createRuntimeFilesystem();
const runtimeImports = buildRuntimeImports(
  stdoutChunks,
  runtimeFilesystem,
  inspectRuntimeWasmLayout(wasmBytes)
);
const instance = await WebAssembly.instantiate(wasmModule, runtimeImports);
const entryPoint = instance.exports.main ?? instance.exports._start;
if (typeof entryPoint !== "function") {
  throw new Error("Expected program entry point export named 'main' or '_start'");
}
entryPoint();
const runtimeOutput = stdoutChunks.join("");
if (runtimeOutput !== "64\n") {
  throw new Error(`Expected runtime output \"64\\n\", got ${JSON.stringify(runtimeOutput)}`);
}

async function compileAndRun(source) {
  moduleInstance.ccall("dynlex_web_set_main_source", null, ["string"], [source]);
  const compileStatus = moduleInstance.ccall("dynlex_web_compile_and_emit_wasm", "number", [], []);
  const compileDiagnostics = moduleInstance.ccall("dynlex_web_get_diagnostics_json", "string", [], []);
  if (compileStatus !== 0) {
    throw new Error(`Compile status ${compileStatus}. Diagnostics: ${compileDiagnostics}`);
  }
  const payload = JSON.parse(compileDiagnostics);
  if (!Array.isArray(payload.diagnostics) || payload.diagnostics.length > 0) {
    throw new Error(`Expected no diagnostics, got: ${compileDiagnostics}`);
  }

  const compiledBase64 = moduleInstance.ccall("dynlex_web_get_output_wasm_base64", "string", [], []);
  const compiledBytes = Uint8Array.from(Buffer.from(compiledBase64, "base64"));
  const compiledModule = await WebAssembly.compile(compiledBytes);
  const compiledImports = WebAssembly.Module.imports(compiledModule);
  const unsupported = compiledImports.filter((importSpec) => !isSupportedRuntimeImport(importSpec));
  if (unsupported.length > 0) {
    throw new Error(
      `Unsupported runtime imports: ${unsupported.map(({ module, name }) => `${module}.${name}`).join(", ")}`
    );
  }

  const output = [];
  const imports = buildRuntimeImports(
    output,
    runtimeFilesystem,
    inspectRuntimeWasmLayout(compiledBytes)
  );
  const compiledInstance = await WebAssembly.instantiate(compiledModule, imports);
  const compiledEntryPoint = compiledInstance.exports.main ?? compiledInstance.exports._start;
  if (typeof compiledEntryPoint !== "function") {
    throw new Error("Expected filesystem program entry point export named 'main' or '_start'");
  }
  assert.equal(compiledEntryPoint(), 0, "Compiled program must return successfully");
  return output.join("");
}

assert.equal(await compileAndRun(await runFixture("main.dl")), await runFixture("expected.txt"));

assert.equal(await compileAndRun(`to get pointer is null:
    @intrinsic("return", @intrinsic("equal", pointer, @intrinsic("cast", 0, @intrinsic("type", "string"))))
@intrinsic("return", "x" is null)
`), "");

const capturedStorageSource = await readFile(
  path.resolve(import.meta.dirname, "../required/argument_pack_property_assignment/main.dl"),
  "utf8"
);
assert.equal(await compileAndRun(capturedStorageSource), "");
assert.equal(await compileAndRun(`import lib/std.dl
set x to 1 and add 2 to it
print x
`), "3");

const explicitOperandFixture = new URL('../required/explicit_named_operator_operand/', import.meta.url);
assert.equal(await compileAndRun(await readFile(new URL('main.dl', explicitOperandFixture), 'utf8')),
  await readFile(new URL('expected.txt', explicitOperandFixture), 'utf8'));

assert.equal(await compileAndRun(`function [height is] {value}:
    replacement:
        @intrinsic("add", value, 1)
function {value} [is finite]:
    replacement:
        @intrinsic("equal", value, value)
function [validate] {height}:
    execute:
        @intrinsic("return", height is finite)
@intrinsic("discard", validate 1.0)
`), '');

assert.equal(await compileAndRun(await readFile(
  new URL('../required/nested_trial_constant_scope/main.dl', import.meta.url), 'utf8')), '');

const unboundClassFixture = new URL('../required/unbound_class_symbol/', import.meta.url);
assert.equal(await compileAndRun(await readFile(new URL('main.dl', unboundClassFixture), 'utf8')),
  await readFile(new URL('expected.txt', unboundClassFixture), 'utf8'));

for (const fixture of ['recursive_inline_pointer_layout', 'recursive_inline_array_layout', 'member_nested_type_expressions']) {
  const directory = new URL(`../required/${fixture}/`, import.meta.url);
  assert.equal(await compileAndRun(await readFile(new URL('main.dl', directory), 'utf8')),
    await readFile(new URL('expected.txt', directory), 'utf8'), fixture);
}
assert.equal(await compileAndRun(await readFile(new URL('../required/data_section_result_probes/main.dl', import.meta.url), 'utf8')), '',
  'Independent data-section result probes must preserve compile-time type values.');
for (const [fixture, message] of [
  ['recursive_inline_storage_invalid', /recursive inline storage; use a pointer to break the cycle/],
  ['recursive_array_storage_invalid', /recursive inline storage; use a pointer to break the cycle/],
  ['lifecycle_missing_release', /managed class requires both retain and release sections/],
  ['lifecycle_missing_retain', /managed class requires both retain and release sections/]
]) {
  const source = await readFile(new URL(`../required/${fixture}/main.dl`, import.meta.url), 'utf8');
  moduleInstance.ccall('dynlex_web_set_main_source', null, ['string'], [source]);
  assert.notEqual(moduleInstance.ccall('dynlex_web_compile_and_emit_wasm', 'number', [], []), 0, fixture);
  const diagnostics = moduleInstance.ccall('dynlex_web_get_diagnostics_json', 'string', [], []);
  assert.match(diagnostics, message, fixture);
}

// Exercise the rebuilt compiler and its embedded standard library with the
// same numeric and scope-rule regressions as the native compiler.
for (const fixture of ["scope_rules_function_body", "numeric_library_patterns"]) {
  const fixtureRoot = new URL(`../integration/${fixture}/`, import.meta.url);
  const source = await readFile(new URL("main.dl", fixtureRoot), "utf8");
  const expected = await readFile(new URL("expected.txt", fixtureRoot), "utf8");
  assert.equal(await compileAndRun(source), expected, fixture);
}

const writeOutput = await compileAndRun(`import lib/filesystem.dl

write the string form of "saved" to the file at "session.txt" and print line it succeeded
append the string form of "-data" to the file at "session.txt" and print line it succeeded
copy the filesystem entry at "session.txt" to "copy.txt" and print line it succeeded
rename the filesystem entry at "copy.txt" to "moved.txt" and print line it succeeded
delete the filesystem entry at "session.txt" and print it succeeded
`);
if (writeOutput !== "true\ntrue\ntrue\ntrue\ntrue") {
  throw new Error(`Unexpected filesystem mutation output: ${JSON.stringify(writeOutput)}`);
}

const readOutput = await compileAndRun(`import lib/filesystem.dl

read the file at "moved.txt" and print line it succeeded
print line the contents of it
delete the filesystem entry at "moved.txt" and print it succeeded
`);
if (readOutput !== "true\nsaved-data\ntrue") {
  throw new Error(`Unexpected persistent filesystem output: ${JSON.stringify(readOutput)}`);
}

const metadataOutput = await compileAndRun(`import lib/filesystem.dl

create a directory at "metadata" and print line it succeeded
print lines ("metadata" is a regular file) and ("metadata" is readable)
write the string form of "contents" to the file at "metadata/file.txt" and print line it succeeded
print line "metadata/file.txt" is a regular file
set entry to the file system entry at "metadata/file.txt"
print line entry's modification time's seconds > 0
read the file at "missing.txt" and print line it succeeded
print line the error message of it is not empty
delete the filesystem entry at "metadata/file.txt"
delete the filesystem entry at "metadata"
`);
if (metadataOutput !== "true\nfalse\nfalse\ntrue\ntrue\ntrue\nfalse\ntrue\n") {
  throw new Error(`Unexpected filesystem metadata output: ${JSON.stringify(metadataOutput)}`);
}

const transactionOutput = await compileAndRun(`import lib/filesystem.dl

write the string form of "web" to the file at "transaction-source.txt"
set entry to the file system entry at "transaction-source.txt"
print lines (entry is supported), (entry lookup succeeded), (entry was found) and (entry is a regular file)
print lines (entry's mode is unsupported), (entry supports modification times) and (entry's identity is unsupported)
create a staging file beside "transaction-source.txt" and set staging to it
print lines (staging is unsupported), (staging failed) and (staging's error message is not empty)
delete the filesystem entry at "transaction-source.txt"
`);
if (transactionOutput !== "true\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\n") {
  throw new Error(`Unexpected filesystem transaction-capability output: ${JSON.stringify(transactionOutput)}`);
}

const pathOutput = await compileAndRun(`import lib/path.dl

set style to the POSIX path style
set decoding to the path from "file:///tmp/%C3%A9%20path" interpreted as a file URI using style
print lines (decoding succeeded), (decoding is supported) and (decoding's value = "/tmp/é path")
set encoding to the file URI representing "/tmp/é path" using style
print line ((encoding succeeded) and ((encoding is supported) and ((encoding's value) = "file:///tmp/%C3%A9%20path")))

set resolution to the path from (the string form of "file:///tmp/native") interpreted as a file URI
print lines (resolution failed), (resolution is unsupported) and (resolution's value is empty)
print line resolution's error message is not empty
set reference to the file URI for (the string form of "/tmp/native") interpreted as a native path
print lines (reference failed), (reference is unsupported) and (reference's error message is not empty)
`);
if (pathOutput !== "true\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\n") {
  throw new Error(`Unexpected browser path output: ${JSON.stringify(pathOutput)}`);
}

const hostOutput = await compileAndRun(`import lib/host.dl

set executable to the running executable path
set directory to the running executable directory
set platform to whether the host platform is Windows
read a chunk from the standard input and set input to it
print lines (executable failed), (executable is unsupported) and (executable's error message is not empty)
print lines (directory failed), (directory is unsupported) and (directory's error message is not empty)
print lines (platform failed), (platform is unsupported), (platform's error message is not empty) and (input failed)
print lines (input is unsupported), (the length of input's contents is 0) and (input has not reached the end of file)
print line input's error message is not empty
`);
if (hostOutput !== "true\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\ntrue\n") {
  throw new Error(`Unexpected browser host output: ${JSON.stringify(hostOutput)}`);
}

const variadicOutput = await compileAndRun(
  `function print a variadic sample:
    replacement:
        @intrinsic("discard", @intrinsic("variadic call", "libc", "printf", @intrinsic("type", "int", 32), 1, "%d %.1f %d %s\\n", @intrinsic("cast", 7, @intrinsic("type", "int", 8)), @intrinsic("cast", 1.5, @intrinsic("type", "float", 32)), @intrinsic("cast", 1, @intrinsic("type", "bool")), "ok"))

print a variadic sample`
);
if (variadicOutput !== "7 1.5 1 ok\n") {
  throw new Error(`Unexpected variadic runtime output: ${JSON.stringify(variadicOutput)}`);
}

const targetLayoutOutput = await compileAndRun(`import lib/std.dl

class:
    patterns:
        [a|] layout sample
    members:
        marker as a byte
        text as a string
        count as a 32 bit integer

class:
    patterns:
        [an|] aligned layout sample
    alignment:
        16
    members:
        marker as a byte
        padding:
            8
        count as a 32 bit integer
        tail as a byte

an aligned layout sample with marker {byte:marker}, count {a 32 bit integer:count} and tail {byte:tail} means: @intrinsic("construct", an aligned layout sample, marker, count, tail)

class:
    patterns:
        [a|] generic layout sample
    members:
        value

print line the size of a pointer to a generic layout sample
print line the size of a pointer to a pointer to a generic layout sample
print line @intrinsic("size of", @intrinsic("array", 3, a pointer to a generic layout sample))
print lines (the size of a string), (the size of a layout sample) and (the size of a C long integer)
print line the size of an aligned layout sample
set sample to an aligned layout sample with marker 1 as a byte, count 42 and tail 2 as a byte
print lines sample's count and sample's tail
`);
if (targetLayoutOutput !== "4\n4\n12\n12\n20\n4\n16\n42\n2\n") {
  throw new Error(`Unexpected wasm target layout output: ${JSON.stringify(targetLayoutOutput)}`);
}

for (const fixture of ["managed_custom_fields", "managed_custom_zero_fields"]) {
  const directory = new URL(`../required/${fixture}/`, import.meta.url);
  const source = await readFile(new URL("main.dl", directory), "utf8");
  const expected = await readFile(new URL("expected.txt", directory), "utf8");
  assert.equal(await compileAndRun(source), expected, fixture);
}

// A successful compile must preserve source ranges and related notes across LLVM emission.
const warningSource = await readFile(
  new URL("../integration/scope_rules_public_contradicts_rule/helper.dl", import.meta.url), "utf8"
);
moduleInstance.ccall("dynlex_web_set_main_source", null, ["string"], [warningSource + "\nprint line the answer\n"]);
assert.equal(moduleInstance.ccall("dynlex_web_compile_and_emit_wasm", "number", [], []), 0);
const warnings = JSON.parse(moduleInstance.ccall("dynlex_web_get_diagnostics_json", "string")).diagnostics;
assert.equal(warnings.length, 1);
assert.equal(warnings[0].severity, "warning");
assert.deepEqual(warnings[0].range.start, {file: "/workspace/main.dl", line: 6, column: 1});
assert.deepEqual(warnings[0].related[0].range.start, {file: "/workspace/main.dl", line: 4, column: 5});

for (const fixture of ["dereference_requires_pointer", "dereference_overload_body"]) {
  const source = await readFile(new URL(`../required/${fixture}/main.dl`, import.meta.url), "utf8");
  moduleInstance.ccall("dynlex_web_set_main_source", null, ["string"], [source]);
  assert.notEqual(moduleInstance.ccall("dynlex_web_compile_and_emit_wasm", "number", [], []), 0, fixture);
  const diagnostics = JSON.parse(moduleInstance.ccall("dynlex_web_get_diagnostics_json", "string", [], []));
  assert.ok(diagnostics.diagnostics.some(item => item.message.includes("dereference requires a pointer argument")), fixture);
}

moduleInstance.ccall("dynlex_web_init", null, [], []);
nextLspRequestId = 1;
const shaderInitializeResult = requestLsp("initialize", {
  processId: null,
  rootUri: "file:///workspace",
  capabilities: {},
  initializationOptions: {
    dynlex: {
      analysisProfiles: [
        { target: "spirv", shaderStage: "fragment" },
        { target: "spirv", shaderStage: "vertex" }
      ]
    }
  }
});
assert.equal(shaderInitializeResult.capabilities.hoverProvider, true);
notifyLsp("initialized", {});

const shaderHoverUri = "file:///workspace/dual-stage.dl";
const shaderHoverSource = await readFile(new URL("../games/dual_stage_shader.dl", import.meta.url), "utf8");
const shaderHoverMessages = notifyLsp("textDocument/didOpen", {
  textDocument: {
    uri: shaderHoverUri,
    languageId: "dynlex",
    version: 1,
    text: shaderHoverSource
  }
});
const shaderDiagnostics = shaderHoverMessages
  .filter((message) => message?.method === "textDocument/publishDiagnostics")
  .flatMap((message) => message.params.diagnostics);
assert.equal(
  shaderDiagnostics.some((diagnostic) => diagnostic.severity === 1),
  false,
  `Dual-stage shader LSP analysis reported errors: ${JSON.stringify(shaderDiagnostics)}`
);
const shaderHover = requestLsp("textDocument/hover", {
  textDocument: { uri: shaderHoverUri },
  position: { line: 5, character: 9 }
});
assert.ok(
  shaderHover?.contents,
  `Expected shader hover payload, got ${JSON.stringify(shaderHover)} after ${JSON.stringify(shaderHoverMessages)}`
);
const shaderSemanticTokens = requestLsp("textDocument/semanticTokens/full", {
  textDocument: { uri: shaderHoverUri }
});
assert.ok(
  Array.isArray(shaderSemanticTokens?.data) && shaderSemanticTokens.data.length > 0,
  `Expected dual-stage shader semantic tokens, got ${JSON.stringify(shaderSemanticTokens)}`
);
assert.ok(
  new Set(shaderSemanticTokens.data.filter((_, index) => index % 5 === 3)).size >= 3,
  `Expected several shader semantic token types, got ${JSON.stringify(shaderSemanticTokens)}`
);
notifyLsp("textDocument/didClose", { textDocument: { uri: shaderHoverUri } });

console.log(`DynLex web smoke passed (status=${status}, wasmLength=${wasmLength})`);
