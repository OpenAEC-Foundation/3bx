import {createFreeRangeIndex} from './runtimeHeap.js';
import {createFileImports, createRuntimeFilesystem, readCString, writeCString} from './runtimeFilesystem.js';
import {createHostImports} from './runtimeHost.js';
export {runProgramEntry} from './runtimeHost.js';
import {inspectRuntimeWasmLayout} from './runtimeLayout.js';
import {createWideIntegerImports, wideIntegerImportNames} from './runtimeWideIntegers.js';

// LLVM lowers these floating-point intrinsics to C ABI imports in WebAssembly.
// Share the definitions with import validation so the IDE accepts the same runtime.
function minimumNumber(left, right) {
  if (Number.isNaN(left)) return right;
  if (Number.isNaN(right)) return left;
  return Math.min(left, right);
}

function maximumNumber(left, right) {
  if (Number.isNaN(left)) return right;
  if (Number.isNaN(right)) return left;
  return Math.max(left, right);
}

function roundAwayFromZero(value) {
  return Math.sign(value) * Math.floor(Math.abs(value) + 0.5);
}

function floatingRemainder(left, right) {
  return left % right;
}

function powerOfTwo(value) {
  return Math.pow(2, value);
}

const mathImports = {
  sin: Math.sin, sinf: Math.sin,
  cos: Math.cos, cosf: Math.cos,
  exp: Math.exp, expf: Math.exp,
  exp2: powerOfTwo, exp2f: powerOfTwo,
  log: Math.log, logf: Math.log,
  pow: Math.pow, powf: Math.pow,
  atan2: Math.atan2, atan2f: Math.atan2,
  fmod: floatingRemainder, fmodf: floatingRemainder,
  round: roundAwayFromZero, roundf: roundAwayFromZero,
  fmin: minimumNumber, fminf: minimumNumber,
  fmax: maximumNumber, fmaxf: maximumNumber
};

const supportedEnvImports = new Set([
  ...Object.keys(mathImports),
  ...wideIntegerImportNames,
  "__linear_memory",
  "abort",
  "calloc",
  "dynlex_filesystem_clear_error",
  "dynlex_filesystem_create_directories",
  "dynlex_filesystem_directory_copy_name",
  "dynlex_filesystem_directory_next",
  "dynlex_filesystem_directory_open",
  "dynlex_filesystem_directory_release",
  "dynlex_filesystem_directory_retain",
  "dynlex_filesystem_entry",
  "dynlex_filesystem_error_message",
  "dynlex_filesystem_file_finish",
  "dynlex_filesystem_file_open",
  "dynlex_filesystem_file_read",
  "dynlex_filesystem_file_release",
  "dynlex_filesystem_file_retain",
  "dynlex_filesystem_file_rewind",
  "dynlex_filesystem_file_write",
  "dynlex_filesystem_remove_tree",
  "dynlex_filesystem_rename",
  "dynlex_filesystem_status",
  "dynlex_filesystem_staging_cancel",
  "dynlex_filesystem_staging_commit",
  "dynlex_filesystem_staging_copy_path",
  "dynlex_filesystem_staging_create",
  "dynlex_filesystem_staging_path_length",
  "dynlex_filesystem_staging_release",
  "dynlex_filesystem_staging_restore_metadata",
  "dynlex_filesystem_staging_retain",
  "dynlex_filesystem_staging_state",
  "dynlex_filesystem_staging_write",
  "dynlex_filesystem_temporary_directory_copy_path",
  "dynlex_filesystem_temporary_directory_create",
  "dynlex_filesystem_temporary_directory_path_length",
  "dynlex_filesystem_temporary_directory_release",
  "dynlex_filesystem_temporary_directory_retain",
  "dynlex_filesystem_temporary_file_open",
  "dynlex_filesystem_transactions_supported",
  "dynlex_host_error_message",
  "dynlex_host_executable_directory",
  "dynlex_host_executable_path",
  "dynlex_host_environment_value",
  "dynlex_host_find_executable",
  "dynlex_host_exit",
  "dynlex_host_is_administrator",
  "dynlex_host_platform_name",
  "dynlex_host_platform_is_windows",
  "dynlex_host_read_standard_input",
  "dynlex_host_user_cache_directory",
  "dynlex_host_write_standard_error",
  "dynlex_print_i64",
  "dynlex_print_string",
  "fclose",
  "ferror",
  "fflush",
  "fgetc",
  "fopen",
  "fprintf",
  "fread",
  "free",
  "fwrite",
  "malloc",
  "memchr",
  "memcpy",
  "memmove",
  "memset",
  "printf",
  "puts",
  "rand",
  "realloc",
  "remove",
  "rename",
  "rewind",
  "snprintf",
  "srand",
  "strlen",
  "time",
  "tmpfile"
]);

