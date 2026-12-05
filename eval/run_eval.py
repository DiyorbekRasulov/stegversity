#!/usr/bin/env python3
#
# measures how well steg detect works
#
# for every cover in the covers folder it hides random bytes at 5, 10,
# 25, 50 and 100 percent of capacity twice, once with a plain steg encode
# (sequential), once with steg encode --encrypt (keyed) and once with
# steg encode --encrypt --method match (matched), runs steg
# detect --json on each result and on the clean cover, and writes one
# line per run to eval/results.csv
#
# the payload bytes are seeded so a rerun hides the same bytes, keyed
# and matched mode draw a fresh salt every encode, so its bit positions, and with
# them its numbers, move a little from one run to the next
#
# then it scores each detector:
#   auc         area under the roc curve, clean against stego
#   tpr at 5%   the share of stego images flagged with a threshold that
#               flags 5% of clean images
#   mae         for rs and the prefix scan, how far the estimated rate
#               is from the true one
#
# thresholds are chosen on the even numbered covers and every rate is
# reported on the odd numbered ones, choosing a threshold on the same
# images it is scored on would flatter it
#
# the summary table goes into docs/DETECTION.md between the results
# markers, the charts go to docs/detection.png and docs/scan.png
#
# usage: python3 eval/run_eval.py --steg build/release/steg --covers build/eval/covers
#
# glue, not product, so it is plain python with matplotlib for the charts

import argparse
import concurrent.futures
import csv
import json
import math
import os
import random
import re
import subprocess
import sys
import tempfile

RATES = [0.0, 0.05, 0.10, 0.25, 0.50, 1.00]
METHODS = ["sequential", "keyed", "matched"]
LABELS = {
    "sequential": "sequential, plain encode",
    "keyed": "keyed, encode --encrypt",
    "matched": "keyed with lsb matching, encode --encrypt --method match",
}
PASSWORD = "evaluation password"

DETECTORS = ["signature", "chi", "scan", "rs"]
NAMES = {
    "signature": "signature",
    "chi": "chi-square p",
    "scan": "prefix scan length",
    "rs": "rs rate",
}
TARGET_FPR = 0.05
SCAN_EXAMPLE_RATE = 0.25
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
START = "<!-- results start -->"
END = "<!-- results end -->"
SUMMARY_START = "<!-- summary start -->"
SUMMARY_END = "<!-- summary end -->"

# the stored filename is one byte, so it costs as little capacity as possible
PAYLOAD_NAME = "p"


def built_in_thresholds():
    # read from detect.h so the numbers here can never drift from the c
    with open(os.path.join(ROOT, "src", "detect.h")) as f:
        text = f.read()
    found = dict(re.findall(r"#define (DETECT_\w+_THRESHOLD) ([0-9.]+)", text))
    return {
        "chi": float(found["DETECT_CHI_THRESHOLD"]),
        "scan": float(found["DETECT_SCAN_FRACTION_THRESHOLD"]),
        "rs": float(found["DETECT_RS_THRESHOLD"]),
    }


def statistical_verdict(row, limits):
    # detect_verdict without the signature check, the same comparisons
    return ((row["chi_p"] is not None and row["chi_p"] >= limits["chi"]) or
            row["scan_fraction"] > limits["scan"] or
            (row["rs_combined"] is not None and row["rs_combined"] > limits["rs"]))


def percentile(values, q):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(q * (len(ordered) - 1) + 0.5))]


def run(args, check=True, stdin=None):
    result = subprocess.run(args, capture_output=True, text=True, input=stdin)
    if check and result.returncode not in (0, 8):
        raise RuntimeError(f"{' '.join(args)} exited {result.returncode}: {result.stderr.strip()}")
    return result


def detect(steg, path):
    return json.loads(run([steg, "detect", "--carrier", path, "--json"]).stdout)


def capacity_of(steg, cover, method):
    extra = [] if method == "sequential" else ["--encrypt"]
    return int(run([steg, "capacity", "--carrier", cover, "--file", PAYLOAD_NAME] + extra).stdout)


def encode(steg, cover, payload, target, method):
    if method != "sequential":
        extra = ["--method", "match"] if method == "matched" else []
        run([steg, "encode", "--carrier", cover, "--file", payload, "--output", target,
             "--encrypt", "--password-stdin"] + extra, stdin=PASSWORD + "\n")
    else:
        run([steg, "encode", "--carrier", cover, "--file", payload, "--output", target])


