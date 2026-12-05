#include <math.h>
#include <string.h>

#include "decode.h"
#include "detect.h"
#include "format.h"

/*
 * detect.c
 *
 * every detector here walks the pixel bytes directly instead of going
 * through image_byte_at, the order is the same, row by row in memory
 * order with the padding skipped, which is the order the encoder
 * writes in, so the prefix scan sees the message first
 */

// the most steps a prefix scan may ask for, keeps step * samples well
// inside a size_t and is far more resolution than anyone can use
#define DETECT_SCAN_MAX_STEPS 100000u

// gamma_p stops once a term or a correction is this small
#define GAMMA_EPSILON 1e-15

// and gives up after this many iterations, which only happens for a
// far larger a than the 127 a chi-square over 128 pairs can reach
#define GAMMA_MAX_ITERATIONS 10000

// the continued fraction divides by this instead of by zero
#define GAMMA_TINY 1e-300

/* the series, converges quickly for x < a + 1 */
static double gamma_p_series(double a, double x)
{
    double term = 1.0 / a;
    double sum = term;
    double denominator = a;

    for (int i = 0; i < GAMMA_MAX_ITERATIONS; i++)
    {
        denominator += 1.0;
        term *= x / denominator;
        sum += term;

        if (fabs(term) < fabs(sum) * GAMMA_EPSILON)
        {
            break;
        }
    }

    return sum * exp(-x + a * log(x) - lgamma(a));
}

/*
 * the continued fraction for q(a, x) = 1 - p(a, x), evaluated with
 * lentz's method, converges quickly for x >= a + 1
 */
static double gamma_q_fraction(double a, double x)
{
    double b = x + 1.0 - a;
    double c = 1.0 / GAMMA_TINY;
    double d = 1.0 / b;
    double h = d;

    for (int i = 1; i < GAMMA_MAX_ITERATIONS; i++)
    {
        double an = -(double)i * ((double)i - a);

        b += 2.0;

        d = an * d + b;

        if (fabs(d) < GAMMA_TINY)
        {
            d = GAMMA_TINY;
        }

        c = b + an / c;

        if (fabs(c) < GAMMA_TINY)
        {
            c = GAMMA_TINY;
        }

        d = 1.0 / d;

        double delta = d * c;

        h *= delta;

        if (fabs(delta - 1.0) < GAMMA_EPSILON)
        {
            break;
        }
    }

    return exp(-x + a * log(x) - lgamma(a)) * h;
}

double detect_gamma_p(double a, double x)
{
    if (!(a > 0.0) || !(x >= 0.0))
    {
        return -1.0;
    }

    if (x == 0.0)
    {
        return 0.0;
    }

    if (x < a + 1.0)
    {
        return gamma_p_series(a, x);
    }

    return 1.0 - gamma_q_fraction(a, x);
}

double detect_chi2_cdf(double x, double df)
{
    return detect_gamma_p(df / 2.0, x / 2.0);
}

DetectChi detect_chi_square(const uint64_t counts[256])
{
    DetectChi result = { 0.0, 0, -1.0 };

    for (unsigned int k = 0; k < 128; k++)
    {
        double even = (double)counts[2u * (size_t)k];
        double odd = (double)counts[2u * (size_t)k + 1u];
        double expected = (even + odd) / 2.0;

        /*
         * pairs this rare would swing the statistic on a single count,
         * the usual rule for a chi-square is an expected count of at
         * least five, so smaller pairs are dropped rather than merged
         */
        if (expected < 5.0)
        {
            continue;
        }

        result.statistic += (even - expected) * (even - expected) / expected;
        result.pairs++;
    }

    if (result.pairs < 2)
    {
        return result;
    }

    /*
     * westfeld only counts the even member of each pair, which is half
     * of the usual two cell statistic, so on an embedded image it sits
     * well below its degrees of freedom and p comes out close to 1
     * rather than spread evenly between 0 and 1
     */
    double cdf = detect_chi2_cdf(result.statistic, (double)(result.pairs - 1));

    result.p = 1.0 - cdf;

    /* rounding can push the continued fraction a hair outside [0, 1] */
    if (result.p < 0.0)
    {
        result.p = 0.0;
    }

    if (result.p > 1.0)
    {
        result.p = 1.0;
    }

    return result;
}

