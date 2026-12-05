// wires the page to the engine, every byte stays in the browser
//
// anything that came out of an image, a decoded message, a stored file
// name, is set with textContent or as a download name the engine has
// checked, never parsed as html

import "./style.css";
import { scanChart } from "./chart";
import { Engine, EngineError, type DetectResult } from "./engine";
import { explain, type Action } from "./messages";

// the same cap the cli reads files with, checked before the bytes go near wasm
const MAX_FILE = 64 * 1024 * 1024;
const SAMPLE_MESSAGE = "Meet at the north gate at noon. Bring the blue folder.";

interface Picture {
    bytes: Uint8Array;
    name: string;
}

let carrier: Picture | null = null;
let encoded: Picture | null = null;
let secretFile: Picture | null = null;
let revealSource: Picture | null = null;
let carrierCapacity = 0;
let urls: string[] = [];

function $<T extends HTMLElement = HTMLElement>(id: string): T {
    const node = document.getElementById(id);
    if (!node) {
        throw new Error("missing #" + id);
    }
    return node as T;
}

const numbers = new Intl.NumberFormat("en");
const fmt = (n: number) => numbers.format(n);

// cut off rather than rounded, the same way the cli prints percentages
const percent = (part: number, whole: number) =>
    whole > 0 ? (Math.floor((10000 * part) / whole) / 100).toFixed(2) + "%" : "0%";

// the engine loads after first paint, anything that needs it waits on this
let enginePromise: Promise<Engine> | null = null;

function engine(): Promise<Engine> {
    if (!enginePromise) {
        enginePromise = Engine.load();
        enginePromise.then(
            () => { $("engine-state").textContent = ""; },
            () => { $("engine-state").textContent = "The engine failed to load. Reload the page to try again."; },
        );
    }
    return enginePromise;
}

function isPng(bytes: Uint8Array): boolean {
    return bytes.length >= 8 && bytes[0] === 0x89 && bytes[1] === 0x50 && bytes[2] === 0x4e && bytes[3] === 0x47;
}

function objectUrl(bytes: Uint8Array, type: string): string {
    const url = URL.createObjectURL(new Blob([bytes as BlobPart], { type }));
    urls.push(url);
    return url;
}

function imageUrl(bytes: Uint8Array): string {
    return objectUrl(bytes, isPng(bytes) ? "image/png" : "image/bmp");
}

function releaseUrls(): void {
    for (const url of urls) {
        URL.revokeObjectURL(url);
    }
    urls = [];
}

function say(id: string, text: string, tone: "info" | "error" | "ok" = "info"): void {
    const node = $(id);
    node.textContent = text;
    node.dataset.tone = tone;
}

function failure(action: Action, error: unknown): string {
    if (error instanceof EngineError) {
        return explain(action, error.status);
    }
    return "The engine is not available. Reload the page to try again.";
}

async function readFile(file: File, messageId: string): Promise<Uint8Array | null> {
    if (file.size > MAX_FILE) {
        say(messageId, `${file.name} is over 64 MB. Pick something smaller.`, "error");
        return null;
    }
    return new Uint8Array(await file.arrayBuffer());
}

// ----- tabs -----

const TABS = ["hide", "reveal", "detect"] as const;
type Tab = (typeof TABS)[number];

function selectTab(tab: Tab, focus = false): void {
    for (const name of TABS) {
        const button = $(`tab-${name}`);
        const selected = name === tab;
        button.setAttribute("aria-selected", String(selected));
        button.tabIndex = selected ? 0 : -1;
        $(`panel-${name}`).hidden = !selected;
        if (selected && focus) {
            button.focus();
        }
    }
}

function setupTabs(): void {
    TABS.forEach((name, index) => {
        const button = $(`tab-${name}`);
        button.addEventListener("click", () => selectTab(name));
        button.addEventListener("keydown", (event) => {
            const moves: Record<string, number> = {
                ArrowRight: index + 1, ArrowLeft: index - 1, Home: 0, End: TABS.length - 1,
            };
            const next = moves[event.key];
            if (next === undefined) {
                return;
            }
            event.preventDefault();
            selectTab(TABS[(next + TABS.length) % TABS.length] ?? "hide", true);
        });
    });
}

// ----- drop zones -----

