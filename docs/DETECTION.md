# Detection results

How well `steg detect` finds this tool's own embedding, measured on 300 photos for three methods on the same covers with the same payloads: plain sequential LSB replacement, keyed mode (`encode --encrypt`, format version 2) and keyed mode with LSB matching (`encode --encrypt --method match`). Every number on this page comes from `make eval` and is in `eval/results.csv`, one line per image, method and rate. The last section is one table of every method against every detector.

## Summary

Each defense removed exactly the signal it targeted. With all three in place (no plaintext header, scattered positions, ±1 steps), none of the four detectors here does better than chance. That does not make the output undetectable, see below.

**LSB matching** (phase 12):

- **Chi-square, RS and the prefix scan all fell to chance.** At 50% of capacity, RS AUC went from 0.988 (keyed) to 0.500, chi-square from 0.618 to 0.518, and the prefix scan from 0.734 to 0.563. On the matched images RS reads a median rate of 0.015 at 50% of capacity, the same as the 0.016 it reads on clean covers. It sees nothing at all.
- **The built in verdict flagged 8.0% to 10.0% of matched images** at every payload size from 5% to 100%, against 8.7% of clean images. That is the false positive rate, not detection.
- **Why:** replacing a low bit moves a value only inside its pair (2k, 2k+1), and chi-square and RS are both built on that asymmetry. A ±1 step crosses into the next pair half the time, so the asymmetry is gone. Detectors aimed at LSB matching exist (histogram characteristic function methods, for example) and are not implemented here.

**Keyed mode** (phase 11) fixed what it was built to fix and nothing else:

- **Signature: 100% to 0%.** Sequential output carries a plaintext 22 byte header at the start of the low bits, so the signature check found every image at every size. Keyed output has no plaintext header, and the check found none of the 1500 keyed images. Its AUC is exactly 0.500.
- **Prefix scan: lost its length estimate.** It works by finding where a message that starts at the beginning of the image ends. Scattered bits have no end. At 25% of capacity its true positive rate fell from 48.7% to 12.7%, and at 50% from 99.3% to 32.0%. Its median length error at 50% went from 0.170 to 0.390, which is no estimate at all.
- **RS: no better for the defender, slightly worse.** RS was designed for randomly scattered LSB replacement, and scattering made it more accurate. At 50% of capacity its AUC went from 0.978 to 0.988, its true positive rate from 92.7% to 100%, and its median length error from 0.069 to 0.019. Keyed mode still replaces low bits, and that is the asymmetry RS measures. Hiding the location of the bits does not hide the fact that they were replaced. This is why phase 12 changes how bits are written, not where.
- **The built in verdict** still flags 100% of keyed images at 50% of capacity and above, because RS does. At 25% it fell from 70.0% to 38.7%, and at 5% from 14.0% to 10.0%, against 8.7% on clean images.

The sequential results, which phase 10 measured and which this run reproduced exactly:

- The signature check finds 100% of sequential output with no false positives, at every payload size, because the header sits in plaintext at the start of the low bits. Version 1 encryption did not change that, since its header was plaintext too.
- Without the signature, the best test is the chi-square prefix scan. With the threshold set to flag 5% of clean images, it caught 99.3% of images carrying 50% of capacity, 48.7% at 25%, and 6.7% at 5%, which is about the same as flagging at random.
- RS separates clean from stego images better than the scan at low rates by AUC, but a few heavily textured clean photos give it very large readings (up to 2.05), and that tail forces its threshold up to 0.30. At a 5% false positive rate it only catches 7.3% of images at 5% capacity.
- Chi-square on the whole image is close to useless until the whole image is embedded. Its AUC is 0.50 to 0.62 from 5% to 50% of capacity, and 1.000 at 100%.
- The built in verdict, without the signature, wrongly flagged 8.7% of the clean images it was scored on.

## Method

**Signature.** Reads the first 22 bytes of low bits in embedding order and checks for a header that `format_parse_header` accepts.

