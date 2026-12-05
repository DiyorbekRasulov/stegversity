// drives the built page in headless chrome the way a visitor would, and
// fails on the first thing that does not work
//
// usage: node scripts/e2e.mjs ../build/web [screenshot folder]
//
// chrome comes from CHROME, or the usual install paths, playwright-core
// does not download a browser of its own

import { createServer } from "node:http";
import { existsSync, mkdirSync, readFileSync } from "node:fs";
import { extname, join, normalize, resolve } from "node:path";
import { chromium } from "playwright-core";

const root = resolve(process.argv[2] ?? "../build/web");
const shots = process.argv[3] ? resolve(process.argv[3]) : null;

const TYPES = {
    ".html": "text/html", ".js": "text/javascript", ".css": "text/css", ".wasm": "application/wasm",
    ".svg": "image/svg+xml", ".bmp": "image/bmp", ".png": "image/png",
};

function findChrome() {
    const candidates = [process.env.CHROME, "/usr/bin/google-chrome", "/usr/bin/chromium", "/usr/bin/chromium-browser",
        "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"];
    const found = candidates.find((path) => path && existsSync(path));
    if (!found) {
        console.error("error: no chrome found, set CHROME to a chrome or chromium binary");
        process.exit(1);
    }
    return found;
}

// a static server for the build folder, nothing outside it is served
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
const url = `http://127.0.0.1:${server.address().port}/`;

const browser = await chromium.launch({ executablePath: findChrome() });
let failures = 0;

function check(name, ok, detail = "") {
    console.log(`${ok ? "ok  " : "FAIL"}  ${name}${ok || !detail ? "" : ": " + detail}`);
    if (!ok) {
        failures++;
    }
}

async function openPage(width = 1280) {
    const page = await browser.newPage({ viewport: { width, height: 900 } });
    const problems = [];
    page.on("dialog", (dialog) => {
        problems.push("dialog: " + dialog.message());
        void dialog.dismiss();
    });
    page.on("console", (msg) => {
        if (msg.type() === "error") {
            problems.push("console: " + msg.text());
        }
    });
    page.on("pageerror", (error) => problems.push("page error: " + error.message));
    // anything the page tries to fetch from another origin is a broken promise on the page
    page.on("request", (request) => {
        if (!request.url().startsWith(url) && !request.url().startsWith("blob:") && !request.url().startsWith("data:")) {
            problems.push("outside request: " + request.url());
        }
    });
    await page.goto(url);
    await page.waitForFunction(() => document.getElementById("engine-state")?.textContent === "");
    return { page, problems };
}

async function hideMessage(page, message) {
    await page.click("#try-sample");
    await page.waitForFunction(() => !document.getElementById("capacity").hidden);
    await page.fill("#secret-text", message);
    await page.click("#encode");
    await page.waitForSelector("#hide-result:not([hidden])");
}