export { createRuntimeFilesystem, inspectRuntimeWasmLayout };

export function toNumber(value) {
  return Number(value);
}

export function toNonNegativeInteger(value) {
  const converted = toNumber(value);
  const number = Number.isFinite(converted) ? Math.trunc(converted) : 0;
  return number < 0 ? 0 : number;
}

export function isSupportedRuntimeImport(importSpec) {
  if (importSpec.module !== "env") {
    return false;
  }
  return supportedEnvImports.has(importSpec.name);
}

function cStringBytes(memory, pointer) {
  const bytes = new Uint8Array(memory.buffer);
  const start = toNonNegativeInteger(pointer);
  let end = start;
  while (end < bytes.length && bytes[end] !== 0) {
    end += 1;
  }
  return bytes.subarray(start, end);
}

function readUtf8(memory, pointer, length) {
  const bytes = new Uint8Array(memory.buffer);
  const start = toNonNegativeInteger(pointer);
  const maxLength = Math.max(0, Math.min(bytes.length - start, toNonNegativeInteger(length)));
  return new TextDecoder().decode(bytes.subarray(start, start + maxLength));
}

function createVarargsReader(memory, pointer) {
  let offset = toNonNegativeInteger(pointer);
  const view = new DataView(memory.buffer);

  function read(alignment, size, operation) {
    offset = Math.ceil(offset / alignment) * alignment;
    const end = offset + size;
    if (!Number.isSafeInteger(end) || end > memory.buffer.byteLength) {
      throw new WebAssembly.RuntimeError(`${operation} reads beyond program memory`);
    }
    const argumentOffset = offset;
    offset = end;
    return argumentOffset;
  }

  return {
    float64() {
      return view.getFloat64(read(8, 8, "variadic floating-point argument"), true);
    },
    int32() {
      return view.getInt32(read(4, 4, "variadic integer argument"), true);
    },
    int64() {
      return view.getBigInt64(read(8, 8, "variadic integer argument"), true);
    },
    pointer() {
      return view.getUint32(read(4, 4, "variadic pointer argument"), true);
    },
    uint32() {
      return view.getUint32(read(4, 4, "variadic integer argument"), true);
    },
    uint64() {
      return view.getBigUint64(read(8, 8, "variadic integer argument"), true);
    }
  };
}

function applyFormatWidth(text, width, flags, numeric = false) {
  if (width === null || text.length >= width) {
    return text;
  }
  const padding = (flags.includes("0") && !flags.includes("-") && numeric ? "0" : " ").repeat(width - text.length);
  if (flags.includes("-")) {
    return text + padding;
  }
  if (numeric && padding[0] === "0" && (text[0] === "-" || text[0] === "+" || text[0] === " ")) {
    return text[0] + padding + text.slice(1);
  }
  return padding + text;
}