def hidden_bytes(method, size):
    # everything written, header and name included, so true_rate is the share of low bits used
    body = 22 + len(PAYLOAD_NAME) + size
    if method != "sequential":
        # salt, length block and body tag
        return 16 + 24 + body + 16
    return body


def one_cover(steg, cover, index, work):
    # every payload comes from a seed made of the cover's position and
    # the rate, so a rerun hides exactly the same bytes, both methods hide
    # the same bytes at the same rate since their capacities are equal
    rows = []
    runs = [("clean", 0.0)] + [(m, r) for m in METHODS for r in RATES[1:]]
    capacities = {m: capacity_of(steg, cover, m) for m in METHODS}

    for method, rate in runs:
        if method == "clean":
            target = cover
            hidden = 0
        else:
            size = int(rate * capacities[method])
            payload_dir = os.path.join(work, f"{index}_{method}_{rate}")
            os.makedirs(payload_dir)
            payload = os.path.join(payload_dir, PAYLOAD_NAME)
            with open(payload, "wb") as out:
                out.write(random.Random(index * 1000 + int(rate * 100)).randbytes(size))
            target = os.path.join(payload_dir, "stego.bmp")
            encode(steg, cover, payload, target, method)
            hidden = hidden_bytes(method, size)

        report = detect(steg, target)
        samples = report["samples"]
        rows.append({
            "cover": os.path.basename(cover),
            "index": index,
            "method": method,
            "rate": rate,
            "true_rate": hidden * 8 / samples,
            "samples": samples,
            "signature": 1 if report["signature"]["header_valid"] else 0,
            "chi_p": report["chi"]["p"],
            "scan_fraction": report["scan"]["fraction"],
            "rs_blue": report["rs"]["blue"],
            "rs_green": report["rs"]["green"],
            "rs_red": report["rs"]["red"],
            "rs_combined": report["rs"]["combined"],
            "verdict": report["verdict"],
        })

    return rows


def score(row, detector):
    # higher means more suspicious, a missing value counts as not suspicious
    if detector == "signature":
        return float(row["signature"])
    if detector == "chi":
        return -1.0 if row["chi_p"] is None else row["chi_p"]
    if detector == "scan":
        return row["scan_fraction"]
    return -1.0 if row["rs_combined"] is None else row["rs_combined"]


def auc(negatives, positives):
    # the chance a random stego image scores above a random clean one,
    # ties count half, which is the mann whitney form of the roc area
    wins = 0.0
    for p in positives:
        for n in negatives:
            if p > n:
                wins += 1.0
            elif p == n:
                wins += 0.5
    return wins / (len(positives) * len(negatives))


def threshold_for(clean_scores):
    # the smallest score that at most TARGET_FPR of these clean images exceed
    ordered = sorted(clean_scores)
    k = math.ceil((1.0 - TARGET_FPR) * len(ordered)) - 1
    return ordered[max(k, 0)]


def summarise(rows, method):
    # the clean rows are shared, so both methods are scored against the same thresholds
    rows = [r for r in rows if r["method"] in ("clean", method)]
    train = [r for r in rows if r["index"] % 2 == 0]
    test = [r for r in rows if r["index"] % 2 == 1]
    clean_train = [r for r in train if r["rate"] == 0.0]
    clean_test = [r for r in test if r["rate"] == 0.0]

    thresholds = {d: threshold_for([score(r, d) for r in clean_train]) for d in DETECTORS}
    fpr = {d: sum(score(r, d) > thresholds[d] for r in clean_test) / len(clean_test) for d in DETECTORS}

    limits = built_in_thresholds()
    verdict_fpr = sum(statistical_verdict(r, limits) for r in clean_test) / len(clean_test)

    table = []
    for rate in RATES[1:]:
        stego_test = [r for r in test if r["rate"] == rate]
        everything = [r for r in rows if r["rate"] == rate]
        line = {"rate": rate, "true_rate": sum(r["true_rate"] for r in everything) / len(everything)}
        for d in DETECTORS:
            negatives = [score(r, d) for r in clean_test]
            positives = [score(r, d) for r in stego_test]
            line[f"{d}_auc"] = auc(negatives, positives)
            line[f"{d}_tpr"] = sum(p > thresholds[d] for p in positives) / len(positives)
        line["verdict_tpr"] = sum(statistical_verdict(r, limits) for r in stego_test) / len(stego_test)
        rs_known = [r for r in everything if r["rs_combined"] is not None]
        rs_errors = [abs(r["rs_combined"] - r["true_rate"]) for r in rs_known]
        scan_errors = [abs(r["scan_fraction"] - r["true_rate"]) for r in everything]
        line["rs_mae"] = sum(rs_errors) / max(len(rs_errors), 1)
        line["rs_median"] = percentile(rs_errors, 0.5) if rs_errors else float("nan")
        line["scan_median"] = percentile(scan_errors, 0.5)
        line["rs_missing"] = len(everything) - len(rs_known)
        line["scan_mae"] = sum(abs(r["scan_fraction"] - r["true_rate"]) for r in everything) / len(everything)
        table.append(line)

    clean = [r for r in rows if r["rate"] == 0.0]
    rs_clean = [r["rs_combined"] for r in clean if r["rs_combined"] is not None]
    bias = {
        "rs_mean": sum(rs_clean) / len(rs_clean),
        "rs_mean_abs": sum(abs(v) for v in rs_clean) / len(rs_clean),
        "rs_max": max(rs_clean),
        "rs_min": min(rs_clean),
        "rs_median": percentile(rs_clean, 0.5),
        "rs_p95": percentile(rs_clean, 0.95),
        "rs_over_half": sum(1 for v in rs_clean if v > 0.5),
        "verdict_flagged": sum(1 for r in clean if r["verdict"] == "evidence"),
        "count": len(clean),
        "limits": limits,
        "verdict_fpr": verdict_fpr,
    }

    return thresholds, fpr, table, bias


