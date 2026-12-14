import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import path from "node:path";
import {pathToFileURL} from "node:url";

// Check the compiled module's actual memory limit without a multi-gigabyte fixture.
const directory = path.resolve(process.argv[2]);
const {default: createCompiler} = await import(pathToFileURL(path.join(directory, "dynlex_web.js")));
const module = await WebAssembly.compile(await readFile(path.join(directory, "dynlex_web.wasm")));
const pageBytes = 65536;
const limitBytes = 2 ** 31;
let memory;
await createCompiler({
  instantiateWasm(imports, receiveInstance) {
    const instance = new WebAssembly.Instance(module, imports);
    memory = Object.values(instance.exports).find(value => value instanceof WebAssembly.Memory);
    receiveInstance(instance);
    return instance.exports;
  }
});
memory.grow((limitBytes - memory.buffer.byteLength) / pageBytes);
assert.equal(memory.buffer.byteLength, limitBytes);
assert.throws(() => memory.grow(1), RangeError, "compiler heap must stop at 2 GiB");