**Chi-square attack** (A. Westfeld and A. Pfitzmann, "Attacks on Steganographic Systems", Information Hiding 1999). Replacing low bits with random bits only moves a value within its pair (2k, 2k+1), so the two counts of each pair converge. For the 256 byte value counts `n`, the statistic is the sum over pairs of `(n[2k] - e)^2 / e` with `e = (n[2k] + n[2k+1]) / 2`, over pairs with `e >= 5` (smaller pairs are dropped, not merged), with the number of pairs used minus one degrees of freedom. The p value is `1 - P(df/2, X/2)`, where `P` is the regularized lower incomplete gamma function, which `src/detect.c` computes with the series for `x < a + 1` and a continued fraction otherwise. The tests check it against SciPy to a relative error of 1e-10. Because Westfeld counts only the even member of each pair, the statistic is half the usual two cell chi-square. On an embedded image p therefore sits close to 1, rather than being spread evenly between 0 and 1.

**Prefix scan.** The same test on the first 1%, 2%, ... 100% of the pixel bytes in the order the sequential encoder writes them. The length estimate is the last prefix before p first drops below 0.5. The detector does not know the keyed order (that needs the password), so on keyed images it scans in the same plain order.

**RS analysis** (J. Fridrich, M. Goljan and R. Du, "Reliable Detection of LSB Steganography in Color and Grayscale Images", ACM Workshop on Multimedia and Security 2001). Each colour channel is cut into non overlapping groups of 4 horizontally adjacent pixels. Groups never cross a row. The smoothness of a group is `f(x) = sum |x[i+1] - x[i]|`. The mask `M = [0, 1, 1, 0]` applies `F1` (`x ^ 1`) to the middle two pixels, and `-M` applies `F-1` (`((x + 1) ^ 1) - 1`). A group is regular if the flip makes it noisier, and singular if it makes it smoother. With `d0 = R_M - S_M` on the image, `d1` the same on the image with every low bit flipped, and `d-0`, `d-1` the same for `-M`, the rate comes from the smaller root of `2(d1 + d0) z^2 + (d-0 - d-1 - d1 - 3 d0) z + d0 - d-0 = 0` as `p = z / (z - 1/2)`. Counts from all three channels are pooled for the combined estimate. The paper also uses other group shapes. This one is the simplest, and I have not measured whether another shape does better.

I checked the C against a separate NumPy version of the same method on four photos, and every per channel rate matched to four decimal places. That shows the C does what I meant it to do, not that what I meant is what the paper meant. The plan was also to cross check against Aletheia, the open source steganalysis toolkit. That has **not been done**: Aletheia's RS uses 3 by 3 overlapping windows, so its numbers are not directly comparable anyway.

## Dataset

- **Covers:** 512 by 512 centre crops of the first 300 images (`0001.png` to `0300.png`) of the DIV2K training set (E. Agustsson and R. Timofte, NTIRE 2017), saved as 24 bit BMP with ImageMagick. `eval/fetch_covers.sh` downloads them, checks every source PNG against `eval/div2k_train_hr.sha256`, and crops them. The images themselves are not in the repo.
- **Payloads:** random bytes, at 0 (clean), 5, 10, 25, 50 and 100% of what `steg capacity` reports. Encrypted payloads look random, so this is the realistic case, and text would be easier to detect. Each payload comes from a fixed seed, so a rerun hides the same bytes.
- **Methods:** each cover gets every rate three times, with a plain `steg encode` (sequential), with `steg encode --encrypt` (keyed) and with `steg encode --encrypt --method match` (matched). The password is fixed. `steg capacity --encrypt` gives the same number as plain capacity minus 56 bytes, and the same payload bytes are used for all three. The share of low bits used is a little higher for the keyed methods (5.1% against 5.0% at 5%) because it also counts the salt, length block and tag. Sequential with matching is not measured. Its plaintext header gives it away to the signature check whatever the statistics say.
- **Repeatability:** the sequential tables are identical from run to run, and identical to the phase 10 run. Keyed mode draws a fresh salt on every encode, so its bits land in different places each run and its numbers move a little. Over four runs, the keyed true positive rates of the single tests moved by up to 2.7 points at 5% to 50% of capacity, and the built in verdict by up to 3.3 points (38.0% to 41.3% at 25%). RS at 100% moved more (AUC 0.497 to 0.609), because about half of those images have no RS estimate and which half changes. Matched mode was measured once. The tables below are from the last run.
- **Split:** thresholds are picked on the 150 even numbered covers and every rate is reported on the 150 odd numbered ones. The 5% false positive threshold is the smallest score that at most 5% of the clean training covers exceed.