try {
    // the 30 second first run, sample photo, the prefilled message, one click
    {
        const { page, problems } = await openPage();
        const start = Date.now();
        await page.click("#try-sample");
        await page.waitForFunction(() => !document.getElementById("encode").disabled);
        await page.click("#encode");
        await page.waitForSelector("#hide-result:not([hidden])");
        const seconds = (Date.now() - start) / 1000;
        check("sample photo to encoded image and change map", true);
        const loaded = await page.evaluate(() =>
            ["view-original", "view-encoded", "view-map"].every((id) => document.getElementById(id).naturalWidth > 0));
        check("before, after and change map all render", loaded);
        const stats = await page.textContent("#hide-stats");
        check("stats show bytes changed and a largest change of 1", /Bytes changed/.test(stats) && /1 out of 255/.test(stats), stats);
        const href = await page.getAttribute("#download", "href");
        check("download link is a local blob", href?.startsWith("blob:"), href);
        check(`first run took ${seconds.toFixed(1)} s of machine time`, seconds < 10);

        await page.click("#to-reveal");
        await page.waitForSelector("#reveal-result:not([hidden])");
        const text = await page.textContent("#decoded-text");
        check("reveal gives the sample message back", text === "Meet at the north gate at noon. Bring the blue folder.", text);

        await page.click("#tab-detect");
        await page.click("#tab-hide");
        await page.click("#to-detect");
        await page.waitForSelector("#detect-result:not([hidden])");
        check("detector catches the plain image just made",
            (await page.getAttribute("#verdict", "data-caught")) === "true");

        check("no console errors, dialogs or outside requests", problems.length === 0, problems.join("; "));

        // the policy is there and enforced, an inline script added now must not run
        const policy = await page.getAttribute("meta[http-equiv=Content-Security-Policy]", "content");
        const ran = await page.evaluate(() => {
            const script = document.createElement("script");
            script.textContent = "window.__inlineRan = true";
            document.body.append(script);
            return Boolean((window).__inlineRan);
        });
        check("content security policy is set and blocks inline script", Boolean(policy) && !ran, policy ?? "missing");
        await page.close();
    }

    // a hidden message is attacker controlled, it must come back as text
    {
        const { page, problems } = await openPage();
        const attack = `<img src=x onerror=alert(1)><script>alert(2)</script>`;
        await hideMessage(page, attack);
        await page.click("#to-reveal");
        await page.waitForSelector("#reveal-result:not([hidden])");
        const shown = await page.textContent("#decoded-text");
        const elements = await page.evaluate(() => document.getElementById("decoded-text").children.length);
        await page.waitForTimeout(300);
        check("xss: decoded markup is shown as text", shown === attack && elements === 0, shown);
        check("xss: nothing ran", problems.length === 0, problems.join("; "));
        await page.close();
    }

    // a stored file name with a control character must not be used for the download
    {
        const { page, problems } = await openPage();
        await page.click("#try-sample");
        await page.waitForFunction(() => !document.getElementById("capacity").hidden);
        await page.check("#kind-file");
        await page.setInputFiles("#secret-input", { name: "bad\u0001name.txt", mimeType: "text/plain", buffer: Buffer.from("payload") });
        await page.waitForFunction(() => !document.getElementById("encode").disabled);
        await page.click("#encode");
        await page.waitForSelector("#hide-result:not([hidden])");
        await page.click("#to-reveal");
        await page.waitForSelector("#reveal-result:not([hidden])");
        const name = await page.getAttribute("#decoded-file", "download");
        check("unsafe stored file name is replaced", name === "hidden.bin", name);

        // and a normal one is kept
        await page.click("#tab-hide");
        await page.setInputFiles("#secret-input", { name: "notes.txt", mimeType: "text/plain", buffer: Buffer.from("payload") });
        await page.waitForFunction(() => document.getElementById("secret-note").textContent.startsWith("notes.txt"));
        await page.click("#encode");
        await page.waitForSelector("#hide-result:not([hidden])");
        await page.click("#to-reveal");
        await page.waitForFunction(() => document.getElementById("decoded-file").download === "notes.txt");
        check("safe stored file name is kept", true);
        check("no console errors in the file round trip", problems.length === 0, problems.join("; "));
        await page.close();
    }

    // over capacity is refused before encoding, and a non image is explained
    {
        const { page } = await openPage();
        await page.click("#try-sample");
        await page.waitForFunction(() => !document.getElementById("capacity").hidden);
        await page.fill("#secret-text", "x".repeat(30000));
        const over = await page.getAttribute("#capacity", "data-over");
        const disabled = await page.isDisabled("#encode");
        const text = await page.textContent("#capacity-text");
        check("over capacity disables encode and says by how much", over === "true" && disabled && /too many/.test(text), text);

        await page.setInputFiles("#carrier-input", { name: "notes.txt", mimeType: "text/plain", buffer: Buffer.from("not an image") });
        await page.waitForFunction(() => document.getElementById("hide-message").dataset.tone === "error");
        const message = await page.textContent("#hide-message");
        check("a text file as carrier gets a plain error", /24 bit uncompressed BMP/.test(message), message);
        await page.close();
    }

    // the detect examples tell the whole story, two caught, two not
    {
        const { page, problems } = await openPage();
        await page.click("#tab-detect");
        const expected = { clean: "false", plain: "true", keyed: "true", matched: "false" };
        for (const [name, caught] of Object.entries(expected)) {
            await page.click(`[data-example=${name}]`);
            await page.waitForFunction((n) =>
                document.getElementById("detect-message").textContent.includes(`the ${n} example`), name);
            const got = await page.getAttribute("#verdict", "data-caught");
            check(`detect example ${name}: caught is ${caught}`, got === caught, got);
        }
        const chart = await page.locator("#scan-chart svg polyline").count();
        check("the prefix scan chart draws a line", chart === 1);
        check("no console errors on the detect tab", problems.length === 0, problems.join("; "));
        await page.close();
    }

    // keyboard: the tabs move with the arrow keys
    {
        const { page } = await openPage();
        await page.focus("#tab-hide");
        await page.keyboard.press("ArrowRight");
        const selected = await page.getAttribute("#tab-reveal", "aria-selected");
        const focused = await page.evaluate(() => document.activeElement?.id);
        check("arrow keys move between tabs", selected === "true" && focused === "tab-reveal", `${selected} ${focused}`);
        await page.close();
    }

    // nothing overflows sideways at phone width, and screenshots for review
    for (const width of [375, 768, 1440]) {
        const { page } = await openPage(width);
        await hideMessage(page, "Meet at the north gate at noon.");
        const overflow = await page.evaluate(() => document.documentElement.scrollWidth - window.innerWidth);
        check(`no sideways scrolling at ${width} px`, overflow <= 0, `${overflow} px too wide`);
        if (shots) {
            mkdirSync(shots, { recursive: true });
            await page.evaluate(() => window.scrollTo(0, 0));
            await page.screenshot({ path: join(shots, `hide-${width}.png`), fullPage: true });
            await page.click("#tab-detect");
            await page.click("[data-example=keyed]");
            await page.waitForSelector("#detect-result:not([hidden])");
            await page.screenshot({ path: join(shots, `detect-${width}.png`), fullPage: true });
        }
        await page.close();
    }
} finally {
    await browser.close();
    server.close();
}

if (failures > 0) {
    console.error(`${failures} browser check${failures === 1 ? "" : "s"} failed`);
    process.exit(1);
}
console.log("all browser checks passed");