def method_tables(out, method, thresholds, fpr, table, bias):
    out.append(f"### {LABELS[method]}")
    out.append("")
    out.append("**ROC AUC, clean against stego, report half**")
    out.append("")
    out.append("| share of capacity | share of low bits used | " + " | ".join(NAMES[d] for d in DETECTORS) + " |")
    out.append("|---|---|" + "---|" * len(DETECTORS))
    for line in table:
        out.append(f"| {line['rate']:.0%} | {line['true_rate']:.1%} | " +
                   " | ".join(f"{line[d + '_auc']:.3f}" for d in DETECTORS) + " |")
    out.append("")
    out.append("**True positive rate at a threshold that flags 5% of the clean training half**")
    out.append("")
    out.append("| share of capacity | " + " | ".join(NAMES[d] for d in DETECTORS) + " |")
    out.append("|---|" + "---|" * len(DETECTORS))
    for line in table:
        out.append(f"| {line['rate']:.0%} | " + " | ".join(f"{line[d + '_tpr']:.1%}" for d in DETECTORS) + " |")
    out.append(f"| false positives on the clean report half | " +
               " | ".join(f"{fpr[d]:.1%}" for d in DETECTORS) + " |")
    out.append(f"| threshold | " + " | ".join(f"{thresholds[d]:.4f}" for d in DETECTORS) + " |")
    out.append("")
    limits = bias["limits"]
    out.append(f"**The built in verdict without the signature check** (chi-square p >= {limits['chi']}, "
               f"or prefix scan > {limits['scan']}, or RS > {limits['rs']}), report half")
    out.append("")
    out.append("| share of capacity | flagged |")
    out.append("|---|---|")
    for line in table:
        out.append(f"| {line['rate']:.0%} | {line['verdict_tpr']:.1%} |")
    out.append(f"| clean (false positives) | {bias['verdict_fpr']:.1%} |")
    out.append("")
    out.append("**Length estimates, all covers**")
    out.append("")
    out.append("| share of capacity | rs mean abs error | rs median abs error | rs with no estimate "
               "| scan mean abs error | scan median abs error |")
    out.append("|---|---|---|---|---|---|")
    for line in table:
        out.append(f"| {line['rate']:.0%} | {line['rs_mae']:.3f} | {line['rs_median']:.3f} | {line['rs_missing']} "
                   f"| {line['scan_mae']:.3f} | {line['scan_median']:.3f} |")
    out.append("")