## Results

<!-- results start -->
Measured on 300 covers, 150 used to pick thresholds and 150 to report on. Generated by `make eval`.

### before and after, the same covers and payloads

TPR is at the 5% false positive threshold picked on the clean training half, the verdict is the built in one without the signature check, scan error is the median absolute error of the length estimate over all covers.

| share of capacity | signature, seq | signature, keyed | scan TPR, seq | scan TPR, keyed | scan error, seq | scan error, keyed | RS AUC, seq | RS AUC, keyed | RS TPR, seq | RS TPR, keyed | verdict, seq | verdict, keyed |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 5% | 100.0% | 0.0% | 6.7% | 4.0% | 0.070 | 0.051 | 0.726 | 0.751 | 7.3% | 6.0% | 14.0% | 10.0% |
| 10% | 100.0% | 0.0% | 10.0% | 6.7% | 0.090 | 0.091 | 0.802 | 0.827 | 8.7% | 9.3% | 18.7% | 15.3% |
| 25% | 100.0% | 0.0% | 48.7% | 12.7% | 0.120 | 0.211 | 0.914 | 0.945 | 30.0% | 29.3% | 70.0% | 38.7% |
| 50% | 100.0% | 0.0% | 99.3% | 32.0% | 0.170 | 0.390 | 0.978 | 0.988 | 92.7% | 100.0% | 100.0% | 100.0% |
| 100% | 100.0% | 0.0% | 100.0% | 99.3% | 0.000 | 0.000 | 0.483 | 0.517 | 48.7% | 52.0% | 100.0% | 100.0% |

### sequential, plain encode

**ROC AUC, clean against stego, report half**

| share of capacity | share of low bits used | signature | chi-square p | prefix scan length | rs rate |
|---|---|---|---|---|---|
| 5% | 5.0% | 1.000 | 0.504 | 0.780 | 0.726 |
| 10% | 10.0% | 1.000 | 0.514 | 0.877 | 0.802 |
| 25% | 25.0% | 1.000 | 0.548 | 0.966 | 0.914 |
| 50% | 50.0% | 1.000 | 0.622 | 0.987 | 0.978 |
| 100% | 100.0% | 1.000 | 1.000 | 1.000 | 0.483 |

**True positive rate at a threshold that flags 5% of the clean training half**

| share of capacity | signature | chi-square p | prefix scan length | rs rate |
|---|---|---|---|---|
| 5% | 100.0% | 6.0% | 6.7% | 7.3% |
| 10% | 100.0% | 8.0% | 10.0% | 8.7% |
| 25% | 100.0% | 14.7% | 48.7% | 30.0% |
| 50% | 100.0% | 28.7% | 99.3% | 92.7% |
| 100% | 100.0% | 100.0% | 100.0% | 48.7% |
| false positives on the clean report half | 0.0% | 5.3% | 3.3% | 5.3% |
| threshold | 0.0000 | 0.0000 | 0.3600 | 0.2988 |

**The built in verdict without the signature check** (chi-square p >= 0.95, or prefix scan > 0.36, or RS > 0.3), report half

| share of capacity | flagged |
|---|---|
| 5% | 14.0% |
| 10% | 18.7% |
| 25% | 70.0% |
| 50% | 100.0% |
| 100% | 100.0% |
| clean (false positives) | 8.7% |

**Length estimates, all covers**

| share of capacity | rs mean abs error | rs median abs error | rs with no estimate | scan mean abs error | scan median abs error |
|---|---|---|---|---|---|
| 5% | 0.083 | 0.023 | 0 | 0.117 | 0.070 |
| 10% | 0.084 | 0.033 | 0 | 0.134 | 0.090 |
| 25% | 0.091 | 0.054 | 0 | 0.180 | 0.120 |
| 50% | 0.103 | 0.069 | 0 | 0.206 | 0.170 |
| 100% | 0.047 | 0.045 | 142 | 0.007 | 0.000 |

