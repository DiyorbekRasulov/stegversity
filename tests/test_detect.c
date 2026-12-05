#include <criterion/criterion.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "bmp_helper.h"
#include "decode.h"
#include "detect.h"
#include "encode.h"
#include "fileio.h"
#include "steg.h"

// every existing test here is about replacing the low bit
static const EmbedMethod replace = { 0 };

/*
 * test_detect.c
 *
 * the maths is checked against reference values worked out once with
 * scipy, the detectors against images where the right answer is known,
 * either because the test built them or because it embedded into a
 * real photo at a rate it chose
 *
 * every random number comes from a fixed seed, so a failure here is the
 * same failure every time it runs
 */

#define PHOTO "tests/fixtures/photo.bmp"

/* xorshift32, small and the same on every platform, unlike rand */
static uint32_t next_random(uint32_t *state)
{
    uint32_t x = *state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    *state = x;

    return x;
}

static Image *load_photo(void)
{
    Image *image = NULL;

    cr_assert_eq(load_image(PHOTO, &image), STEG_OK, "run make test from the top of the repo");

    return image;
}

/* replaces the low bit of roughly rate of all pixel bytes, spread at random */
static void scatter_bits(Image *image, double rate, uint32_t seed)
{
    uint32_t state = seed;
    size_t total = image_usable_bytes(image);
    uint32_t cutoff = (uint32_t)(rate * 4294967295.0);

    for (size_t i = 0; i < total; i++)
    {
        uint32_t chosen = next_random(&state);
        uint32_t bit = next_random(&state) & 1u;

        if (chosen <= cutoff)
        {
            uint8_t *byte = image_byte_at(image, i);

            *byte = (uint8_t)((*byte & 0xFEu) | bit);
        }
    }
}

/* a bmp whose every pixel byte is a random even number */
static Image *even_image(uint32_t width, uint32_t height, uint32_t seed)
{
    size_t size = 0;
    uint8_t *file = bmp_make(width, height, 0, 54, 0, &size);
    Image *image = NULL;

    cr_assert_not_null(file);
    cr_assert_eq(bmp_parse(file, size, &image), STEG_OK);

    free(file);

    uint32_t state = seed;

    for (size_t i = 0; i < image_usable_bytes(image); i++)
    {
        *image_byte_at(image, i) = (uint8_t)(next_random(&state) & 0xFEu);
    }

    return image;
}

/* writes count random bytes into the first count * 8 low bits */
static void embed_prefix(Image *image, size_t count, uint32_t seed)
{
    uint8_t *blob = malloc(count);
    uint32_t state = seed;

    cr_assert_not_null(blob);

    for (size_t i = 0; i < count; i++)
    {
        blob[i] = (uint8_t)next_random(&state);
    }

    cr_assert_eq(encode_data(image, blob, count, &replace), STEG_OK);

    free(blob);
}

typedef struct
{
    double a;
    double x;
    double expected;

} GammaCase;

Test(detect, gamma_p_matches_scipy)
{
    /* scipy.special.gammainc(a, x), scipy 1.16 */
    static const GammaCase cases[] = {
        { 0.5, 0.1, 0.34527915398142317 },
        { 0.5, 2.0, 0.95449973610364147 },
        { 1.0, 1.0, 0.63212055882855767 },
        { 3.0, 2.5, 0.45618688411667035 },
        { 10.0, 5.0, 0.031828057306204811 },
        { 10.0, 15.0, 0.9301463393005901 },
        { 63.5, 50.0, 0.03680210462803344 },
        { 63.5, 80.0, 0.97472876682428722 },
        { 63.0, 30.0, 1.0056473835558156e-07 },
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        double got = detect_gamma_p(cases[i].a, cases[i].x);

        /* relative, so the tiny value in the last case is held to the same standard */
        cr_assert(fabs(got - cases[i].expected) <= 1e-10 * cases[i].expected + 1e-15,
                  "p(%g, %g) gave %.17g, scipy says %.17g", cases[i].a, cases[i].x, got,
                  cases[i].expected);
    }
}

