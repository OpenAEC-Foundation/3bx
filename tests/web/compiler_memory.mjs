import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import path from "node:path";
import {pathToFileURL} from "node:url";

// The website build crosses the 2 GiB boundary. Grow the real compiler's
// memory and touch one high page without allocating a multi-gigabyte fixture.
const directory = path.resolve(process.argv[2]);
const {default: createCompiler} = await import(pathToFileURL(path.join(directory, "dynlex_web.js")));
const module = await WebAssembly.compile(await readFile(path.join(directory, "dynlex_web.wasm")));
const pageBytes = 65536;
const highAddress = 2 ** 31;
const compiler = await createCompiler({
  instantiateWasm(imports, receiveInstance) {
    const instance = new WebAssembly.Instance(module, imports);
    const memory = Object.values(instance.exports).find(value => value instanceof WebAssembly.Memory);
    memory.grow((highAddress - memory.buffer.byteLength) / pageBytes + 1);
    new Uint8Array(memory.buffer, highAddress, 2).set([65, 0]);
    receiveInstance(instance);
    return instance.exports;
  }
});
// Wasm i32 results reach JavaScript as signed numbers.
assert.equal(compiler.UTF8ToString(highAddress | 0), "A");