### keyed, encode --encrypt

**ROC AUC, clean against stego, report half**

| share of capacity | share of low bits used | signature | chi-square p | prefix scan length | rs rate |
|---|---|---|---|---|---|
| 5% | 5.1% | 0.500 | 0.504 | 0.514 | 0.751 |
| 10% | 10.1% | 0.500 | 0.511 | 0.534 | 0.827 |
| 25% | 25.1% | 0.500 | 0.525 | 0.608 | 0.945 |
| 50% | 50.0% | 0.500 | 0.618 | 0.734 | 0.988 |
| 100% | 100.0% | 0.500 | 1.000 | 0.996 | 0.517 |

**True positive rate at a threshold that flags 5% of the clean training half**

| share of capacity | signature | chi-square p | prefix scan length | rs rate |
|---|---|---|---|---|
| 5% | 0.0% | 6.0% | 4.0% | 6.0% |
| 10% | 0.0% | 7.3% | 6.7% | 9.3% |
| 25% | 0.0% | 10.0% | 12.7% | 29.3% |
| 50% | 0.0% | 28.0% | 32.0% | 100.0% |
| 100% | 0.0% | 100.0% | 99.3% | 52.0% |
| false positives on the clean report half | 0.0% | 5.3% | 3.3% | 5.3% |
| threshold | 0.0000 | 0.0000 | 0.3600 | 0.2988 |

**The built in verdict without the signature check** (chi-square p >= 0.95, or prefix scan > 0.36, or RS > 0.3), report half

| share of capacity | flagged |
|---|---|
| 5% | 10.0% |
| 10% | 15.3% |
| 25% | 38.7% |
| 50% | 100.0% |
| 100% | 100.0% |
| clean (false positives) | 8.7% |

**Length estimates, all covers**

| share of capacity | rs mean abs error | rs median abs error | rs with no estimate | scan mean abs error | scan median abs error |
|---|---|---|---|---|---|
| 5% | 0.082 | 0.021 | 0 | 0.084 | 0.051 |
| 10% | 0.079 | 0.021 | 0 | 0.109 | 0.091 |
| 25% | 0.068 | 0.022 | 0 | 0.200 | 0.211 |
| 50% | 0.048 | 0.019 | 0 | 0.346 | 0.390 |
| 100% | 0.044 | 0.044 | 145 | 0.003 | 0.000 |

### keyed with lsb matching, encode --encrypt --method match

**ROC AUC, clean against stego, report half**

| share of capacity | share of low bits used | signature | chi-square p | prefix scan length | rs rate |
|---|---|---|---|---|---|
| 5% | 5.1% | 0.500 | 0.500 | 0.502 | 0.495 |
| 10% | 10.1% | 0.500 | 0.500 | 0.507 | 0.500 |
| 25% | 25.1% | 0.500 | 0.501 | 0.526 | 0.501 |
| 50% | 50.0% | 0.500 | 0.518 | 0.563 | 0.500 |
| 100% | 100.0% | 0.500 | 0.501 | 0.564 | 0.421 |

**True positive rate at a threshold that flags 5% of the clean training half**

| share of capacity | signature | chi-square p | prefix scan length | rs rate |
|---|---|---|---|---|
| 5% | 0.0% | 5.3% | 3.3% | 5.3% |
| 10% | 0.0% | 5.3% | 4.7% | 5.3% |
| 25% | 0.0% | 5.3% | 4.7% | 4.0% |
| 50% | 0.0% | 8.7% | 5.3% | 4.7% |
| 100% | 0.0% | 5.3% | 7.3% | 2.7% |
| false positives on the clean report half | 0.0% | 5.3% | 3.3% | 5.3% |
| threshold | 0.0000 | 0.0000 | 0.3600 | 0.2988 |

**The built in verdict without the signature check** (chi-square p >= 0.95, or prefix scan > 0.36, or RS > 0.3), report half

