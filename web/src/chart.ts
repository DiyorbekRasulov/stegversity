// the prefix scan as a small svg line chart, built with dom calls so
// nothing from an image ever goes through an html parser

const SVG = "http://www.w3.org/2000/svg";
const PAD = { left: 44, right: 16, top: 16, bottom: 38 };

function el(name: string, attrs: Record<string, string | number>, text?: string): SVGElement {
    const node = document.createElementNS(SVG, name);
    for (const [key, value] of Object.entries(attrs)) {
        node.setAttribute(key, String(value));
    }
    if (text !== undefined) {
        node.textContent = text;
    }
    return node;
}

// width is the room the chart has on screen, a narrow screen gets a narrower
// viewbox so the labels are not shrunk to nothing
export function scanChart(scan: number[], fraction: number, flagAt: number, pThreshold: number,
                          width: number): SVGElement {
    const WIDTH = width < 520 ? 400 : 640;
    const HEIGHT = 240;
    const plotW = WIDTH - PAD.left - PAD.right;
    const plotH = HEIGHT - PAD.top - PAD.bottom;
    const x = (f: number) => PAD.left + f * plotW;
    const y = (p: number) => PAD.top + (1 - p) * plotH;

    const svg = el("svg", {
        viewBox: `0 0 ${WIDTH} ${HEIGHT}`,
        class: "chart",
        role: "img",
        "aria-label": `Prefix scan: the low bits look embedded for the first ${Math.round(fraction * 100)}% of the image`,
    });

    // the part past the flag line is where an estimate counts as evidence
    svg.append(el("rect", { class: "chart-zone", x: x(flagAt), y: PAD.top, width: x(1) - x(flagAt), height: plotH }));

    for (const p of [0, 0.5, 1]) {
        svg.append(el("line", { class: "chart-grid", x1: x(0), x2: x(1), y1: y(p), y2: y(p) }));
        svg.append(el("text", { class: "chart-tick", x: PAD.left - 8, y: y(p) + 4, "text-anchor": "end" }, String(p)));
    }
    for (const f of [0, 0.25, 0.5, 0.75, 1]) {
        svg.append(el("text", { class: "chart-tick", x: x(f), y: HEIGHT - PAD.bottom + 16, "text-anchor": "middle" },
            `${f * 100}%`));
    }
    svg.append(el("text", { class: "chart-axis", x: x(0.5), y: HEIGHT - 4, "text-anchor": "middle" },
        "share of the image scanned"));
    svg.append(el("text", { class: "chart-axis", x: 12, y: y(0.5), transform: `rotate(-90 12 ${y(0.5)})`,
        "text-anchor": "middle" }, "chi-square p"));

    svg.append(el("line", { class: "chart-threshold", x1: x(0), x2: x(1), y1: y(pThreshold), y2: y(pThreshold) }));
    svg.append(el("text", { class: "chart-note", x: x(flagAt) + 6, y: PAD.top + 14 },
        `flagged past ${Math.round(flagAt * 100)}%`));

    // steps with too little data come back as -1 and are left out of the line
    const points: string[] = [];
    scan.forEach((p, i) => {
        if (p >= 0) {
            points.push(`${x((i + 1) / scan.length).toFixed(1)},${y(p).toFixed(1)}`);
        }
    });
    if (points.length > 0) {
        svg.append(el("polyline", { class: "chart-line", points: points.join(" ") }));
    }

    if (fraction > 0) {
        svg.append(el("line", { class: "chart-estimate", x1: x(fraction), x2: x(fraction), y1: PAD.top, y2: y(0) }));
    }

    return svg;
}