def markdown(rows, results):
    covers = len({r["cover"] for r in rows})
    out = []
    out.append(f"Measured on {covers} covers, {covers // 2 + covers % 2} used to pick thresholds "
               f"and {covers // 2} to report on. Generated by `make eval`.")
    out.append("")

    seq = results["sequential"][2]
    keyed = results["keyed"][2]
    out.append("### before and after, the same covers and payloads")
    out.append("")
    out.append("TPR is at the 5% false positive threshold picked on the clean training half, "
               "the verdict is the built in one without the signature check, scan error is the "
               "median absolute error of the length estimate over all covers.")
    out.append("")
    out.append("| share of capacity | signature, seq | signature, keyed | scan TPR, seq | scan TPR, keyed "
               "| scan error, seq | scan error, keyed | RS AUC, seq | RS AUC, keyed | RS TPR, seq | RS TPR, keyed "
               "| verdict, seq | verdict, keyed |")
    out.append("|---" * 13 + "|")
    for a, b in zip(seq, keyed):
        out.append(f"| {a['rate']:.0%} | {a['signature_tpr']:.1%} | {b['signature_tpr']:.1%} "
                   f"| {a['scan_tpr']:.1%} | {b['scan_tpr']:.1%} "
                   f"| {a['scan_median']:.3f} | {b['scan_median']:.3f} "
                   f"| {a['rs_auc']:.3f} | {b['rs_auc']:.3f} | {a['rs_tpr']:.1%} | {b['rs_tpr']:.1%} "
                   f"| {a['verdict_tpr']:.1%} | {b['verdict_tpr']:.1%} |")
    out.append("")

    for method in METHODS:
        method_tables(out, method, *results[method])

    bias = results["sequential"][3]
    out.append(f"**RS on the {bias['count']} clean covers**: median {bias['rs_median']:+.3f}, "
               f"mean {bias['rs_mean']:+.3f}, 95th percentile {bias['rs_p95']:+.3f}, "
               f"range {bias['rs_min']:+.3f} to {bias['rs_max']:+.3f}, "
               f"{bias['rs_over_half']} above 0.5. "
               f"`steg detect` called {bias['verdict_flagged']} of the {bias['count']} clean covers evidence "
               f"(both halves, so this includes the covers the thresholds were picked on).")
    return "\n".join(out)


def summary(results):
    # the closing table of DETECTION.md, every method against every detector
    rates = [0.10, 0.50]
    out = []
    out.append("ROC AUC on the report half, 0.5 is chance.")
    out.append("")
    out.append("| method | " + " | ".join(f"{NAMES[d]}, {r:.0%}" for d in DETECTORS for r in rates) + " |")
    out.append("|---|" + "---|" * (len(DETECTORS) * len(rates)))
    for method in METHODS:
        table = {line["rate"]: line for line in results[method][2]}
        out.append(f"| {LABELS[method]} | " +
                   " | ".join(f"{table[r][d + '_auc']:.3f}" for d in DETECTORS for r in rates) + " |")
    return "\n".join(out)


def replace_between(content, start, end, text, doc):
    if start not in content or end not in content:
        sys.exit(f"error: {doc} has no {start} marker pair")
    before, rest = content.split(start, 1)
    _, after = rest.split(end, 1)
    return before + start + "\n" + text + "\n" + end + after