| share of capacity | flagged |
|---|---|
| 5% | 8.0% |
| 10% | 10.0% |
| 25% | 8.7% |
| 50% | 9.3% |
| 100% | 10.0% |
| clean (false positives) | 8.7% |

**Length estimates, all covers**

| share of capacity | rs mean abs error | rs median abs error | rs with no estimate | scan mean abs error | scan median abs error |
|---|---|---|---|---|---|
| 5% | 0.088 | 0.048 | 0 | 0.080 | 0.051 |
| 10% | 0.112 | 0.092 | 0 | 0.097 | 0.091 |
| 25% | 0.222 | 0.238 | 0 | 0.195 | 0.221 |
| 50% | 0.451 | 0.485 | 0 | 0.397 | 0.450 |
| 100% | 0.964 | 0.990 | 0 | 0.885 | 0.950 |

**RS on the 300 clean covers**: median +0.016, mean +0.078, 95th percentile +0.299, range -0.181 to +2.047, 7 above 0.5. `steg detect` called 27 of the 300 clean covers evidence (both halves, so this includes the covers the thresholds were picked on).
<!-- results end -->

![ROC AUC by payload size](detection.png)

![prefix scan of one cover](scan.png)

The scan chart shows the cover whose length estimate at 25% has the median error for sequential embedding, not a hand picked one (DIV2K 0159). The clean scan stays near p = 1 for the first few percent of the image, because that strip of the photo happens to have evenly matched pairs on its own, then falls. The sequential scan stays near 1 past the end of the message at 25% and only drops below 0.5 at about 38%. The clean pixels after the message have to outweigh the message before the cumulative test notices them. The keyed scan, with the same payload, falls almost exactly where the clean one does. A quarter of the low bits in every prefix were replaced, which is not enough to even out the pairs, so the scan sees nothing that looks like a message and has no end to find.

## Reading the results

**The chi-square threshold is 0.** The whole image p was 0 to printed precision for more than 95% of the clean training covers, so the 5% threshold lands on 0 and anything above it counts. This is why chi-square shows a 6% true positive rate at 5% capacity: it is just its own false positive rate. The built in verdict keeps chi-square at 0.95, where it flagged none of the 300 clean covers and all of the 100% ones.

**RS at 100% falls to an AUC of 0.48.** That is not RS getting worse. For 142 of the 300 fully embedded images the quadratic has no real root, because the image and its flipped copy are statistically the same and the curve flattens out. The harness scores a missing estimate as not suspicious. Treating it as suspicious instead would also be a choice, and I did not want a choice like that to raise the number.

**RS is less accurate here than in the paper.** Its median error is 0.023 to 0.069 depending on the rate, but the mean is 0.083 to 0.103, pulled up by a long tail. On the clean covers the median reading is +0.016, while 7 covers read above 0.5 and the highest reads 2.05. The two worst, 0189 (a close up of hair) and 0063 (peacock feathers), are covered edge to edge in fine high contrast texture. My reading, which I have not tested, is that flipping a low bit barely changes how smooth a group is in texture like that. The regular and singular counts would then carry very little signal, and small differences between them would blow up when the quadratic is solved. The paper's own images are mostly ordinary photos. This tail is also what forces the 0.30 threshold, and that threshold is the main reason RS looks weak at a fixed false positive rate even though its AUC is good.

**The prefix scan is biased long.** It overshoots on most images, by a median of 0.07 to 0.17 of the image depending on the rate. The cumulative test needs a fair amount of clean data mixed in before p falls, and on images with naturally even pairs it never does. At 100% it is exact, because there is nothing after the message.

**Why RS gets better on keyed images.** RS compares how groups of 4 pixels react to flipping low bits, and the formula it solves assumes the replaced bits are spread evenly over the image. Sequential embedding breaks that assumption: at 25% the bottom quarter of the image is fully embedded and the rest is clean, so RS is fitting one rate to two very different regions. Keyed embedding is exactly the case the method was derived for, and its median error drops to about 0.02 at every rate from 5% to 50%. The tail on textured clean covers is unchanged, because it comes from the covers, not the embedding, so the threshold stays at 0.30 and low rates stay hard to flag at a 5% false positive rate.