StegStatus detect_signature(const Image *image, DetectSignature *out)
{
    if (image == NULL || out == NULL)
    {
        return STEG_ERR_USAGE;
    }

    memset(out, 0, sizeof(*out));

    size_t total = image_usable_bytes(image) / 8;
    uint8_t fixed[FORMAT_HEADER_SIZE];
    FormatHeader header;

    /* an image too small for a header simply has no signature */
    if (total < FORMAT_HEADER_SIZE)
    {
        return STEG_OK;
    }

    StegStatus status = decode_bytes(image, 0, FORMAT_HEADER_SIZE, fixed);

    if (status != STEG_OK)
    {
        return status;
    }

    out->has_magic = fixed[0] == FORMAT_MAGIC_0 && fixed[1] == FORMAT_MAGIC_1 &&
                     fixed[2] == FORMAT_MAGIC_2 && fixed[3] == FORMAT_MAGIC_3;

    if (out->has_magic &&
        format_parse_header(fixed, sizeof(fixed), total, &header) == STEG_OK)
    {
        out->header_valid = 1;

        /* the parser checked header, name and payload all fit in total */
        out->hidden_bytes = (size_t)FORMAT_HEADER_SIZE + header.name_length +
                            (size_t)header.payload_length;
    }

    return STEG_OK;
}

/* the first count samples in embedding order, added onto counts */
static void count_samples(const Image *image, size_t from, size_t to, uint64_t counts[256])
{
    size_t bytes_per_row = (size_t)image->width * (size_t)image->channels;

    if (bytes_per_row == 0)
    {
        return;
    }

    size_t row = from / bytes_per_row;
    size_t column = from % bytes_per_row;

    for (size_t i = from; i < to; i++)
    {
        counts[image->data[row * image->row_stride + column]]++;

        column++;

        if (column == bytes_per_row)
        {
            column = 0;
            row++;
        }
    }
}

StegStatus detect_chi_scan(const Image *image,
                           size_t steps,
                           double *out_p,
                           double *out_fraction)
{
    if (image == NULL || out_p == NULL || steps == 0 || steps > DETECT_SCAN_MAX_STEPS)
    {
        return STEG_ERR_USAGE;
    }

    size_t samples = image_usable_bytes(image);
    uint64_t counts[256];
    size_t done = 0;
    int dropped = 0;
    int tested = 0;
    double fraction = 1.0;

    memset(counts, 0, sizeof(counts));

    for (size_t step = 1; step <= steps; step++)
    {
        /* samples * step / steps without the multiplication overflowing */
        size_t end = samples / steps * step + samples % steps * step / steps;

        count_samples(image, done, end, counts);
        done = end;

        DetectChi chi = detect_chi_square(counts);

        out_p[step - 1] = chi.p;

        if (chi.p >= 0.0)
        {
            tested = 1;
        }

        /*
         * the first prefix that no longer looks embedded marks the end
         * of the message, so the estimate is the prefix just before it,
         * steps without enough data to test are passed over
         */
        if (!dropped && chi.p >= 0.0 && chi.p < DETECT_SCAN_THRESHOLD)
        {
            dropped = 1;
            fraction = (double)(step - 1) / (double)steps;
        }
    }

    if (out_fraction != NULL)
    {
        /* a scan that never had enough data to test is no evidence of anything */
        *out_fraction = tested ? fraction : 0.0;
    }

    return STEG_OK;
}

/* the smoothness of one group, larger means noisier */
static int smoothness(const int group[DETECT_RS_GROUP])
{
    int total = 0;

    for (int i = 0; i + 1 < DETECT_RS_GROUP; i++)
    {
        int step = group[i + 1] - group[i];

        total += step < 0 ? -step : step;
    }

    return total;
}

/*
 * the mask m = [0, 1, 1, 0] says which members of a group get flipped,
 * f1 swaps 2k and 2k+1, which is x ^ 1, and f-1 swaps 2k-1 and 2k,
 * which is ((x + 1) ^ 1) - 1, so 0 can become -1 and 255 can become
 * 256, that is fine because the values are only used to measure
 * smoothness, never written back
 */
