// times encode in the webassembly build under node, so docs/BENCHMARKS.md
// can compare it with the native encode column from make bench
//
// the same shape of work as bench.c, a 4000 by 3000 bmp of pseudo random
// pixels and a payload of half the plain capacity, median of 20 calls
//
// usage: node bench/wasm_bench.mjs web/public/engine/steg.js

import { resolve } from "node:path";
import { pathToFileURL } from "node:url";

const RUNS = 20;
const WIDTH = 4000;
const HEIGHT = 3000;

const { default: createSteg } = await import(pathToFileURL(resolve(process.argv[2])).href);
const steg = await createSteg();

let state = 1n;
function nextByte() {
    // xorshift64, the same generator bench.c uses, though not seeded the same way
    state ^= (state << 13n) & 0xffffffffffffffffn;
    state ^= state >> 7n;
    state ^= (state << 17n) & 0xffffffffffffffffn;
    return Number(state & 0xffn);
}

const stride = (WIDTH * 3 + 3) & ~3;
const bmp = new Uint8Array(54 + stride * HEIGHT);
const view = new DataView(bmp.buffer);
bmp[0] = 0x42;
bmp[1] = 0x4d;
view.setUint32(2, bmp.length, true);
view.setUint32(10, 54, true);
view.setUint32(14, 40, true);
view.setInt32(18, WIDTH, true);
view.setInt32(22, HEIGHT, true);
view.setUint16(26, 1, true);
view.setUint16(28, 24, true);
for (let row = 0; row < HEIGHT; row++) {
    for (let i = 0; i < WIDTH * 3; i++) {
        bmp[54 + row * stride + i] = nextByte();
    }
}

const carrier = steg._malloc(bmp.length);
steg.HEAPU8.set(bmp, carrier);
if (steg._wasm_capacity(carrier, bmp.length, 0) !== 0) {
    throw new Error("capacity failed");
}
const size = Math.floor(steg._wasm_capacity_result() / 2);
const payload = steg._malloc(size);
for (let i = 0; i < size; i++) {
    steg.HEAPU8[payload + i] = nextByte();
}
const name = steg._malloc(1);
steg.HEAPU8[name] = 0;

const times = [];
for (let run = 0; run < RUNS; run++) {
    const start = performance.now();
    if (steg._wasm_encode(carrier, bmp.length, payload, size, 1, name) !== 0) {
        throw new Error("encode failed");
    }
    times.push(performance.now() - start);
}
times.sort((a, b) => a - b);
const median = (times[RUNS / 2 - 1] + times[RUNS / 2]) / 2;
console.log(`wasm encode, 12 MP, ${(size / 1e6).toFixed(1)} MB payload: ${median.toFixed(1)} ms, median of ${RUNS}`);
