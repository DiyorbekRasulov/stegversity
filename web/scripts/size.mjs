// fails when the page's javascript, gzipped, goes over the budget, the
// wasm is left out, it is the engine and is loaded after first paint
//
// usage: node scripts/size.mjs ../build/web

import { readdirSync, readFileSync, statSync } from "node:fs";
import { join, resolve } from "node:path";
import { gzipSync } from "node:zlib";

const BUDGET = 60 * 1024;
const root = resolve(process.argv[2] ?? "../build/web");

function scripts(dir) {
    return readdirSync(dir).flatMap((name) => {
        const path = join(dir, name);
        if (statSync(path).isDirectory()) {
            return scripts(path);
        }
        return name.endsWith(".js") ? [path] : [];
    });
}

let total = 0;
for (const path of scripts(root)) {
    const size = gzipSync(readFileSync(path), { level: 9 }).length;
    total += size;
    console.log(`${(size / 1024).toFixed(1).padStart(6)} kb  ${path.slice(root.length + 1)}`);
}
console.log(`${(total / 1024).toFixed(1).padStart(6)} kb  total gzipped javascript, budget ${BUDGET / 1024} kb`);
if (total > BUDGET) {
    console.error("over the javascript budget");
    process.exit(1);
}