function setupDrop(dropId: string, inputId: string, onFile: (file: File) => void): void {
    const zone = $(dropId);
    const input = $<HTMLInputElement>(inputId);
    input.addEventListener("change", () => {
        const file = input.files?.[0];
        if (file) {
            onFile(file);
        }
        // so choosing the same file again still fires change
        input.value = "";
    });
    zone.addEventListener("dragover", (event) => {
        event.preventDefault();
        zone.classList.add("dragging");
    });
    zone.addEventListener("dragleave", () => zone.classList.remove("dragging"));
    zone.addEventListener("drop", (event) => {
        event.preventDefault();
        zone.classList.remove("dragging");
        const file = event.dataTransfer?.files[0];
        if (file) {
            onFile(file);
        }
    });
}

// ----- hide -----

function hidingFile(): boolean {
    return $<HTMLInputElement>("kind-file").checked;
}

function payloadName(): string {
    return hidingFile() && secretFile ? secretFile.name : "";
}

function payloadSize(): number {
    if (hidingFile()) {
        return secretFile ? secretFile.bytes.length : 0;
    }
    return new TextEncoder().encode($<HTMLTextAreaElement>("secret-text").value).length;
}

async function refreshCapacity(): Promise<void> {
    $("text-group").hidden = hidingFile();
    $("secret-drop").hidden = !hidingFile();
    if (!carrier) {
        $("capacity").hidden = true;
        $<HTMLButtonElement>("encode").disabled = true;
        return;
    }
    try {
        carrierCapacity = (await engine()).capacity(carrier.bytes, payloadName());
    } catch (error) {
        say("hide-message", failure("carrier", error), "error");
        return;
    }
    updateCapacityBar();
}

// runs on every keystroke, so it only does arithmetic, the capacity itself only changes with the carrier or file name
function updateCapacityBar(): void {
    if (!carrier) {
        return;
    }
    const used = payloadSize();
    const over = used > carrierCapacity;
    const fill = carrierCapacity > 0 ? Math.min(1, used / carrierCapacity) : 1;
    $("capacity").hidden = false;
    $("capacity").dataset.over = String(over);
    $("capacity-fill").style.width = `${(fill * 100).toFixed(1)}%`;
    $("capacity-text").textContent = over
        ? `${fmt(used)} bytes is ${fmt(used - carrierCapacity)} too many. This image holds ${fmt(carrierCapacity)}.`
        : `${fmt(used)} of ${fmt(carrierCapacity)} bytes used`;
    const empty = used === 0;
    $<HTMLButtonElement>("encode").disabled = over || empty;
}

async function setCarrier(picture: Picture): Promise<void> {
    say("hide-message", "");
    let room: number;
    try {
        room = (await engine()).capacity(picture.bytes, "");
    } catch (error) {
        say("hide-message", failure("carrier", error), "error");
        return;
    }
    releaseUrls();
    carrier = picture;
    encoded = null;
    $("hide-result").hidden = true;
    $("use-encoded").hidden = true;
    $("carrier-note").textContent = `${picture.name}, room for about ${fmt(room)} bytes`;
    $("carrier-drop").classList.add("loaded");
    await refreshCapacity();
}

async function setSecretFile(file: File): Promise<void> {
    const bytes = await readFile(file, "hide-message");
    if (!bytes) {
        return;
    }
    secretFile = { bytes, name: file.name };
    $("secret-note").textContent = `${file.name}, ${fmt(bytes.length)} bytes`;
    $("secret-drop").classList.add("loaded");
    await refreshCapacity();
}

