// talks to the c engine through wasm_api.c, every byte stays in the browser

// bigger than any carrier anyone would try here, checked before the bytes go near wasm
const MAX_FILE = 64 * 1024 * 1024;

const STAT_NAMES = [
    "pixel bytes", "bytes changed", "max delta", "padding touched",
    "trailer changed", "has header", "bits written",
];

let steg = null;
let carrier = null;
let encoded = null;
let urls = [];

const $ = (id) => document.getElementById(id);

function say(text) {
    $("message").textContent = text;
}

// copies bytes into wasm memory, the caller frees the pointer
function toWasm(bytes) {
    const ptr = steg._malloc(Math.max(bytes.length, 1));
    steg.HEAPU8.set(bytes, ptr);
    return ptr;
}

function toWasmString(text) {
    const size = steg.lengthBytesUTF8(text) + 1;
    const ptr = steg._malloc(size);
    steg.stringToUTF8(text, ptr, size);
    return ptr;
}

// copy out of wasm memory, which can move the next time it grows
function takeResult() {
    const ptr = steg._wasm_result();
    return steg.HEAPU8.slice(ptr, ptr + steg._wasm_result_size());
}

function statusText(status) {
    return steg.UTF8ToString(steg._wasm_status_string(status));
}

function showBmp(id, bytes) {
    const url = URL.createObjectURL(new Blob([bytes], { type: "image/bmp" }));
    urls.push(url);
    $(id).src = url;
    return url;
}

function clearOutputs() {
    for (const url of urls) {
        URL.revokeObjectURL(url);
    }
    urls = [];
    for (const id of ["original", "encoded", "map"]) {
        $(id).removeAttribute("src");
    }
    $("download").hidden = true;
    $("stats").textContent = "";
    $("decoded").textContent = "";
    $("decoded-file").hidden = true;
    encoded = null;
}

function payloadName() {
    const file = $("secret-file").files[0];
    return $("kind-file").checked && file ? file.name : "";
}

function updateCapacity() {
    // only show the input that matters for what is being hidden
    $("secret-text").hidden = $("kind-file").checked;
    $("secret-file").hidden = !$("kind-file").checked;
    if (!carrier) {
        $("capacity").textContent = "load a bmp to see how much fits";
        return 0;
    }
    const nameLength = steg.lengthBytesUTF8(payloadName());
    const ptr = toWasm(carrier);
    const status = steg._wasm_capacity(ptr, carrier.length, nameLength);
    steg._free(ptr);
    if (status === 0) {
        $("capacity").textContent = "room for " + steg._wasm_capacity_result() + " bytes";
    }
    return status;
}

function setCarrier(bytes) {
    clearOutputs();
    carrier = bytes;
    const status = updateCapacity();
    if (status !== 0) {
        carrier = null;
        $("capacity").textContent = "this file cannot be used: " + statusText(status);
        return;
    }
    showBmp("original", bytes);
    say("");
}

async function readFile(file) {
    if (file.size > MAX_FILE) {
        say(file.name + " is over 64 MB, pick something smaller");
        return null;
    }
    return new Uint8Array(await file.arrayBuffer());
}

function showDiff() {
    const a = toWasm(carrier);
    const b = toWasm(encoded);
    const status = steg._wasm_diff(a, carrier.length, b, encoded.length);
    steg._free(a);
    steg._free(b);
    if (status !== 0) {
        $("stats").textContent = "diff failed: " + statusText(status);
        return;
    }
    showBmp("map", takeResult());
    const values = STAT_NAMES.map((name, i) => name + "  " + steg._wasm_stat(i));
    const pixels = steg._wasm_stat(0);
    const changed = steg._wasm_stat(1);
    // cut off rather than rounded, the same way the cli prints it
    const hundredths = pixels ? Math.floor(10000 * changed / pixels) : 0;
    values.push("percent changed  " + (hundredths / 100).toFixed(2) + "%");
    $("stats").textContent = values.join("\n");
}