Test(detect, chi2_cdf_matches_scipy)
{
    /* scipy.stats.chi2.cdf(x, df), scipy 1.16 */
    static const GammaCase cases[] = {
        { 1.0, 3.84, 0.94995647875129485 },
        { 127.0, 127.0, 0.51668931854679256 },
        { 126.0, 60.0, 1.0056473835558156e-07 },
        { 126.0, 200.0, 0.999970037708103 },
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        double got = detect_chi2_cdf(cases[i].x, cases[i].a);

        cr_assert(fabs(got - cases[i].expected) <= 1e-10 * cases[i].expected + 1e-15,
                  "cdf(%g, df %g) gave %.17g, scipy says %.17g", cases[i].x, cases[i].a, got,
                  cases[i].expected);
    }
}

Test(detect, gamma_p_refuses_impossible_arguments)
{
    cr_assert_eq(detect_gamma_p(0.0, 1.0), -1.0);
    cr_assert_eq(detect_gamma_p(-1.0, 1.0), -1.0);
    cr_assert_eq(detect_gamma_p(1.0, -1.0), -1.0);
    cr_assert_eq(detect_gamma_p(NAN, 1.0), -1.0);
    cr_assert_eq(detect_gamma_p(1.0, 0.0), 0.0);
}

Test(detect, equal_pairs_look_embedded)
{
    uint64_t counts[256];

    for (int i = 0; i < 256; i++)
    {
        counts[i] = 1000;
    }

    DetectChi chi = detect_chi_square(counts);

    cr_assert_eq(chi.pairs, 128);
    cr_assert_float_eq(chi.statistic, 0.0, 1e-12);
    cr_assert_float_eq(chi.p, 1.0, 1e-12);
}

Test(detect, all_even_values_look_clean)
{
    uint64_t counts[256];

    for (int i = 0; i < 256; i++)
    {
        counts[i] = i % 2 == 0 ? 1000 : 0;
    }

    DetectChi chi = detect_chi_square(counts);

    cr_assert_eq(chi.pairs, 128);
    cr_assert_lt(chi.p, 1e-12);
}

Test(detect, small_pairs_are_dropped)
{
    uint64_t counts[256];

    memset(counts, 0, sizeof(counts));

    /* an expected count of 4.5 is dropped, 5 is kept */
    counts[0] = 9;
    counts[2] = 5;
    counts[3] = 5;
    counts[4] = 10;

    DetectChi chi = detect_chi_square(counts);

    cr_assert_eq(chi.pairs, 2);
    cr_assert_float_eq(chi.statistic, 5.0, 1e-12);

    /* one usable pair leaves no degrees of freedom, so there is no p */
    counts[4] = 0;
    chi = detect_chi_square(counts);

    cr_assert_eq(chi.pairs, 1);
    cr_assert_eq(chi.p, -1.0);
}

Test(detect, clean_photo_shows_no_evidence)
{
    Image *image = load_photo();
    DetectReport report;

    cr_assert_eq(steg_detect(image, &report, NULL), STEG_OK);

    cr_assert_eq(report.samples, 256u * 256u * 3u);
    cr_assert_eq(report.signature.has_magic, 0);
    cr_assert_eq(report.signature.header_valid, 0);
    cr_assert_lt(report.chi.p, 0.01);
    cr_assert_lt(report.scan_fraction, 0.05);
    cr_assert(report.rs_combined.valid);
    cr_assert_lt(fabs(report.rs_combined.rate), 0.03, "rs said %f", report.rs_combined.rate);
    cr_assert_eq(detect_verdict(&report), DETECT_NONE);

    free_image(image);
}

Test(detect, signature_finds_our_own_header)
{
    uint8_t *file = NULL;
    size_t size = 0;
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;
    Image *image = NULL;
    DetectReport report;

    cr_assert_eq(read_file(PHOTO, &file, &size), STEG_OK);
    cr_assert_eq(steg_encode(file, size, (const uint8_t *)"hello", 5, PAYLOAD_TEXT, "a.txt",
                             &encoded, &encoded_size),
                 STEG_OK);
    cr_assert_eq(bmp_parse(encoded, encoded_size, &image), STEG_OK);
    cr_assert_eq(steg_detect(image, &report, NULL), STEG_OK);

    cr_assert(report.signature.has_magic);
    cr_assert(report.signature.header_valid);
    cr_assert_eq(report.signature.hidden_bytes, (size_t)FORMAT_HEADER_SIZE + 5 + 5);
    cr_assert_eq(detect_verdict(&report), DETECT_BY_SIGNATURE);

    free_image(image);
    free(encoded);
    free(file);
}

