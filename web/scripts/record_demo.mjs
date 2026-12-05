// records docs/demo.gif from the built page: the sample photo, the
// change map up close, then the detector catching one example and
// missing another, every click is scripted so the gif can be remade
//
// usage: node scripts/record_demo.mjs ../build/web ../docs/demo.gif
// needs chrome (or CHROME) and ffmpeg

import { execFileSync } from "node:child_process";
import { createServer } from "node:http";
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { extname, join, normalize, resolve } from "node:path";
import { chromium } from "playwright-core";

const root = resolve(process.argv[2] ?? "../build/web");
const out = resolve(process.argv[3] ?? "../docs/demo.gif");
const TYPES = { ".html": "text/html", ".js": "text/javascript", ".css": "text/css", ".wasm": "application/wasm",
    ".svg": "image/svg+xml", ".bmp": "image/bmp" };

const server = createServer((req, res) => {
    const path = normalize(decodeURIComponent(new URL(req.url, "http://x").pathname)).replace(/^(\.\.[/\\])+/, "");
    const file = join(root, path.endsWith("/") ? path + "index.html" : path);
    if (!file.startsWith(root) || !existsSync(file)) {
        res.writeHead(404).end();
        return;
    }
    res.writeHead(200, { "content-type": TYPES[extname(file)] ?? "application/octet-stream" });
    res.end(readFileSync(file));
});
await new Promise((done) => server.listen(0, "127.0.0.1", done));

const chrome = [process.env.CHROME, "/usr/bin/google-chrome", "/usr/bin/chromium"].find((p) => p && existsSync(p));
const browser = await chromium.launch({ executablePath: chrome });
const page = await browser.newPage({ viewport: { width: 1280, height: 760 } });
const frames = mkdtempSync(join(tmpdir(), "demo-"));
const list = [];

// one still per step, held for the given seconds
async function still(seconds) {
    const name = join(frames, `${String(list.length).padStart(3, "0")}.png`);
    await page.waitForTimeout(400);
    await page.screenshot({ path: name });
    list.push(`file '${name}'\nduration ${seconds}`);
}

async function showTop(selector) {
    await page.evaluate((s) => document.querySelector(s).scrollIntoView({ block: "start" }), selector);
}

try {
    await page.goto(`http://127.0.0.1:${server.address().port}/`);
    await page.waitForFunction(() => document.getElementById("engine-state")?.textContent === "");
    await still(2.5);

    await page.click("#try-sample");
    await page.waitForFunction(() => !document.getElementById("encode").disabled);
    await showTop("#tool");
    await still(2.5);

    await page.click("#encode");
    await page.waitForSelector("#hide-result:not([hidden])");
    await showTop("#hide-result");
    await still(3);

    await page.click("label[for=zoom-16]");
    await still(3);

    await page.click("#tab-detect");
    await page.click("[data-example=keyed]");
    await page.waitForSelector("#detect-result:not([hidden])");
    await showTop("#panel-detect");
    await still(3.5);

    await page.click("[data-example=matched]");
    await page.waitForFunction(() => document.getElementById("verdict").dataset.caught === "false");
    await still(4);
} finally {
    await browser.close();
    server.close();
}

// the concat format wants the last file listed twice for its duration to count
const concat = join(frames, "frames.txt");
writeFileSync(concat, list.join("\n") + `\nfile '${join(frames, String(list.length - 1).padStart(3, "0") + ".png")}'\n`);
execFileSync("ffmpeg", ["-y", "-loglevel", "error", "-f", "concat", "-safe", "0", "-i", concat,
    "-vf", "fps=10,split[a][b];[a]palettegen=max_colors=128[p];[b][p]paletteuse=dither=bayer:bayer_scale=4",
    "-loop", "0", out], { stdio: "inherit" });
rmSync(frames, { recursive: true });
console.log(`wrote ${out}`);