async function encode() {
    if (!carrier) {
        say("load a carrier first");
        return;
    }
    let payload;
    if ($("kind-file").checked) {
        const file = $("secret-file").files[0];
        if (!file) {
            say("pick a file to hide");
            return;
        }
        payload = await readFile(file);
        if (!payload) {
            return;
        }
    } else {
        payload = new TextEncoder().encode($("secret-text").value);
    }

    const c = toWasm(carrier);
    const p = toWasm(payload);
    const n = toWasmString(payloadName());
    const status = steg._wasm_encode(c, carrier.length, p, payload.length,
                                     $("kind-file").checked ? 1 : 0, n);
    steg._free(c);
    steg._free(p);
    steg._free(n);

    if (status !== 0) {
        say("encode failed: " + statusText(status));
        return;
    }
    encoded = takeResult();
    $("download").href = showBmp("encoded", encoded);
    $("download").hidden = false;
    showDiff();
    say("hid " + payload.length + " bytes");
}

function decode() {
    const source = encoded || carrier;
    if (!source) {
        say("load an image first");
        return;
    }
    const ptr = toWasm(source);
    const status = steg._wasm_decode(ptr, source.length);
    steg._free(ptr);
    $("decoded").textContent = "";
    $("decoded-file").hidden = true;
    if (status !== 0) {
        say("decode failed: " + statusText(status));
        return;
    }
    const bytes = takeResult();
    if (steg._wasm_decoded_type() === 1) {
        $("decoded").textContent = new TextDecoder().decode(bytes);
        say("found a " + bytes.length + " byte message");
        return;
    }
    // the stored name came out of the image, so it only gets used if the engine says it is safe
    const name = steg.UTF8ToString(steg._wasm_decoded_name());
    const link = $("decoded-file");
    link.download = steg._wasm_decoded_name_is_safe() ? name : "hidden.bin";
    link.textContent = "download " + link.download;
    link.href = URL.createObjectURL(new Blob([bytes]));
    urls.push(link.href);
    link.hidden = false;
    say("found a " + bytes.length + " byte file");
}

// a 256 by 192 picture so the page can be tried without having a bmp on hand
function sampleBmp() {
    const width = 256;
    const height = 192;
    const stride = width * 3;
    const out = new Uint8Array(54 + stride * height);
    const view = new DataView(out.buffer);
    out[0] = 0x42;
    out[1] = 0x4d;
    view.setUint32(2, out.length, true);
    view.setUint32(10, 54, true);
    view.setUint32(14, 40, true);
    view.setInt32(18, width, true);
    view.setInt32(22, height, true);
    view.setUint16(26, 1, true);
    view.setUint16(28, 24, true);
    for (let y = 0; y < height; y++) {
        for (let x = 0; x < width; x++) {
            const i = 54 + y * stride + x * 3;
            const v = Math.sin(x / 16) + Math.sin(y / 11) + Math.sin((x + y) / 23);
            out[i] = 128 + Math.round(40 * v);
            out[i + 1] = 128 + Math.round(100 * Math.sin((x - y) / 30));
            out[i + 2] = 255 - y;
        }
    }
    return out;
}

createSteg().then((module) => {
    steg = module;
    $("carrier").addEventListener("change", async (event) => {
        const file = event.target.files[0];
        if (file) {
            const bytes = await readFile(file);
            if (bytes) {
                setCarrier(bytes);
            }
        }
    });
    $("sample").addEventListener("click", () => setCarrier(sampleBmp()));
    $("secret-file").addEventListener("change", updateCapacity);
    $("kind-text").addEventListener("change", updateCapacity);
    $("kind-file").addEventListener("change", updateCapacity);
    $("encode").addEventListener("click", encode);
    $("decode").addEventListener("click", decode);
    $("encode").disabled = false;
    $("decode").disabled = false;
    updateCapacity();
});
