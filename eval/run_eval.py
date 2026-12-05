#!/usr/bin/env python3
#
# measures how well steg detect works
#
# for every cover in the covers folder it hides random bytes at 0, 5,
# 10, 25, 50 and 100 percent of capacity with steg encode, runs steg
# detect --json on each result, and writes one line per run to
# eval/results.csv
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


def run(args, check=True):
    result = subprocess.run(args, capture_output=True, text=True)
    if check and result.returncode not in (0, 8):
        raise RuntimeError(f"{' '.join(args)} exited {result.returncode}: {result.stderr.strip()}")
    return result


def detect(steg, path):
    return json.loads(run([steg, "detect", "--carrier", path, "--json"]).stdout)


def one_cover(steg, cover, index, work):
    # every payload comes from a seed made of the cover's position and
    # the rate, so a rerun hides exactly the same bytes
    capacity = int(run([steg, "capacity", "--carrier", cover, "--file", PAYLOAD_NAME]).stdout)
    rows = []

    for rate in RATES:
        if rate == 0.0:
            target = cover
            hidden = 0
        else:
            size = int(rate * capacity)
            payload_dir = os.path.join(work, f"{index}_{rate}")
            os.makedirs(payload_dir)
            payload = os.path.join(payload_dir, PAYLOAD_NAME)
            with open(payload, "wb") as out:
                out.write(random.Random(index * 1000 + int(rate * 100)).randbytes(size))
            target = os.path.join(payload_dir, "stego.bmp")
            run([steg, "encode", "--carrier", cover, "--file", payload, "--output", target])
            hidden = 22 + len(PAYLOAD_NAME) + size

        report = detect(steg, target)
        samples = report["samples"]
        rows.append({
            "cover": os.path.basename(cover),
            "index": index,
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


def summarise(rows):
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


def markdown(rows, thresholds, fpr, table, bias):
    covers = len({r["cover"] for r in rows})
    out = []
    out.append(f"Measured on {covers} covers, {covers // 2 + covers % 2} used to pick thresholds "
               f"and {covers // 2} to report on. Generated by `make eval`.")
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
    out.append(f"**RS on the {bias['count']} clean covers**: median {bias['rs_median']:+.3f}, "
               f"mean {bias['rs_mean']:+.3f}, 95th percentile {bias['rs_p95']:+.3f}, "
               f"range {bias['rs_min']:+.3f} to {bias['rs_max']:+.3f}, "
               f"{bias['rs_over_half']} above 0.5. "
               f"`steg detect` called {bias['verdict_flagged']} of the {bias['count']} clean covers evidence "
               f"(both halves, so this includes the covers the thresholds were picked on).")
    return "\n".join(out)


def charts(rows, table, steg, example_cover, docs):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    fig, ax = plt.subplots(figsize=(7, 4.2), dpi=120)
    xs = [line["rate"] * 100 for line in table]
    for d, style in zip(DETECTORS, ["-o", "-s", "-^", "-D"]):
        ax.plot(xs, [line[d + "_auc"] for line in table], style, label=NAMES[d])
    ax.axhline(0.5, color="grey", linewidth=0.8, linestyle=":")
    ax.set_xscale("log")
    ax.set_xticks(xs)
    ax.set_xticklabels([f"{x:g}%" for x in xs])
    ax.set_ylim(0.4, 1.02)
    ax.set_xlabel("payload, share of capacity")
    ax.set_ylabel("ROC AUC on the report half")
    ax.set_title("steg detect against sequential LSB replacement")
    ax.legend(loc="lower right")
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
        run([steg, "encode", "--carrier", example_cover, "--file", payload, "--output", stego])
        curves = {}
        for label, path in [("clean", example_cover), (f"{SCAN_EXAMPLE_RATE:.0%} of capacity", stego)]:
            csv_path = os.path.join(work, "scan.csv")
            run([steg, "detect", "--carrier", path, "--scan", csv_path])
            with open(csv_path) as f:
                curves[label] = [(float(r["fraction"]), float(r["p"]) if r["p"] else None) for r in csv.DictReader(f)]
        samples = detect(steg, example_cover)["samples"]
        true_end = (22 + len(PAYLOAD_NAME) + size) * 8 / samples

    fig, ax = plt.subplots(figsize=(7, 3.6), dpi=120)
    for label, points in curves.items():
        ax.plot([x * 100 for x, p in points if p is not None], [p for x, p in points if p is not None], label=label)
    ax.axvline(true_end * 100, color="black", linewidth=0.8, linestyle="--", label="where the message ends")
    ax.axhline(0.5, color="grey", linewidth=0.8, linestyle=":")
    ax.set_xlabel("prefix of the pixel bytes, in embedding order (%)")
    ax.set_ylabel("chi-square p")
    ax.set_title(f"prefix scan of div2k {os.path.basename(example_cover)[:-4]}, the median error at "
                 f"{SCAN_EXAMPLE_RATE:.0%}")
    ax.legend(loc="center right")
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

    rows.sort(key=lambda r: (r["index"], r["rate"]))
    with open(args.results, "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0].keys()), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)

    thresholds, fpr, table, bias = summarise(rows)
    text = markdown(rows, thresholds, fpr, table, bias)
    print(text)

    doc = os.path.join(args.docs, "DETECTION.md")
    with open(doc) as f:
        content = f.read()
    if START not in content or END not in content:
        sys.exit(f"error: {doc} has no results markers")
    before, rest = content.split(START, 1)
    _, after = rest.split(END, 1)
    with open(doc, "w") as f:
        f.write(before + START + "\n" + text + "\n" + END + after)

    # the scan chart shows a typical cover, the one whose length estimate
    # at the example rate has the median error, not a hand picked one
    at_rate = sorted((abs(r["scan_fraction"] - r["true_rate"]), r["cover"])
                     for r in rows if r["rate"] == SCAN_EXAMPLE_RATE)
    example = os.path.join(args.covers, at_rate[len(at_rate) // 2][1])

    charts(rows, table, steg, example, args.docs)
    print(f"wrote {args.results}, {doc}, docs/detection.png and docs/scan.png", file=sys.stderr)


if __name__ == "__main__":
    main()