static const int RS_MASK[DETECT_RS_GROUP] = { 0, 1, 1, 0 };

static int flip_positive(int x)
{
    return x ^ 1;
}

static int flip_negative(int x)
{
    return ((x + 1) ^ 1) - 1;
}

/*
 * 1 for regular, -1 for singular, 0 when flipping changed nothing,
 * before is the smoothness of group, worked out once by the caller
 */
static int classify(const int group[DETECT_RS_GROUP], int before, int negative)
{
    int flipped[DETECT_RS_GROUP];

    for (int i = 0; i < DETECT_RS_GROUP; i++)
    {
        if (RS_MASK[i])
        {
            flipped[i] = negative ? flip_negative(group[i]) : flip_positive(group[i]);
        }
        else
        {
            flipped[i] = group[i];
        }
    }

    int after = smoothness(flipped);

    if (after > before)
    {
        return 1;
    }

    if (after < before)
    {
        return -1;
    }

    return 0;
}

// raw counts before they become fractions
typedef struct
{
    size_t groups;

    // indexed by [flipped image][negative mask]
    size_t regular[2][2];
    size_t singular[2][2];

} RsTally;

static void tally_channel(const Image *image, unsigned int channel, RsTally *tally)
{
    size_t channels = image->channels;
    size_t groups_per_row = image->width / DETECT_RS_GROUP;

    for (size_t row = 0; row < image->height; row++)
    {
        const uint8_t *line = &image->data[row * image->row_stride];

        for (size_t g = 0; g < groups_per_row; g++)
        {
            int group[DETECT_RS_GROUP];
            int inverted[DETECT_RS_GROUP];

            for (size_t i = 0; i < DETECT_RS_GROUP; i++)
            {
                size_t x = g * DETECT_RS_GROUP + i;

                group[i] = line[x * channels + channel];

                /* the same group with every low bit flipped */
                inverted[i] = group[i] ^ 1;
            }

            int plain_before = smoothness(group);
            int flipped_before = smoothness(inverted);

            for (int negative = 0; negative < 2; negative++)
            {
                int plain = classify(group, plain_before, negative);
                int flipped = classify(inverted, flipped_before, negative);

                tally->regular[0][negative] += plain == 1;
                tally->singular[0][negative] += plain == -1;
                tally->regular[1][negative] += flipped == 1;
                tally->singular[1][negative] += flipped == -1;
            }

            tally->groups++;
        }
    }
}

static DetectRsCounts fractions(const RsTally *tally, int flipped, int negative)
{
    DetectRsCounts counts;

    counts.regular = (double)tally->regular[flipped][negative] / (double)tally->groups;
    counts.singular = (double)tally->singular[flipped][negative] / (double)tally->groups;

    return counts;
}

/*
 * fridrich, goljan and du, section 4, with p the rate of replaced bits
 * the image is at p/2 and the flipped image is at 1 - p/2 on the r and
 * s curves, fitting a line to r - s for -m and a parabola for m gives
 *
 *   2(d1 + d0) z^2 + (d-0 - d-1 - d1 - 3 d0) z + d0 - d-0 = 0
 *
 * where d0 = r_m - s_m on the image, d1 the same on the flipped image,
 * and d-0, d-1 the same for -m, the root with the smaller absolute
 * value gives the rate as p = z / (z - 1/2)
 */
static void solve(const RsTally *tally, DetectRs *out)
{
    memset(out, 0, sizeof(*out));

    out->groups = tally->groups;

    if (tally->groups == 0)
    {
        return;
    }

    out->m = fractions(tally, 0, 0);
    out->minus_m = fractions(tally, 0, 1);
    out->flipped_m = fractions(tally, 1, 0);
    out->flipped_minus_m = fractions(tally, 1, 1);

    double d0 = out->m.regular - out->m.singular;
    double d1 = out->flipped_m.regular - out->flipped_m.singular;
    double dm0 = out->minus_m.regular - out->minus_m.singular;
    double dm1 = out->flipped_minus_m.regular - out->flipped_minus_m.singular;

    double a = 2.0 * (d1 + d0);
    double b = dm0 - dm1 - d1 - 3.0 * d0;
    double c = d0 - dm0;
    double z;

    if (fabs(a) < 1e-12)
    {
        /* the parabola is flat, so it is a straight line */
        if (fabs(b) < 1e-12)
        {
            return;
        }

        z = -c / b;
    }
    else
    {
        double discriminant = b * b - 4.0 * a * c;

        if (discriminant < 0.0)
        {
            return;
        }

        double root = sqrt(discriminant);
        double z1 = (-b + root) / (2.0 * a);
        double z2 = (-b - root) / (2.0 * a);

        z = fabs(z1) < fabs(z2) ? z1 : z2;
    }

    if (fabs(z - 0.5) < 1e-12)
    {
        return;
    }

    out->rate = z / (z - 0.5);
    out->valid = 1;
}