async function encodeNow(): Promise<void> {
    if (!carrier) {
        return;
    }
    const isFile = hidingFile();
    const payload = isFile
        ? secretFile?.bytes ?? new Uint8Array()
        : new TextEncoder().encode($<HTMLTextAreaElement>("secret-text").value);

    let out: Uint8Array;
    let diff;
    try {
        const e = await engine();
        out = e.encode(carrier.bytes, payload, payloadName(), isFile);
        diff = e.diff(carrier.bytes, out);
    } catch (error) {
        say("hide-message", failure("encode", error), "error");
        return;
    }

    releaseUrls();
    const ext = isPng(out) ? "png" : "bmp";
    encoded = { bytes: out, name: `secret.${ext}` };
    $<HTMLImageElement>("view-original").src = imageUrl(carrier.bytes);
    $<HTMLImageElement>("view-encoded").src = imageUrl(out);
    $<HTMLImageElement>("view-map").src = imageUrl(diff.map);
    const download = $<HTMLAnchorElement>("download");
    download.href = imageUrl(out);
    download.download = encoded.name;

    const s = diff.stats;
    renderStats($("hide-stats"), [
        ["Hidden", `${fmt(payload.length)} bytes`],
        ["Bits written", fmt(s.bitsWritten)],
        ["Bytes changed", `${fmt(s.bytesChanged)} of ${fmt(s.pixelBytes)} (${percent(s.bytesChanged, s.pixelBytes)})`],
        ["Largest change", `${s.maxDelta} out of 255`],
    ]);
    $("hide-explain").textContent =
        `Only about half the bits written change anything, because a low bit already has the right value half the `
        + `time. The data starts at the first byte of the pixel array${ext === "bmp" ? ", which in a BMP is the bottom row" : ""}, `
        + `fills it in order and stops dead, which is the edge the detector looks for. Zoom to 16× to see the changed `
        + `bytes along the ${ext === "bmp" ? "bottom" : "top"} edge.`;
    $("hide-result").hidden = false;
    $("use-encoded").hidden = false;
    say("hide-message", `Hidden. The image below is ready to download.`, "ok");
    $("hide-result").scrollIntoView({ behavior: "smooth", block: "start" });
}

function renderStats(list: HTMLElement, rows: [string, string][]): void {
    list.replaceChildren();
    for (const [term, value] of rows) {
        const pair = document.createElement("div");
        const dt = document.createElement("dt");
        dt.textContent = term;
        const dd = document.createElement("dd");
        dd.textContent = value;
        pair.append(dt, dd);
        list.append(pair);
    }
}

// at any zoom past fit, every frame scrolls together so the same pixels stay side by side
function setupZoom(): void {
    const viewer = $("viewer");
    const frames = Array.from(viewer.querySelectorAll<HTMLElement>(".frame"));
    let syncing = false;
    for (const frame of frames) {
        frame.addEventListener("scroll", () => {
            if (syncing) {
                return;
            }
            syncing = true;
            for (const other of frames) {
                if (other !== frame) {
                    other.scrollLeft = frame.scrollLeft;
                    other.scrollTop = frame.scrollTop;
                }
            }
            syncing = false;
        });
    }
    for (const input of document.querySelectorAll<HTMLInputElement>("input[name=zoom]")) {
        input.addEventListener("change", () => {
            const zoom = Number(input.value);
            viewer.dataset.zoomed = String(zoom > 1);
            for (const img of viewer.querySelectorAll<HTMLImageElement>("img")) {
                img.style.width = zoom > 1 ? `${img.naturalWidth * zoom}px` : "";
            }
            // a bmp stores its bottom row first, so that is where the data starts
            const first = frames[0];
            if (first && zoom > 1) {
                first.scrollLeft = 0;
                first.scrollTop = encoded && !isPng(encoded.bytes) ? first.scrollHeight : 0;
            }
        });
    }
}

// ----- reveal -----

function setRevealSource(picture: Picture): void {
    revealSource = picture;
    $("reveal-note").textContent = picture.name;
    $("reveal-drop").classList.add("loaded");
    $<HTMLButtonElement>("decode").disabled = false;
    $("reveal-result").hidden = true;
    say("reveal-message", "");
}

async function decodeNow(): Promise<void> {
    if (!revealSource) {
        return;
    }
    const text = $("decoded-text");
    const link = $<HTMLAnchorElement>("decoded-file");
    $("reveal-result").hidden = true;
    let found;
    try {
        found = (await engine()).decode(revealSource.bytes);
    } catch (error) {
        say("reveal-message", failure("decode", error), "error");
        return;
    }
    if (found.kind === "text") {
        text.textContent = new TextDecoder().decode(found.bytes);
        text.hidden = false;
        link.hidden = true;
        $("reveal-heading").textContent = "Hidden message";
        say("reveal-message", `Found a ${fmt(found.bytes.length)} byte message.`, "ok");
    } else {
        // a name the engine refuses, ../evil or one with a slash or control character, is never used
        const name = found.name ?? "hidden.bin";
        link.href = objectUrl(found.bytes, "application/octet-stream");
        link.download = name;
        link.textContent = `Download ${name}`;
        link.hidden = false;
        text.hidden = true;
        $("reveal-heading").textContent = "Hidden file";
        say("reveal-message", found.name === null
            ? `Found a ${fmt(found.bytes.length)} byte file. Its stored name was not safe to use, so it is saved as hidden.bin.`
            : `Found a ${fmt(found.bytes.length)} byte file.`, "ok");
    }
    $("reveal-result").hidden = false;
}