**RS reads nothing on matched images.** Its median length error at 100% is 0.990: it reads about 0 on images whose every low bit was written. My reading of why: RS works because replacement and the `F1` flip it applies are the same operation, values swapping inside their pairs, so the regular and singular counts shift in a way that depends on how many bits were replaced. When matching changes a value, half the time it steps into the neighbouring pair (2k to 2k−1) instead of making that swap (2k to 2k+1), and the counts end up looking like an untouched cover's.

**Why the prefix scan keeps a trace.** Its AUC on matched images is 0.563 at 50% and 100% of capacity, slightly above chance, while whole image chi-square stays at 0.50 to 0.52. With 150 images per side that is a small effect, and I have not looked into where it comes from.

**What keyed mode does protect.** Without the password, nothing in the image says it was made by this tool, nothing gives the length, and `steg decode` answers the same for a keyed image as for a clean one. What remains is a statistical signal that some low bits were replaced, which RS picks up from about 25% of capacity. A small keyed message (5% of capacity) is flagged about as often as a clean image.

**The combined verdict trades false positives for coverage.** Three tests, each tuned to about 5% false positives on their own, together flagged 8.7% of the clean report half and 27 of all 300 clean covers. That is what the thresholds in `src/detect.h` currently give. A tool meant for real screening would need a lower false positive rate, and these thresholds would catch less.

## What this does not show

- **One dataset.** DIV2K images were downscaled from larger photos and some may have JPEG history. Raw camera images, screenshots and synthetic images will behave differently, and RS in particular depends a lot on texture.
- **Chance against these detectors is not undetectable.** All four detectors here are blind to LSB matching by design. Detectors built for it (histogram characteristic function methods, calibrated variants, trained classifiers) are known to find it, especially at high rates. None of them is implemented or measured here.
- **The detector does not know the keyed order.** That is the realistic case for an attacker without the password, but a detector built for scattered embedding (RS is one) is exactly what keyed mode cannot hide from.
- **Small numbers.** Each rate is reported on 150 images, so a true positive rate near 50% has a standard error of about 4 percentage points. Differences of a few points between rows mean little.
- **Thresholds from 150 images.** A 5% false positive threshold set on 150 clean images rests on its top 7 or 8 scores, so the measured false positive rates (3.3% to 5.3%) bounce around the target.
- **No external cross check yet.** See the note on Aletheia under Method.
- **Not the state of the art.** Chi-square and RS are from 1999 and 2001. Later detectors (sample pair analysis, weighted stego image analysis, trained classifiers) do better against LSB replacement. This page measures the two classic ones I implemented.

## Reproducing it

```
sudo apt install imagemagick python3-matplotlib
make eval
```

`make eval` builds `steg`, downloads DIV2K (about 3.5 GB, kept in `build/eval/` for the next run, or wherever `COVERS=` points), crops the covers, runs about 4800 detections and 4500 encodes, two thirds of them keyed, rewrites the results section and the closing table of this file between their markers, and redraws both charts. It took about two minutes on four cores after the download, most of it the 3000 Argon2id key derivations for the keyed encodes.

## Every method against every detector

<!-- summary start -->
ROC AUC on the report half, 0.5 is chance.

| method | signature, 10% | signature, 50% | chi-square p, 10% | chi-square p, 50% | prefix scan length, 10% | prefix scan length, 50% | rs rate, 10% | rs rate, 50% |
|---|---|---|---|---|---|---|---|---|
| sequential, plain encode | 1.000 | 1.000 | 0.514 | 0.622 | 0.877 | 0.987 | 0.802 | 0.978 |
| keyed, encode --encrypt | 0.500 | 0.500 | 0.511 | 0.618 | 0.534 | 0.734 | 0.827 | 0.988 |
| keyed with lsb matching, encode --encrypt --method match | 0.500 | 0.500 | 0.500 | 0.518 | 0.507 | 0.563 | 0.500 | 0.500 |
<!-- summary end -->