function buildFormatStringOutput(memory, formatText, varargsPointer) {
  const args = createVarargsReader(memory, varargsPointer);
  let output = "";
  for (let i = 0; i < formatText.length; i += 1) {
    const char = formatText[i];
    if (char !== "%") {
      output += char;
      continue;
    }
    if (i + 1 >= formatText.length) {
      output += "%";
      break;
    }

    if (formatText[i + 1] === "%") {
      output += "%";
      i += 1;
      continue;
    }

    let cursor = i + 1;
    let flags = "";
    while (cursor < formatText.length && "-+ 0#".includes(formatText[cursor])) {
      flags += formatText[cursor++];
    }

    let width = null;
    if (formatText[cursor] === "*") {
      width = args.int32();
      cursor += 1;
      if (width < 0) {
        flags += "-";
        width = -width;
      }
    } else {
      const widthStart = cursor;
      while (cursor < formatText.length && /[0-9]/.test(formatText[cursor])) {
        cursor += 1;
      }
      if (cursor > widthStart) {
        width = Number(formatText.slice(widthStart, cursor));
      }
    }

    let precision = null;
    if (formatText[cursor] === ".") {
      cursor += 1;
      if (formatText[cursor] === "*") {
        precision = args.int32();
        cursor += 1;
        if (precision < 0) {
          precision = null;
        }
      } else {
        const precisionStart = cursor;
        while (cursor < formatText.length && /[0-9]/.test(formatText[cursor])) {
          cursor += 1;
        }
        precision = cursor === precisionStart ? 0 : Number(formatText.slice(precisionStart, cursor));
      }
    }

    let length = "";
    if (formatText.slice(cursor, cursor + 2) === "hh" || formatText.slice(cursor, cursor + 2) === "ll") {
      length = formatText.slice(cursor, cursor + 2);
      cursor += 2;
    } else if ("hljzt".includes(formatText[cursor] ?? "")) {
      length = formatText[cursor++];
    }

    const conversion = formatText[cursor];
    if (!conversion) {
      throw new WebAssembly.RuntimeError("Incomplete C format conversion");
    }
    i = cursor;
    let formatted;
    let numeric = false;
    if (conversion === "s") {
      if (length) {
        throw new WebAssembly.RuntimeError(`Unsupported C string format length '${length}'`);
      }
      const pointer = args.pointer();
      formatted = precision === null ? readCString(memory, pointer) : readUtf8(memory, pointer, precision);
    } else if (conversion === "c") {
      formatted = String.fromCharCode(args.int32() & 0xff);
    } else if (conversion === "d" || conversion === "i") {
      const value = length === "ll" || length === "j" ? args.int64() : args.int32();
      formatted = String(value);
      if (!formatted.startsWith("-") && (flags.includes("+") || flags.includes(" "))) {
        formatted = (flags.includes("+") ? "+" : " ") + formatted;
      }
      numeric = true;
    } else if ("uoxX".includes(conversion)) {
      const value = length === "ll" || length === "j" ? args.uint64() : args.uint32();
      const radix = conversion === "o" ? 8 : conversion === "u" ? 10 : 16;
      formatted = value.toString(radix);
      if (conversion === "X") {
        formatted = formatted.toUpperCase();
      }
      if (flags.includes("#") && value !== 0 && value !== 0n) {
        formatted = (conversion === "o" ? "0" : conversion === "X" ? "0X" : "0x") + formatted;
      }
      numeric = true;
    } else if ("fFeEgG".includes(conversion)) {
      if (length && length !== "l") {
        throw new WebAssembly.RuntimeError(`Unsupported C floating-point format length '${length}'`);
      }
      const value = args.float64();
      const digits = precision ?? 6;
      if (conversion === "f" || conversion === "F") {
        formatted = value.toFixed(digits);
      } else if (conversion === "e" || conversion === "E") {
        formatted = value.toExponential(digits);
      } else {
        formatted = value.toPrecision(digits === 0 ? 1 : digits);
      }
      if (conversion === conversion.toUpperCase()) {
        formatted = formatted.toUpperCase();
      }
      if (!formatted.startsWith("-") && (flags.includes("+") || flags.includes(" "))) {
        formatted = (flags.includes("+") ? "+" : " ") + formatted;
      }
      numeric = true;
    } else if (conversion === "p") {
      formatted = `0x${args.pointer().toString(16)}`;
      numeric = true;
    } else {
      throw new WebAssembly.RuntimeError(`Unsupported C format conversion '%${conversion}'`);
    }
    output += applyFormatWidth(formatted, width, flags, numeric);
  }
  return output;
}