StegStatus detect_rs(const Image *image, unsigned int channel, DetectRs *out)
{
    if (image == NULL || out == NULL || channel >= image->channels)
    {
        return STEG_ERR_USAGE;
    }

    RsTally tally;

    memset(&tally, 0, sizeof(tally));

    tally_channel(image, channel, &tally);

    solve(&tally, out);

    return STEG_OK;
}

StegStatus detect_rs_combined(const Image *image, DetectRs *out)
{
    if (image == NULL || out == NULL)
    {
        return STEG_ERR_USAGE;
    }

    RsTally tally;

    memset(&tally, 0, sizeof(tally));

    for (unsigned int channel = 0; channel < image->channels; channel++)
    {
        tally_channel(image, channel, &tally);
    }

    solve(&tally, out);

    return STEG_OK;
}

StegStatus steg_detect(const Image *image, DetectReport *out, double *scan_p)
{
    if (image == NULL || out == NULL)
    {
        return STEG_ERR_USAGE;
    }

    /* the rs code reads three channels, which is all the parser accepts */
    if (image->channels != 3)
    {
        return STEG_ERR_FORMAT;
    }

    memset(out, 0, sizeof(*out));

    out->samples = image_usable_bytes(image);

    StegStatus status = detect_signature(image, &out->signature);

    if (status != STEG_OK)
    {
        return status;
    }

    uint64_t counts[256];

    memset(counts, 0, sizeof(counts));
    count_samples(image, 0, out->samples, counts);

    out->chi = detect_chi_square(counts);

    double scratch[DETECT_SCAN_STEPS];

    status = detect_chi_scan(image, DETECT_SCAN_STEPS, scan_p != NULL ? scan_p : scratch,
                             &out->scan_fraction);

    if (status != STEG_OK)
    {
        return status;
    }

    out->scan_bytes = (size_t)(out->scan_fraction * (double)out->samples) / 8;

    /*
     * each channel is counted once and the pooled result is the sum of
     * the three tallies, which halves the work against calling
     * detect_rs three times and then detect_rs_combined
     */
    RsTally pooled;

    memset(&pooled, 0, sizeof(pooled));

    for (unsigned int channel = 0; channel < 3; channel++)
    {
        RsTally tally;

        memset(&tally, 0, sizeof(tally));
        tally_channel(image, channel, &tally);
        solve(&tally, &out->rs[channel]);

        pooled.groups += tally.groups;

        for (int flipped = 0; flipped < 2; flipped++)
        {
            for (int negative = 0; negative < 2; negative++)
            {
                pooled.regular[flipped][negative] += tally.regular[flipped][negative];
                pooled.singular[flipped][negative] += tally.singular[flipped][negative];
            }
        }
    }

    solve(&pooled, &out->rs_combined);

    return STEG_OK;
}

DetectReason detect_verdict(const DetectReport *report)
{
    if (report == NULL)
    {
        return DETECT_NONE;
    }

    if (report->signature.header_valid)
    {
        return DETECT_BY_SIGNATURE;
    }

    if (report->chi.p >= DETECT_CHI_THRESHOLD)
    {
        return DETECT_BY_CHI;
    }

    if (report->scan_fraction > DETECT_SCAN_FRACTION_THRESHOLD)
    {
        return DETECT_BY_SCAN;
    }

    if (report->rs_combined.valid && report->rs_combined.rate > DETECT_RS_THRESHOLD)
    {
        return DETECT_BY_RS;
    }

    return DETECT_NONE;
}