// ----- detect -----

const EXAMPLES: Record<string, string> = {
    clean: "Nothing is hidden here and nothing fires. On the 300 test photos the tests together still flag 8.7% of "
        + "clean images, so any single answer is evidence, not proof.",
    plain: "The plain encoder starts with a readable header, so the signature gives it away at once. Even without "
        + "it, the scan sees low bits that look random across the whole image, and RS estimates a high rate.",
    keyed: "Encryption removes the header and scattering removes the edge, so the signature and the scan see "
        + "nothing. RS still fires: replacing low bits disturbs how smoothly neighbouring pixels change, wherever "
        + "the bits land.",
    matched: "The same encryption, but each changed byte steps up or down by one instead of having its low bit set. "
        + "RS reads it like a clean photo. On 300 photos at this fill, RS did no better than chance (AUC 0.50).",
};

async function detectNow(picture: Picture, story: string | null): Promise<void> {
    let result: DetectResult;
    let e: Engine;
    try {
        e = await engine();
        result = e.detect(picture.bytes);
    } catch (error) {
        say("detect-message", failure("detect", error), "error");
        $("detect-result").hidden = true;
        return;
    }
    say("detect-message", `Ran every test on ${picture.name}.`);
    renderDetect(result, e, story);
}

function renderDetect(r: DetectResult, e: Engine, story: string | null): void {
    const t = e.thresholds;
    const rows: { name: string; value: string; rule: string; fires: boolean }[] = [
        {
            name: "Signature",
            value: r.signature === "header" ? `a valid header, ${fmt(r.hiddenBytes)} bytes hidden`
                : r.signature === "magic" ? "the magic number, but the header is damaged" : "none",
            rule: "this tool's header is in the low bits",
            fires: r.signature === "header",
        },
        {
            name: "Chi-square",
            value: r.chiP < 0 ? "not enough data" : `p = ${r.chiP.toFixed(3)}`,
            rule: `p is at least ${t.chi}`,
            fires: r.chiP >= t.chi,
        },
        {
            name: "Prefix scan",
            value: `embedded-looking for the first ${Math.round(r.scanFraction * 100)}%, about ${fmt(r.scanBytes)} bytes`,
            rule: `it runs past ${Math.round(t.scanFraction * 100)}% of the image`,
            fires: r.scanFraction > t.scanFraction,
        },
        {
            name: "RS analysis",
            value: r.rsRate === null ? "not enough data" : `estimated rate ${r.rsRate.toFixed(3)}`,
            rule: `the rate is above ${t.rs}`,
            fires: r.rsRate !== null && r.rsRate > t.rs,
        },
    ];

    const body = $("detect-rows");
    body.replaceChildren();
    for (const row of rows) {
        const tr = document.createElement("tr");
        tr.dataset.fires = String(row.fires);
        const th = document.createElement("th");
        th.scope = "row";
        th.textContent = row.name;
        const value = document.createElement("td");
        const badge = document.createElement("span");
        badge.className = "badge";
        badge.textContent = row.fires ? "flags it" : "passes";
        value.append(badge, " ", row.value);
        const rule = document.createElement("td");
        rule.className = "rule";
        rule.textContent = row.rule;
        tr.append(th, value, rule);
        body.append(tr);
    }

    const caught = r.reason !== "none";
    $("verdict").dataset.caught = String(caught);
    $("verdict-title").textContent = caught ? "Caught: evidence of hidden data" : "Not caught: no evidence found";
    $("verdict-detail").textContent = `${fmt(r.samples)} colour bytes examined.`;

    // shown first so the chart can measure the room it has
    $("detect-result").hidden = false;
    const chart = $("scan-chart");
    chart.replaceChildren(scanChart(r.scan, r.scanFraction, t.scanFraction, t.scanP, chart.clientWidth));
    $("detect-explain").textContent = story ?? (caught
        ? "At least one test fired. A photo can trip a test by chance, about 1 in 12 clean photos did in the evaluation."
        : "No test fired. Small messages, encrypted ones with matching, and noisy photos are all hard to catch.");
    $("detect-result").hidden = false;
}

