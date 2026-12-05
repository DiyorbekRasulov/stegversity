#include <stdlib.h>
#include <string.h>

#include "detect.h"
#include "diff.h"
#include "format.h"
#include "image.h"
#include "status.h"
#include "steg.h"

/*
 * wasm_api.c
 *
 * the functions the web page calls, compiled to webassembly with
 * emscripten, everything real happens in the same steg and diff
 * code the cli uses, this file only passes bytes in and out
 *
 * javascript can only get one number back from a call, so each
 * function returns a StegStatus and leaves anything bigger in the
 * statics below, where the getters can read it
 *
 * there is no emscripten header here, the exported names are listed
 * in web/exports.txt, so this file also builds as plain c
 */

// kept here because javascript can only read memory through a pointer we hand back
static uint8_t *result = NULL;
static size_t result_size = 0;

static size_t capacity = 0;
static DiffStats stats;
static StegPayload decoded;
static DetectReport report;
static DetectReason reason;
static double scan[DETECT_SCAN_STEPS];

static void drop_result(void)
{
    free(result);
    result = NULL;
    result_size = 0;
}

uint8_t *wasm_result(void)
{
    return result;
}

size_t wasm_result_size(void)
{
    return result_size;
}

const char *wasm_status_string(int status)
{
    return steg_status_string((StegStatus)status);
}

StegStatus wasm_capacity(const uint8_t *carrier, size_t carrier_size, size_t name_length)
{
    Image *image = NULL;
    StegStatus status = image_parse(carrier, carrier_size, &image);

    capacity = 0;

    if (status != STEG_OK)
    {
        return status;
    }

    capacity = steg_capacity(image, name_length, 0);
    free_image(image);

    return STEG_OK;
}

size_t wasm_capacity_result(void)
{
    return capacity;
}

/* name is empty for a text message, which is how the cli does it too */
StegStatus wasm_encode(const uint8_t *carrier,
                       size_t carrier_size,
                       const uint8_t *payload,
                       size_t payload_size,
                       int is_file,
                       const char *name)
{
    drop_result();

    uint8_t type = is_file ? PAYLOAD_FILE : PAYLOAD_TEXT;
    const char *stored = (name != NULL && name[0] != '\0') ? name : NULL;

    return steg_encode(carrier, carrier_size, payload, payload_size, type, stored,
                       &result, &result_size);
}

/* the payload is copied into result so the page reads it the same way as an image */
StegStatus wasm_decode(const uint8_t *carrier, size_t carrier_size)
{
    drop_result();
    steg_free_payload(&decoded);

    StegStatus status = steg_decode(carrier, carrier_size, &decoded);

    if (status != STEG_OK)
    {
        return status;
    }

    result = decoded.data;
    result_size = decoded.size;
    decoded.data = NULL;
    decoded.size = 0;

    return STEG_OK;
}

int wasm_decoded_type(void)
{
    return decoded.payload_type;
}

const char *wasm_decoded_name(void)
{
    return decoded.name;
}

/* the stored length, not strlen, so a nul hidden inside the name still counts against it */
int wasm_decoded_name_is_safe(void)
{
    return steg_name_is_safe(decoded.name, decoded.name_length);
}

/* the map goes back as a bmp so the page can show it with a plain img tag */
StegStatus wasm_diff(const uint8_t *original,
                     size_t original_size,
                     const uint8_t *encoded,
                     size_t encoded_size)
{
    Image *a = NULL;
    Image *b = NULL;
    Image *map = NULL;

    drop_result();
    memset(&stats, 0, sizeof(stats));

    StegStatus status = image_parse(original, original_size, &a);

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    status = image_parse(encoded, encoded_size, &b);

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    status = steg_diff(a, b, &stats, &map);

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    status = image_serialize(map, &result, &result_size);

cleanup:
    free_image(map);
    free_image(b);
    free_image(a);

    return status;
}

/* one getter for every field keeps the page from knowing the struct layout */
size_t wasm_stat(int which)
{
    switch (which)
    {
    case 0:
        return stats.pixel_bytes;
    case 1:
        return stats.bytes_changed;
    case 2:
        return stats.max_delta;
    case 3:
        return stats.padding_changed;
    case 4:
        return stats.trailer_changed;
    case 5:
        return (size_t)stats.has_header;
    case 6:
        return stats.bits_written;
    default:
        return 0;
    }
}

StegStatus wasm_detect(const uint8_t *carrier, size_t carrier_size)
{
    Image *image = NULL;

    memset(&report, 0, sizeof(report));
    reason = DETECT_NONE;

    StegStatus status = image_parse(carrier, carrier_size, &image);

    if (status != STEG_OK)
    {
        return status;
    }

    status = steg_detect(image, &report, scan);

    if (status == STEG_OK)
    {
        reason = detect_verdict(&report);
    }

    free_image(image);

    return status;
}

/*
 * the same idea as wasm_stat, a rate the test could not compute comes
 * back as -1 so the page can say so instead of drawing a zero
 */
double wasm_detect_value(int which)
{
    switch (which)
    {
    case 0:
        return (double)report.samples;
    case 1:
        return report.signature.header_valid ? 2.0 : report.signature.has_magic ? 1.0 : 0.0;
    case 2:
        return (double)report.signature.hidden_bytes;
    case 3:
        return report.chi.p;
    case 4:
        return report.scan_fraction;
    case 5:
        return (double)report.scan_bytes;
    case 6:
        return report.rs_combined.valid ? report.rs_combined.rate : -1.0;
    case 7:
        return (double)reason;
    default:
        return 0.0;
    }
}

/* the p of each prefix the scan tried, -1 where there was not enough data */
double wasm_detect_scan(int step)
{
    if (step < 0 || step >= DETECT_SCAN_STEPS)
    {
        return -1.0;
    }

    return scan[step];
}

/* the verdict thresholds from detect.h, so the chart can draw them without a second copy in javascript */
double wasm_detect_threshold(int which)
{
    switch (which)
    {
    case 0:
        return DETECT_CHI_THRESHOLD;
    case 1:
        return DETECT_SCAN_FRACTION_THRESHOLD;
    case 2:
        return DETECT_RS_THRESHOLD;
    case 3:
        return DETECT_SCAN_THRESHOLD;
    default:
        return 0.0;
    }
}