Test(detect, magic_without_a_valid_header_is_not_a_signature)
{
    Image *image = load_photo();
    DetectSignature signature;

    /* the magic, then a version this tool has never written */
    uint8_t fake[FORMAT_HEADER_SIZE] = { 'S', 'T', 'E', 'G', 99 };

    cr_assert_eq(encode_data(image, fake, sizeof(fake), &replace), STEG_OK);
    cr_assert_eq(detect_signature(image, &signature), STEG_OK);

    cr_assert(signature.has_magic);
    cr_assert_eq(signature.header_valid, 0);
    cr_assert_eq(signature.hidden_bytes, 0);

    free_image(image);
}

Test(detect, fully_embedded_photo_is_flagged_by_chi_square)
{
    Image *image = load_photo();
    DetectReport report;

    scatter_bits(image, 1.0, 12345);

    cr_assert_eq(steg_detect(image, &report, NULL), STEG_OK);

    cr_assert_eq(report.signature.header_valid, 0);
    cr_assert_gt(report.chi.p, 0.95, "chi p was %f", report.chi.p);
    cr_assert_eq(detect_verdict(&report), DETECT_BY_CHI);

    free_image(image);
}

Test(detect, rs_estimates_a_known_rate)
{
    static const double rates[] = { 0.1, 0.25, 0.5, 0.75 };

    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
    {
        Image *image = load_photo();
        DetectRs rs;

        scatter_bits(image, rates[i], 777);

        cr_assert_eq(detect_rs_combined(image, &rs), STEG_OK);
        cr_assert(rs.valid, "no estimate at rate %f", rates[i]);

        /* the clean photo already reads about -0.01, plus sampling noise */
        cr_assert_lt(fabs(rs.rate - rates[i]), 0.06, "rate %f estimated as %f", rates[i], rs.rate);

        free_image(image);
    }
}

Test(detect, prefix_scan_finds_where_the_message_ends)
{
    /* an image of only even values fails chi-square the moment it is not embedded */
    Image *image = even_image(200, 100, 99);
    size_t samples = image_usable_bytes(image);
    double scan[DETECT_SCAN_STEPS];
    double fraction = 0.0;

    /* 30% of the low bits, written from the start the way the encoder does */
    embed_prefix(image, samples * 3 / 10 / 8, 4242);

    cr_assert_eq(detect_chi_scan(image, DETECT_SCAN_STEPS, scan, &fraction), STEG_OK);

    /*
     * the scan runs a little long, a prefix has to take in a few
     * percent of clean samples before their imbalance outweighs the
     * equal pairs of the message, here that costs two steps
     */
    cr_assert(fraction >= 0.30 && fraction <= 0.35, "fraction %f", fraction);
    cr_assert_gt(scan[20], 0.5);
    cr_assert_lt(scan[60], 0.01);

    free_image(image);
}

Test(detect, prefix_scan_of_a_clean_image_ends_at_once)
{
    Image *image = even_image(200, 100, 5);
    double scan[10];
    double fraction = 1.0;

    cr_assert_eq(detect_chi_scan(image, 10, scan, &fraction), STEG_OK);
    cr_assert_float_eq(fraction, 0.0, 1e-12);

    free_image(image);
}

Test(detect, prefix_scan_rejects_bad_step_counts)
{
    Image *image = even_image(8, 8, 1);
    double scan[4];

    cr_assert_eq(detect_chi_scan(image, 0, scan, NULL), STEG_ERR_USAGE);
    cr_assert_eq(detect_chi_scan(image, 100001, scan, NULL), STEG_ERR_USAGE);
    cr_assert_eq(detect_chi_scan(image, 4, NULL, NULL), STEG_ERR_USAGE);
    cr_assert_eq(detect_chi_scan(NULL, 4, scan, NULL), STEG_ERR_USAGE);

    /* more steps than samples is allowed, the early steps just have no p */
    double many[400];

    cr_assert_eq(detect_chi_scan(image, 400, many, NULL), STEG_OK);
    cr_assert_eq(many[0], -1.0);

    free_image(image);
}

