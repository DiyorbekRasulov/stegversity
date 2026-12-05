#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "crypto.h"
#include "detect.h"
#include "encode.h"
#include "format.h"
#include "image.h"
#include "steg.h"
#include "utils.h"

/*
 * bench.c
 *
 * times the engine on images held in memory, so the numbers are the
 * engine and not the disk, make bench builds it with the release flags
 * and docs/BENCHMARKS.md has the results
 *
 * each image is filled with pseudo random pixels and given a payload of
 * half what it can hold, every timing is the median of RUNS calls
 *
 * usage: bench [runs], default 20
 */

typedef struct
{
    const char *label;
    uint32_t width;
    uint32_t height;

} Size;

static const Size SIZES[] = {
    { "1 MP", 1000, 1000 },
    { "12 MP", 4000, 3000 },
    { "48 MP", 8000, 6000 },
};

// xorshift, so every run fills the same pixels without touching libc rand
static uint64_t next_random(uint64_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return *state;
}

static void fill_random(uint8_t *bytes, size_t size, uint64_t seed)
{
    uint64_t state = seed;

    for (size_t i = 0; i < size; i++)
    {
        bytes[i] = (uint8_t)next_random(&state);
    }
}

/* a bottom up 24 bit bmp with padded rows, the caller frees it */
static uint8_t *make_bmp(uint32_t width, uint32_t height, size_t *out_size)
{
    size_t stride = ((size_t)width * 3u + 3u) & ~(size_t)3u;
    size_t size = 54u + stride * height;
    uint8_t *bmp = calloc(1, size);

    if (bmp == NULL)
    {
        return NULL;
    }

    bmp[0] = 'B';
    bmp[1] = 'M';
    write_le32(&bmp[2], (uint32_t)size);
    write_le32(&bmp[10], 54);
    write_le32(&bmp[14], 40);
    write_le32(&bmp[18], width);
    write_le32(&bmp[22], height);
    write_le16(&bmp[26], 1);
    write_le16(&bmp[28], 24);

    for (uint32_t row = 0; row < height; row++)
    {
        fill_random(&bmp[54u + stride * row], (size_t)width * 3u, (uint64_t)row * 2654435761u + 1u);
    }

    *out_size = size;

    return bmp;
}

static double now_ms(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);

    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

static int compare_doubles(const void *a, const void *b)
{
    double x = *(const double *)a;
    double y = *(const double *)b;

    return (x > y) - (x < y);
}

static double median(double *values, int count)
{
    qsort(values, (size_t)count, sizeof(*values), compare_doubles);

    return count % 2 ? values[count / 2] : (values[count / 2 - 1] + values[count / 2]) / 2.0;
}

static int bench_size(const Size *size, int runs, double *times)
{
    size_t carrier_size = 0;
    uint8_t *carrier = make_bmp(size->width, size->height, &carrier_size);
    Image *image = NULL;
    uint8_t *payload = NULL;
    uint8_t *blob = NULL;
    int failed = 1;

    if (carrier == NULL || image_parse(carrier, carrier_size, &image) != STEG_OK)
    {
        goto cleanup;
    }

    size_t payload_size = steg_capacity(image, 0, 0) / 2;
    payload = malloc(payload_size);
    blob = malloc(payload_size);

    if (payload == NULL || blob == NULL)
    {
        goto cleanup;
    }

    fill_random(payload, payload_size, 42);
    fill_random(blob, payload_size, 43);

    static const EmbedMethod replace = { 0 };
    double embed[64];
    double encode[64];
    double decode[64];
    double detect[64];

    for (int run = 0; run < runs; run++)
    {
        // the bit loop alone, on an image that is already parsed
        double start = now_ms();

        if (encode_data(image, blob, payload_size, &replace) != STEG_OK)
        {
            goto cleanup;
        }

        embed[run] = now_ms() - start;

        // the whole call the cli makes, parse, header, embed, write the bmp back out
        uint8_t *encoded = NULL;
        size_t encoded_size = 0;

        start = now_ms();

        if (steg_encode(carrier, carrier_size, payload, payload_size, PAYLOAD_FILE, NULL,
                        &encoded, &encoded_size) != STEG_OK)
        {
            goto cleanup;
        }

        encode[run] = now_ms() - start;

        StegPayload out;

        start = now_ms();

        StegStatus status = steg_decode(encoded, encoded_size, &out);

        decode[run] = now_ms() - start;

        if (status != STEG_OK || out.size != payload_size || memcmp(out.data, payload, payload_size) != 0)
        {
            free(encoded);
            steg_free_payload(&out);
            goto cleanup;
        }

        steg_free_payload(&out);

        Image *suspect = NULL;
        DetectReport report;

        start = now_ms();

        status = image_parse(encoded, encoded_size, &suspect);

        if (status == STEG_OK)
        {
            status = steg_detect(suspect, &report, NULL);
        }

        detect[run] = now_ms() - start;

        free_image(suspect);
        free(encoded);

        if (status != STEG_OK)
        {
            goto cleanup;
        }
    }

    times[0] = median(embed, runs);
    times[1] = median(encode, runs);
    times[2] = median(decode, runs);
    times[3] = median(detect, runs);
    times[4] = (double)payload_size;
    failed = 0;

cleanup:
    free(blob);
    free(payload);
    free_image(image);
    free(carrier);

    return failed;
}

/* one argon2id derivation with the limits keyed mode uses, which is one guess for an attacker */
static int bench_argon2(int runs, double *out_ms)
{
    uint8_t salt[CRYPTO_SALT_SIZE] = { 0 };
    CryptoKeys keys;
    double times[64];

    for (int run = 0; run < runs; run++)
    {
        double start = now_ms();

        if (crypto_derive_keys("correct horse battery staple", salt, &keys) != STEG_OK)
        {
            return 1;
        }

        times[run] = now_ms() - start;
    }

    crypto_wipe(&keys, sizeof(keys));
    *out_ms = median(times, runs);

    return 0;
}

int main(int argc, char **argv)
{
    int runs = argc > 1 ? atoi(argv[1]) : 20;

    if (runs < 1 || runs > 64)
    {
        fprintf(stderr, "usage: bench [runs], runs from 1 to 64\n");
        return 1;
    }

    printf("median of %d runs, milliseconds, payload is half the plain capacity\n\n", runs);
    printf("| image | payload | embed loop | encode | decode | detect |\n");
    printf("|---|---|---|---|---|---|\n");

    for (size_t i = 0; i < sizeof(SIZES) / sizeof(SIZES[0]); i++)
    {
        double t[5];

        if (bench_size(&SIZES[i], runs, t) != 0)
        {
            fprintf(stderr, "bench: %s failed\n", SIZES[i].label);
            return 1;
        }

        printf("| %s (%ux%u) | %.1f MB | %.1f | %.1f | %.1f | %.1f |\n", SIZES[i].label, SIZES[i].width,
               SIZES[i].height, t[4] / 1e6, t[0], t[1], t[2], t[3]);
        fflush(stdout);
    }

    if (crypto_available())
    {
        double ms = 0.0;

        if (bench_argon2(runs < 5 ? runs : 5, &ms) != 0)
        {
            fprintf(stderr, "bench: argon2id failed\n");
            return 1;
        }

        printf("\nargon2id, one password guess: %.1f ms, median of %d\n", ms, runs < 5 ? runs : 5);
    }
    else
    {
        printf("\nargon2id: not timed, this build has no libsodium\n");
    }

    return 0;
}