async function loadExample(name: string): Promise<void> {
    const response = await fetch(`examples/${name}.bmp`);
    if (!response.ok) {
        say("detect-message", "Couldn't load that example. Reload the page to try again.", "error");
        return;
    }
    const bytes = new Uint8Array(await response.arrayBuffer());
    for (const button of document.querySelectorAll<HTMLButtonElement>(".example")) {
        button.setAttribute("aria-pressed", String(button.dataset.example === name));
    }
    await detectNow({ bytes, name: `the ${name} example` }, EXAMPLES[name] ?? null);
}

function clearExampleSelection(): void {
    for (const button of document.querySelectorAll<HTMLButtonElement>(".example")) {
        button.setAttribute("aria-pressed", "false");
    }
}

// ----- sample -----

async function trySample(): Promise<void> {
    const response = await fetch("examples/clean.bmp");
    if (!response.ok) {
        say("hide-message", "Couldn't load the sample photo. Reload the page to try again.", "error");
        return;
    }
    selectTab("hide");
    const text = $<HTMLTextAreaElement>("secret-text");
    $<HTMLInputElement>("kind-text").checked = true;
    if (text.value === "") {
        text.value = SAMPLE_MESSAGE;
    }
    await setCarrier({ bytes: new Uint8Array(await response.arrayBuffer()), name: "nasa-photo.bmp" });
    $("tool").scrollIntoView({ behavior: "smooth", block: "start" });
    $("encode").focus({ preventScroll: true });
}

// ----- start -----

function start(): void {
    setupTabs();
    setupZoom();

    setupDrop("carrier-drop", "carrier-input", async (file) => {
        const bytes = await readFile(file, "hide-message");
        if (bytes) {
            await setCarrier({ bytes, name: file.name });
        }
    });
    setupDrop("secret-drop", "secret-input", (file) => void setSecretFile(file));
    setupDrop("reveal-drop", "reveal-input", async (file) => {
        const bytes = await readFile(file, "reveal-message");
        if (bytes) {
            setRevealSource({ bytes, name: file.name });
        }
    });
    setupDrop("detect-drop", "detect-input", async (file) => {
        const bytes = await readFile(file, "detect-message");
        if (bytes) {
            clearExampleSelection();
            await detectNow({ bytes, name: file.name }, null);
        }
    });

    $("try-sample").addEventListener("click", () => void trySample());
    $("kind-text").addEventListener("change", () => void refreshCapacity());
    $("kind-file").addEventListener("change", () => void refreshCapacity());
    $("secret-text").addEventListener("input", updateCapacityBar);
    $("encode").addEventListener("click", () => void encodeNow());
    $("decode").addEventListener("click", () => void decodeNow());
    $("use-encoded").addEventListener("click", () => {
        if (encoded) {
            setRevealSource({ bytes: encoded.bytes, name: "the image you just made" });
        }
    });
    $("to-reveal").addEventListener("click", () => {
        if (encoded) {
            setRevealSource({ bytes: encoded.bytes, name: "the image you just made" });
            selectTab("reveal", true);
            void decodeNow();
        }
    });
    $("to-detect").addEventListener("click", () => {
        if (encoded) {
            clearExampleSelection();
            selectTab("detect", true);
            void detectNow({ bytes: encoded.bytes, name: "the image you just made" }, null);
        }
    });
    for (const button of document.querySelectorAll<HTMLButtonElement>(".example")) {
        button.setAttribute("aria-pressed", "false");
        button.addEventListener("click", () => void loadExample(button.dataset.example ?? "clean"));
    }

    // first paint goes out before the wasm is fetched and compiled
    requestAnimationFrame(() => setTimeout(() => void engine(), 0));
}

start();