Test(detect, tiny_images_are_handled)
{
    /* one pixel, too small for a header, an rs group or a chi-square */
    size_t size = 0;
    uint8_t *file = bmp_make(1, 1, 0, 54, 0, &size);
    Image *image = NULL;
    DetectReport report;

    cr_assert_not_null(file);
    cr_assert_eq(bmp_parse(file, size, &image), STEG_OK);
    cr_assert_eq(steg_detect(image, &report, NULL), STEG_OK);

    cr_assert_eq(report.samples, 3);
    cr_assert_eq(report.signature.has_magic, 0);
    cr_assert_eq(report.chi.p, -1.0);
    cr_assert_float_eq(report.scan_fraction, 0.0, 1e-12);
    cr_assert_eq(report.rs_combined.groups, 0);
    cr_assert_eq(report.rs_combined.valid, 0);
    cr_assert_eq(detect_verdict(&report), DETECT_NONE);

    free_image(image);
    free(file);
}

Test(detect, refuses_null_and_bad_channels)
{
    Image *image = even_image(8, 8, 1);
    DetectReport report;
    DetectRs rs;
    DetectSignature signature;

    cr_assert_eq(steg_detect(NULL, &report, NULL), STEG_ERR_USAGE);
    cr_assert_eq(steg_detect(image, NULL, NULL), STEG_ERR_USAGE);
    cr_assert_eq(detect_rs(image, 3, &rs), STEG_ERR_USAGE);
    cr_assert_eq(detect_rs(NULL, 0, &rs), STEG_ERR_USAGE);
    cr_assert_eq(detect_rs_combined(image, NULL), STEG_ERR_USAGE);
    cr_assert_eq(detect_signature(NULL, &signature), STEG_ERR_USAGE);
    cr_assert_eq(detect_verdict(NULL), DETECT_NONE);

    free_image(image);
}

Test(detect, every_truncated_photo_fails_cleanly)
{
    uint8_t *file = NULL;
    size_t size = 0;

    cr_assert_eq(read_file(PHOTO, &file, &size), STEG_OK);

    /* every length a parser check could turn on, then a stride through the pixels */
    for (size_t length = 0; length < size; length += length < 200 ? 1 : 997)
    {
        Image *image = NULL;

        if (bmp_parse(file, length, &image) == STEG_OK)
        {
            DetectReport report;

            cr_assert_eq(steg_detect(image, &report, NULL), STEG_OK, "length %zu", length);
            free_image(image);
        }
    }

    free(file);
}

Test(detect, verdict_checks_each_threshold_in_order)
{
    DetectReport report;

    memset(&report, 0, sizeof(report));
    report.chi.p = -1.0;

    cr_assert_eq(detect_verdict(&report), DETECT_NONE);

    /* exactly at a threshold, scan and rs need to go over it */
    report.scan_fraction = DETECT_SCAN_FRACTION_THRESHOLD;
    report.rs_combined.valid = 1;
    report.rs_combined.rate = DETECT_RS_THRESHOLD;
    cr_assert_eq(detect_verdict(&report), DETECT_NONE);

    report.rs_combined.rate = DETECT_RS_THRESHOLD + 0.01;
    cr_assert_eq(detect_verdict(&report), DETECT_BY_RS);

    /* an rs rate with no valid estimate behind it does not count */
    report.rs_combined.valid = 0;
    cr_assert_eq(detect_verdict(&report), DETECT_NONE);

    report.scan_fraction = DETECT_SCAN_FRACTION_THRESHOLD + 0.01;
    cr_assert_eq(detect_verdict(&report), DETECT_BY_SCAN);

    report.chi.p = DETECT_CHI_THRESHOLD;
    cr_assert_eq(detect_verdict(&report), DETECT_BY_CHI);

    report.signature.header_valid = 1;
    cr_assert_eq(detect_verdict(&report), DETECT_BY_SIGNATURE);
}
