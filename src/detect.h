#ifndef DETECT_H
#define DETECT_H

#include <stddef.h>
#include <stdint.h>

#include "image.h"
#include "status.h"

/*
 * detect.h
 *
 * steganalysis, looking at a bmp nobody told us anything about and
 * estimating whether its low bits hold hidden data and how much
 *
 * three detectors, from cheapest to most general
 *
 * signature   reads the first 22 bytes of low bits and checks for a
 *             valid steg header, it only finds this tool's own output
 *             but it finds all of it, because the header is plaintext
 *
 * chi-square  westfeld and pfitzmann 1999, replacing low bits with
 *             random bits pulls the counts of 2k and 2k+1 towards each
 *             other, the test measures how equal those pairs are
 *
 * rs          fridrich, goljan and du 2001, flipping low bits changes
 *             how smooth small groups of pixels are in a way that
 *             depends on how many low bits were already replaced,
 *             which gives an estimate of the embedding rate
 *
 * nothing in here allocates, every buffer comes from the caller, so a
 * hostile image cannot make the detector ask for memory
 */

// how many pixel bytes make up one rs group
#define DETECT_RS_GROUP 4

// the prefix scan the cli runs when nobody asks for a different one
#define DETECT_SCAN_STEPS 100

// what the signature check found
typedef struct
{
    // the first four bytes of low bits spell STEG
    int has_magic;

    // the whole 22 byte header parses and fits in the image
    int header_valid;

    // only set when header_valid is, header plus name plus payload
    size_t hidden_bytes;

} DetectSignature;

// chi-square over one set of byte counts
typedef struct
{
    // the westfeld statistic, sum over pairs of (n[2k] - e)^2 / e
    double statistic;

    // pairs with an expected count of at least 5, the others are dropped
    unsigned int pairs;

    // 1 - chi2_cdf(statistic, pairs - 1), near 1 means the pairs look
    // equalized, which is what embedding does, -1 when fewer than two
    // pairs were usable and there is nothing to test
    double p;

} DetectChi;

// rs counts for one mask, as fractions of all groups
typedef struct
{
    double regular;
    double singular;

} DetectRsCounts;

// rs result for one channel, or for all three pooled together
typedef struct
{
    // groups counted, zero when the image is narrower than one group
    size_t groups;

    // r and s for m and -m, on the image and on the image with every
    // low bit flipped
    DetectRsCounts m;
    DetectRsCounts minus_m;
    DetectRsCounts flipped_m;
    DetectRsCounts flipped_minus_m;

    // estimated fraction of low bits that were replaced, 0 to 1 in
    // theory, slightly outside that on real images because of noise
    double rate;

    // zero when the quadratic had no real root or there were no groups,
    // which is normal close to 100% embedding, where the image and its
    // flipped copy look alike and the quadratic flattens out, chi-square
    // is the test that catches those images
    int valid;

} DetectRs;

typedef struct
{
    // pixel bytes the detector looked at, padding not included
    size_t samples;

    DetectSignature signature;

    // chi-square over every sample in embedding order
    DetectChi chi;

    // the prefix scan length estimate, the fraction of samples before
    // the scan p first drops under DETECT_SCAN_THRESHOLD, 0 to 1, and 0
    // when no prefix had enough data for a chi-square
    double scan_fraction;

    // the same estimate turned into payload bytes, scan_fraction times
    // samples divided by 8
    size_t scan_bytes;

    // blue, green, red in that order, which is how a bmp stores them
    DetectRs rs[3];

    // all three channels pooled into one set of counts
    DetectRs rs_combined;

} DetectReport;

// a scan step whose p is under this ends the hidden part
#define DETECT_SCAN_THRESHOLD 0.5

/*
 * the thresholds detect_verdict uses, an image counts as evidence when
 * the chi-square p is at least DETECT_CHI_THRESHOLD, the prefix scan
 * runs past DETECT_SCAN_FRACTION_THRESHOLD of the samples, or the
 * pooled rs estimate is above DETECT_RS_THRESHOLD
 *
 * the scan and rs values are the ones make eval picked on the even
 * numbered half of 300 div2k photos so that each flags 5% of clean
 * images, docs/DETECTION.md has how often they are wrong on the other
 * half, chi-square is left at 0.95, where it flagged none of the 300
 */
#define DETECT_CHI_THRESHOLD 0.95
#define DETECT_SCAN_FRACTION_THRESHOLD 0.36
#define DETECT_RS_THRESHOLD 0.30

// which test, if any, made detect_verdict call an image suspicious
typedef enum
{
    DETECT_NONE = 0,
    DETECT_BY_SIGNATURE,
    DETECT_BY_CHI,
    DETECT_BY_SCAN,
    DETECT_BY_RS

} DetectReason;

/*
 * the regularized lower incomplete gamma function p(a, x), the
 * series for x < a + 1 and the continued fraction otherwise, as in
 * numerical recipes chapter 6.2
 *
 * returns -1 for a <= 0 or x < 0, which no caller should pass
 */
double detect_gamma_p(double a, double x);

// the chi-square cdf with df degrees of freedom, p(df / 2, x / 2)
double detect_chi2_cdf(double x, double df);

// westfeld's chi-square over a histogram of the 256 byte values
DetectChi detect_chi_square(const uint64_t counts[256]);

// looks for this tool's header at the start of the low bits
StegStatus detect_signature(const Image *image, DetectSignature *out);

/*
 * chi-square on the first 1/steps, 2/steps, ... steps/steps of the
 * samples in the order the encoder writes them, out_p needs room for
 * steps values and gets the p of each prefix, or -1 where there was
 * not enough data
 *
 * out_fraction, if not null, gets the length estimate described in
 * DetectReport
 */
StegStatus detect_chi_scan(const Image *image,
                           size_t steps,
                           double *out_p,
                           double *out_fraction);

// rs analysis of one channel, 0 blue, 1 green, 2 red
StegStatus detect_rs(const Image *image, unsigned int channel, DetectRs *out);

// rs analysis with the counts of all three channels pooled
StegStatus detect_rs_combined(const Image *image, DetectRs *out);

/*
 * runs everything above, scan_p has to hold DETECT_SCAN_STEPS values
 * and gets the scan, it can be null if the caller does not want it
 */
StegStatus steg_detect(const Image *image, DetectReport *out, double *scan_p);

/*
 * the first test that fires decides, signature, then the chi-square
 * p, then the prefix scan, then the pooled rs estimate
 */
DetectReason detect_verdict(const DetectReport *report);

#endif