export function buildRuntimeImports(stdoutChunks, filesystem, layout) {
  if (
    !filesystem ||
    !(filesystem.files instanceof Map) ||
    !(filesystem.directories instanceof Map) ||
    !(filesystem.others instanceof Map) ||
    !(filesystem.symlinks instanceof Map) ||
    !Number.isSafeInteger(filesystem.lastTimestamp) ||
    !Number.isSafeInteger(filesystem.temporaryDirectoryCounter)
  ) {
    throw new TypeError("DynLex runtime requires a filesystem");
  }
  if (!layout || !Number.isSafeInteger(layout.heapBase) || layout.heapBase <= 0 || layout.heapBase % 16 !== 0) {
    throw new TypeError("DynLex runtime requires a valid WebAssembly memory layout");
  }
  const pageSize = 65536;
  const maximumPages = 2048;
  const allocationAlignment = 16;
  const initialPages = Math.max(256, Math.ceil(layout.heapBase / pageSize));
  if (initialPages > maximumPages) {
    throw new WebAssembly.LinkError("DynLex linked memory layout exceeds the runtime memory limit");
  }
  const memory = new WebAssembly.Memory({ initial: initialPages, maximum: maximumPages });
  // One requested-length word per aligned address, allocated in 4 KiB pages.
  // Zero means free; requested+1 also represents malloc(0). Allocation capacity
  // is derived from the same alignment rule used by malloc and realloc.
  const allocationMetadata = [];
  const freeRanges = createFreeRangeIndex();
  let heapPointer = layout.heapBase;
  let randomState = 0x12345678;

  function byteCountValue(value) {
    const count = toNumber(value);
    return Number.isSafeInteger(count) && count >= 0 ? count : null;
  }

  function allocationSizeFor(byteCount) {
    return Math.max(
      allocationAlignment,
      Math.ceil(byteCount / allocationAlignment) * allocationAlignment
    );
  }

  function ensureMemoryForAddress(address) {
    const requiredAddress = toNonNegativeInteger(address);
    if (requiredAddress <= memory.buffer.byteLength) {
      return true;
    }
    const requiredPages = Math.ceil((requiredAddress - memory.buffer.byteLength) / 65536);
    try {
      memory.grow(requiredPages);
      return true;
    } catch {
      return false;
    }
  }


  function allocationRequestAt(pointer) {
    if (pointer < layout.heapBase || pointer >= heapPointer || pointer % allocationAlignment !== 0) return 0;
    const slot = (pointer - layout.heapBase) / allocationAlignment;
    const page = allocationMetadata[slot >>> 10];
    return page === undefined ? 0 : page[slot & 1023];
  }

  function rememberAllocation(pointer, requested) {
    const slot = (pointer - layout.heapBase) / allocationAlignment;
    const pageIndex = slot >>> 10;
    const page = allocationMetadata[pageIndex] ??= new Uint32Array(1024);
    page[slot & 1023] = requested + 1;
  }

  function releaseAllocation(pointer) {
    const address = toNonNegativeInteger(pointer);
    if (address === 0) return;
    const encoded = allocationRequestAt(address);
    if (encoded === 0) throw new WebAssembly.RuntimeError("free received an unknown allocation");
    const slot = (address - layout.heapBase) / allocationAlignment;
    allocationMetadata[slot >>> 10][slot & 1023] = 0;
    freeRanges.release(address, allocationSizeFor(encoded - 1));
  }

  function allocateBytes(byteCount, zeroFill) {
    const count = byteCountValue(byteCount);
    if (count === null) {
      return 0;
    }
    const allocationSize = allocationSizeFor(count);
    let pointer = freeRanges.take(allocationSize);
    if (pointer === 0) {
      pointer = heapPointer;
      const endPointer = pointer + allocationSize;
      if (!Number.isSafeInteger(endPointer) || !ensureMemoryForAddress(endPointer)) {
        return 0;
      }
      heapPointer = endPointer;
    }
    if (zeroFill && count > 0) {
      new Uint8Array(memory.buffer).fill(0, pointer, pointer + count);
    }
    rememberAllocation(pointer, count);
    return pointer;
  }

  const env = {
    __linear_memory: memory,
    abort() {
      throw new WebAssembly.RuntimeError("Program aborted");
    },
    calloc(count, size) {
      const itemCount = byteCountValue(count);
      const itemSize = byteCountValue(size);
      if (itemCount === null || itemSize === null || !Number.isSafeInteger(itemCount * itemSize)) {
        return 0;
      }
      return allocateBytes(itemCount * itemSize, true);
    },
    dynlex_print_i64(value) {
      stdoutChunks.push(String(value));
      return 0;
    },
    dynlex_print_string(pointer, length) {
      stdoutChunks.push(readUtf8(memory, pointer, length));
      return 0;
    },
    ...mathImports,
    fprintf(stream, formatPointer, varargsPointer) {
      const output = buildFormatStringOutput(memory, readCString(memory, formatPointer), varargsPointer);
      const encoded = new TextEncoder().encode(output);
      const temporary = allocateBytes(encoded.length, false);
      if (!temporary) {
        return -1;
      }
      new Uint8Array(memory.buffer).set(encoded, temporary);
      const written = env.fwrite(temporary, 1, encoded.length, stream);
      releaseAllocation(temporary);
      return written;
    },
    free(pointer) {
      releaseAllocation(pointer);
    },
    malloc(size) {
      return allocateBytes(size, false);
    },
    memchr(pointer, value, length) {
      const start = toNonNegativeInteger(pointer);
      const count = toNonNegativeInteger(length);
      const end = start + count;
      if (!Number.isSafeInteger(end) || end > memory.buffer.byteLength) {
        throw new WebAssembly.RuntimeError("memchr range exceeds program memory");
      }
      const bytes = new Uint8Array(memory.buffer);
      const expected = toNonNegativeInteger(value) & 0xff;
      for (let index = start; index < end; index += 1) {
        if (bytes[index] === expected) {
          return index;
        }
      }
      return 0;
    },
    memcpy(destination, source, length) {
      const destinationStart = toNonNegativeInteger(destination);
      const sourceStart = toNonNegativeInteger(source);
      const count = toNonNegativeInteger(length);
      const destinationEnd = destinationStart + count;
      const sourceEnd = sourceStart + count;
      if (
        !Number.isSafeInteger(destinationEnd) ||
        !Number.isSafeInteger(sourceEnd) ||
        destinationEnd > memory.buffer.byteLength ||
        sourceEnd > memory.buffer.byteLength
      ) {
        throw new WebAssembly.RuntimeError("memcpy range exceeds program memory");
      }
      const bytes = new Uint8Array(memory.buffer);
      bytes.set(bytes.subarray(sourceStart, sourceEnd), destinationStart);
      return destinationStart;
    },
    memmove(destination, source, length) {
      const destinationStart = toNonNegativeInteger(destination);
      const sourceStart = toNonNegativeInteger(source);
      const count = toNonNegativeInteger(length);
      const destinationEnd = destinationStart + count;
      const sourceEnd = sourceStart + count;
      if (
        !Number.isSafeInteger(destinationEnd) ||
        !Number.isSafeInteger(sourceEnd) ||
        destinationEnd > memory.buffer.byteLength ||
        sourceEnd > memory.buffer.byteLength
      ) {
        throw new WebAssembly.RuntimeError("memmove range exceeds program memory");
      }
      const bytes = new Uint8Array(memory.buffer);
      bytes.copyWithin(destinationStart, sourceStart, sourceEnd);
      return destinationStart;
    },
    memset(destination, value, length) {
      const destinationStart = toNonNegativeInteger(destination);
      const count = toNonNegativeInteger(length);
      const destinationEnd = destinationStart + count;
      if (!Number.isSafeInteger(destinationEnd) || destinationEnd > memory.buffer.byteLength) {
        throw new WebAssembly.RuntimeError("memset range exceeds program memory");
      }
      new Uint8Array(memory.buffer).fill(
        toNonNegativeInteger(value) & 0xff,
        destinationStart,
        destinationEnd
      );
      return destinationStart;
    },
    printf(formatPointer, varargsPointer) {
      const output = buildFormatStringOutput(memory, readCString(memory, formatPointer), varargsPointer);
      stdoutChunks.push(output);
      return new TextEncoder().encode(output).length;
    },
    puts(pointer) {
      stdoutChunks.push(readCString(memory, pointer) + "\n");
      return 0;
    },
    rand() {
      randomState = (1103515245 * randomState + 12345) & 0x7fffffff;
      return randomState;
    },
    realloc(pointer, size) {
      const source = toNonNegativeInteger(pointer);
      const requested = byteCountValue(size);
      if (requested === null) {
        return 0;
      }
      if (source === 0) {
        return allocateBytes(requested, false);
      }
      const encoded = allocationRequestAt(source);
      if (encoded === 0) {
        throw new WebAssembly.RuntimeError("realloc received an unknown allocation");
      }
      if (requested === 0) {
        releaseAllocation(source);
        return 0;
      }
      const sourceRequested = encoded - 1;
      const sourceSize = allocationSizeFor(sourceRequested);
      const resizedAllocationSize = allocationSizeFor(requested);
      if (resizedAllocationSize <= sourceSize) {
        if (resizedAllocationSize < sourceSize) {
          freeRanges.release(source + resizedAllocationSize, sourceSize - resizedAllocationSize);
        }
        rememberAllocation(source, requested);
        return source;
      }
      const replacement = allocateBytes(requested, false);
      if (!replacement) {
        return 0;
      }
      const copied = Math.min(sourceRequested, requested);
      new Uint8Array(memory.buffer).copyWithin(replacement, source, source + copied);
      releaseAllocation(source);
      return replacement;
    },
    snprintf(bufferPointer, bufferSize, formatPointer, varargsPointer) {
      const output = buildFormatStringOutput(memory, readCString(memory, formatPointer), varargsPointer);
      writeCString(memory, bufferPointer, output, toNonNegativeInteger(bufferSize));
      return new TextEncoder().encode(output).length;
    },
    srand(seed) {
      randomState = toNonNegativeInteger(seed) || 1;
    },
    strlen(pointer) {
      const bytes = new Uint8Array(memory.buffer);
      let end = toNonNegativeInteger(pointer);
      const start = end;
      while (end < bytes.length && bytes[end] !== 0) {
        end += 1;
      }
      return end - start;
    },
    time() {
      return BigInt(Math.floor(Date.now() / 1000));
    },
    ...createWideIntegerImports(memory),
    ...createFileImports(memory, filesystem),
    ...createHostImports(memory)
  };

  return { env };
}
