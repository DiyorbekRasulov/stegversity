import { defineConfig, type Plugin } from "vite";

// only the page's own files, the wasm engine and blob urls for the
// images it makes, the dev server injects inline styles, so the policy
// goes into the built page only
const POLICY = [
    "default-src 'none'",
    "script-src 'self' 'wasm-unsafe-eval'",
    "connect-src 'self'",
    "style-src 'self'",
    "img-src 'self' blob:",
    "base-uri 'none'",
    "form-action 'none'",
].join("; ");

function contentSecurityPolicy(): Plugin {
    return {
        name: "content-security-policy",
        apply: "build",
        transformIndexHtml: () => [
            { tag: "meta", attrs: { "http-equiv": "Content-Security-Policy", content: POLICY }, injectTo: "head-prepend" },
        ],
    };
}

// relative paths so the page works from any folder, github pages serves it under /stegversity/
export default defineConfig({
    base: "./",
    plugins: [contentSecurityPolicy()],
    build: {
        outDir: "../build/web",
        emptyOutDir: true,
        // the engine glue in public/engine is loaded at run time, not bundled
        assetsInlineLimit: 0,
    },
});
