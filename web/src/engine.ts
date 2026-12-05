// the only file that touches the wasm module, everything else gets plain
// typed results, the c side is web/wasm_api.c

interface StegModule {
    HEAPU8: Uint8Array;
    _malloc(size: number): number;
    _free(ptr: number): void;
    _wasm_result(): number;
    _wasm_result_size(): number;
    _wasm_capacity(carrier: number, size: number, nameLength: number): number;
    _wasm_capacity_result(): number;
    _wasm_encode(carrier: number, size: number, payload: number, payloadSize: number,
                 isFile: number, name: number): number;
    _wasm_decode(carrier: number, size: number): number;
    _wasm_decoded_type(): number;
    _wasm_decoded_name(): number;
    _wasm_decoded_name_is_safe(): number;
    _wasm_diff(original: number, originalSize: number, encoded: number, encodedSize: number): number;
    _wasm_stat(which: number): number;
    _wasm_detect(carrier: number, size: number): number;
    _wasm_detect_value(which: number): number;
    _wasm_detect_scan(step: number): number;
    _wasm_detect_threshold(which: number): number;
    UTF8ToString(ptr: number): string;
    stringToUTF8(text: string, ptr: number, size: number): void;
    lengthBytesUTF8(text: string): number;
}

// the same numbers as StegStatus in src/status.h and the cli exit codes
export const Status = {
    ok: 0,
    usage: 1,
    io: 2,
    format: 3,
    capacity: 4,
    crypto: 5,
    memory: 6,
    corrupt: 7,
} as const;

export class EngineError extends Error {
    constructor(readonly status: number) {
        super("engine status " + status);
    }
}

export interface DiffStats {
    pixelBytes: number;
    bytesChanged: number;
    maxDelta: number;
    bitsWritten: number;
    hasHeader: boolean;
}

export interface Decoded {
    kind: "text" | "file";
    bytes: Uint8Array;
    // null when the stored name is not safe to save under, the page then picks one
    name: string | null;
}

export type Reason = "none" | "signature" | "chi" | "scan" | "rs";

export interface DetectResult {
    samples: number;
    signature: "none" | "magic" | "header";
    hiddenBytes: number;
    chiP: number;
    scanFraction: number;
    scanBytes: number;
    rsRate: number | null;
    reason: Reason;
    scan: number[];
}

export interface Thresholds {
    chi: number;
    scanFraction: number;
    rs: number;
    scanP: number;
}

// matches DetectReason in src/detect.h
const REASONS: Reason[] = ["none", "signature", "chi", "scan", "rs"];
const SCAN_STEPS = 100;
const PAYLOAD_TEXT = 1;

export class Engine {
    readonly thresholds: Thresholds;

    private constructor(private readonly m: StegModule) {
        this.thresholds = {
            chi: m._wasm_detect_threshold(0),
            scanFraction: m._wasm_detect_threshold(1),
            rs: m._wasm_detect_threshold(2),
            scanP: m._wasm_detect_threshold(3),
        };
    }

    static async load(): Promise<Engine> {
        // a plain string so vite leaves the import alone and the glue loads from public/engine at run time
        const url = new URL("engine/steg.js", document.baseURI).href;
        const glue = await import(/* @vite-ignore */ url) as { default: () => Promise<StegModule> };
        return new Engine(await glue.default());
    }

    capacity(carrier: Uint8Array, name: string): number {
        this.check(this.withBytes([carrier], (c) =>
            this.m._wasm_capacity(c, carrier.length, name === "" ? 0 : this.m.lengthBytesUTF8(name))));
        return this.m._wasm_capacity_result();
    }

    // name is empty for a text message, the same as the cli
    encode(carrier: Uint8Array, payload: Uint8Array, name: string, isFile: boolean): Uint8Array {
        const nameSize = this.m.lengthBytesUTF8(name) + 1;
        const namePtr = this.m._malloc(nameSize);
        try {
            this.m.stringToUTF8(name, namePtr, nameSize);
            this.check(this.withBytes([carrier, payload], (c, p) =>
                this.m._wasm_encode(c, carrier.length, p, payload.length, isFile ? 1 : 0, namePtr)));
        } finally {
            this.m._free(namePtr);
        }
        return this.takeResult();
    }

    decode(image: Uint8Array): Decoded {
        this.check(this.withBytes([image], (c) => this.m._wasm_decode(c, image.length)));
        const bytes = this.takeResult();
        if (this.m._wasm_decoded_type() === PAYLOAD_TEXT) {
            return { kind: "text", bytes, name: null };
        }
        const safe = this.m._wasm_decoded_name_is_safe() !== 0;
        return { kind: "file", bytes, name: safe ? this.m.UTF8ToString(this.m._wasm_decoded_name()) : null };
    }

    diff(original: Uint8Array, encoded: Uint8Array): { map: Uint8Array; stats: DiffStats } {
        this.check(this.withBytes([original, encoded], (a, b) =>
            this.m._wasm_diff(a, original.length, b, encoded.length)));
        const stat = (i: number) => this.m._wasm_stat(i);
        return {
            map: this.takeResult(),
            stats: {
                pixelBytes: stat(0),
                bytesChanged: stat(1),
                maxDelta: stat(2),
                hasHeader: stat(5) !== 0,
                bitsWritten: stat(6),
            },
        };
    }

    detect(image: Uint8Array): DetectResult {
        this.check(this.withBytes([image], (c) => this.m._wasm_detect(c, image.length)));
        const v = (i: number) => this.m._wasm_detect_value(i);
        const rs = v(6);
        const scan: number[] = [];
        for (let i = 0; i < SCAN_STEPS; i++) {
            scan.push(this.m._wasm_detect_scan(i));
        }
        return {
            samples: v(0),
            signature: (["none", "magic", "header"] as const)[v(1)] ?? "none",
            hiddenBytes: v(2),
            chiP: v(3),
            scanFraction: v(4),
            scanBytes: v(5),
            rsRate: rs < -0.5 ? null : rs,
            reason: REASONS[v(7)] ?? "none",
            scan,
        };
    }

    // copies each buffer into wasm memory for the length of one call
    private withBytes(buffers: Uint8Array[], call: (...ptrs: number[]) => number): number {
        const ptrs: number[] = [];
        try {
            for (const bytes of buffers) {
                const ptr = this.m._malloc(Math.max(bytes.length, 1));
                if (ptr === 0) {
                    return Status.memory;
                }
                ptrs.push(ptr);
                this.m.HEAPU8.set(bytes, ptr);
            }
            return call(...ptrs);
        } finally {
            for (const ptr of ptrs) {
                this.m._free(ptr);
            }
        }
    }

    // a copy, because wasm memory can move the next time it grows
    private takeResult(): Uint8Array {
        const ptr = this.m._wasm_result();
        return this.m.HEAPU8.slice(ptr, ptr + this.m._wasm_result_size());
    }

    private check(status: number): void {
        if (status !== Status.ok) {
            throw new EngineError(status);
        }
    }
}