def charts(tables, steg, example_cover, docs):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    fig, ax = plt.subplots(figsize=(7.5, 5.6), dpi=120)
    xs = [line["rate"] * 100 for line in tables["sequential"]]
    styles = {"sequential": ("-", None), "keyed": ("--", "none"), "matched": (":", "white")}
    for d, marker, colour in zip(DETECTORS, "os^D", ["C0", "C1", "C2", "C3"]):
        for method in METHODS:
            line_style, face = styles[method]
            ax.plot(xs, [line[d + "_auc"] for line in tables[method]], line_style + marker, color=colour,
                    mfc=face, label=f"{NAMES[d]}, {method}")
    ax.axhline(0.5, color="grey", linewidth=0.8, linestyle=":")
    ax.set_xscale("log")
    ax.set_xticks(xs)
    ax.set_xticklabels([f"{x:g}%" for x in xs])
    ax.set_ylim(0.4, 1.02)
    ax.set_xlabel("payload, share of capacity")
    ax.set_ylabel("ROC AUC on the report half")
    ax.set_title("steg detect against sequential, keyed and matched embedding")
    # below the axes, inside it would hide the lines that sit at 0.5
    ax.legend(loc="upper center", bbox_to_anchor=(0.5, -0.15), fontsize=7, ncol=3)
    ax.grid(alpha=0.3)
    fig.tight_layout()
    fig.savefig(os.path.join(docs, "detection.png"))
    plt.close(fig)

    with tempfile.TemporaryDirectory() as work:
        capacity = int(run([steg, "capacity", "--carrier", example_cover, "--file", PAYLOAD_NAME]).stdout)
        payload = os.path.join(work, PAYLOAD_NAME)
        size = int(SCAN_EXAMPLE_RATE * capacity)
        with open(payload, "wb") as out:
            out.write(random.Random(7).randbytes(size))
        stego = os.path.join(work, "stego.bmp")
        encode(steg, example_cover, payload, stego, "sequential")
        keyed = os.path.join(work, "keyed.bmp")
        encode(steg, example_cover, payload, keyed, "keyed")
        curves = {}
        for label, path in [("clean", example_cover),
                            (f"sequential, {SCAN_EXAMPLE_RATE:.0%} of capacity", stego),
                            (f"keyed, {SCAN_EXAMPLE_RATE:.0%} of capacity", keyed)]:
            csv_path = os.path.join(work, "scan.csv")
            run([steg, "detect", "--carrier", path, "--scan", csv_path])
            with open(csv_path) as f:
                curves[label] = [(float(r["fraction"]), float(r["p"]) if r["p"] else None) for r in csv.DictReader(f)]
        samples = detect(steg, example_cover)["samples"]
        true_end = (22 + len(PAYLOAD_NAME) + size) * 8 / samples

    fig, ax = plt.subplots(figsize=(7, 3.6), dpi=120)
    for label, points in curves.items():
        ax.plot([x * 100 for x, p in points if p is not None], [p for x, p in points if p is not None], label=label)
    ax.axvline(true_end * 100, color="black", linewidth=0.8, linestyle="--",
               label="where the sequential message ends")
    ax.axhline(0.5, color="grey", linewidth=0.8, linestyle=":")
    ax.set_xlabel("prefix of the pixel bytes, in embedding order (%)")
    ax.set_ylabel("chi-square p")
    ax.set_title(f"prefix scan of div2k {os.path.basename(example_cover)[:-4]}, the median error at "
                 f"{SCAN_EXAMPLE_RATE:.0%}")
    ax.legend(loc="center right", fontsize=8)
    ax.grid(alpha=0.3)
    fig.tight_layout()
    fig.savefig(os.path.join(docs, "scan.png"))
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--steg", default=os.path.join(ROOT, "build/release/steg"))
    parser.add_argument("--covers", default=os.path.join(ROOT, "build/eval/covers"))
    parser.add_argument("--results", default=os.path.join(HERE, "results.csv"))
    parser.add_argument("--docs", default=os.path.join(ROOT, "docs"))
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    args = parser.parse_args()

    steg = os.path.abspath(args.steg)
    covers = sorted(os.path.join(args.covers, n) for n in os.listdir(args.covers) if n.endswith(".bmp"))
    if len(covers) < 4:
        sys.exit(f"error: found {len(covers)} covers in {args.covers}, run eval/fetch_covers.sh first")

    rows = []
    with tempfile.TemporaryDirectory() as work:
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            jobs = [pool.submit(one_cover, steg, c, i, work) for i, c in enumerate(covers)]
            for done, job in enumerate(concurrent.futures.as_completed(jobs), 1):
                rows.extend(job.result())
                if done % 25 == 0:
                    print(f"{done} of {len(covers)} covers", file=sys.stderr)

    order = {"clean": 0, "sequential": 1, "keyed": 2, "matched": 3}
    rows.sort(key=lambda r: (r["index"], order[r["method"]], r["rate"]))
    with open(args.results, "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0].keys()), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)

    results = {m: summarise(rows, m) for m in METHODS}
    text = markdown(rows, results)
    print(text)

    doc = os.path.join(args.docs, "DETECTION.md")
    with open(doc) as f:
        content = f.read()
    content = replace_between(content, START, END, text, doc)
    content = replace_between(content, SUMMARY_START, SUMMARY_END, summary(results), doc)
    with open(doc, "w") as f:
        f.write(content)

    # the scan chart shows a typical cover, the one whose length estimate
    # at the example rate has the median error, not a hand picked one
    at_rate = sorted((abs(r["scan_fraction"] - r["true_rate"]), r["cover"])
                     for r in rows if r["method"] == "sequential" and r["rate"] == SCAN_EXAMPLE_RATE)
    example = os.path.join(args.covers, at_rate[len(at_rate) // 2][1])

    charts({m: results[m][2] for m in METHODS}, steg, example, args.docs)
    print(f"wrote {args.results}, {doc}, docs/detection.png and docs/scan.png", file=sys.stderr)


if __name__ == "__main__":
    main()
