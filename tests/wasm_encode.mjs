// encodes with the webassembly build so wasm_check.sh can compare it with the native binary
//
// usage: node tests/wasm_encode.mjs web/public/engine/steg.js carrier.bmp out.bmp text "message"
//        node tests/wasm_encode.mjs web/public/engine/steg.js carrier.bmp out.bmp file path name

import { readFileSync, writeFileSync } from "node:fs";
import { resolve } from "node:path";
import { pathToFileURL } from "node:url";

const [glue, carrierPath, outPath, kind, value, name] = process.argv.slice(2);
const { default: createSteg } = await import(pathToFileURL(resolve(glue)).href);
const steg = await createSteg();

const carrier = readFileSync(carrierPath);
const payload = kind === "file" ? readFileSync(value) : Buffer.from(value, "utf8");
const storedName = kind === "file" ? name : "";

const copy = (bytes) => {
    const ptr = steg._malloc(Math.max(bytes.length, 1));
    steg.HEAPU8.set(bytes, ptr);
    return ptr;
};
const nameSize = steg.lengthBytesUTF8(storedName) + 1;
const namePtr = steg._malloc(nameSize);
steg.stringToUTF8(storedName, namePtr, nameSize);

const status = steg._wasm_encode(copy(carrier), carrier.length, copy(payload), payload.length,
                                 kind === "file" ? 1 : 0, namePtr);
if (status !== 0) {
    console.error("wasm encode failed with status " + status);
    process.exit(status);
}
const out = steg._wasm_result();
writeFileSync(outPath, steg.HEAPU8.slice(out, out + steg._wasm_result_size()));
