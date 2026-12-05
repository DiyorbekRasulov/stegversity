#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "diff.h"
#include "fileio.h"
#include "status.h"
#include "steg.h"

/*
 * main.c
 *
 * the command line tool, and the only file that knows about paths
 *
 * hidden data goes to stdout and everything else goes to stderr, so
 * a decoded message can be piped somewhere without the chatter, and
 * the exit code is the StegStatus value so a script can tell a full
 * carrier (4) apart from a damaged one (7)
 */

static void print_usage(FILE *out)
{
    fprintf(out,
            "usage:\n"
            "  steg encode   --carrier image.bmp (--text message | --file secret) --output out.bmp\n"
            "  steg decode   --carrier image.bmp [--output path]\n"
            "  steg capacity --carrier image.bmp [--file secret] [--encrypt]\n"
            "  steg diff     --original image.bmp --encoded out.bmp [--map change.bmp]\n"
            "  steg --help\n"
            "\n"
            "examples:\n"
            "  steg encode --carrier cat.bmp --file notes.pdf --output cat_secret.bmp\n"
            "  steg decode --carrier cat_secret.bmp\n"
            "  steg capacity --carrier cat.bmp --file notes.pdf\n"
            "  steg diff --original cat.bmp --encoded cat_secret.bmp --map change.bmp\n"
            "\n"
            "decode prints a hidden message to stdout, and saves a hidden file\n"
            "under its stored name in the current folder unless --output is given\n"
            "\n"
            "this build has no encryption, capacity --encrypt only shows how much\n"
            "room a future encrypted payload would have\n"
            "\n"
            "exit codes: 0 ok, 1 bad arguments, 2 file error, 3 not a supported\n"
            "format, 4 carrier too small, 5 encrypted, 6 out of memory, 7 damaged\n");
}

/* prints one error line and hands the status back so callers can return it */
static int fail(const char *what, StegStatus status)
{
    fprintf(stderr, "steg: %s: %s\n", what, steg_status_string(status));

    return (int)status;
}

/* the part of a path after the last slash, which is what gets stored */
static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');

    if (slash == NULL)
    {
        return path;
    }

    return slash + 1;
}

typedef struct
{
    const char *carrier;
    const char *text;
    const char *file;
    const char *output;
    int encrypt;

    // only used by diff
    const char *original;
    const char *encoded;
    const char *map;

} Options;

/*
 * argv here starts at the subcommand, so getopt sees the subcommand
 * where it would normally see the program name and skips it
 */
static int parse_options(int argc, char *argv[], Options *options)
{
    static const struct option long_options[] = {
        { "carrier", required_argument, NULL, 'c' },
        { "text", required_argument, NULL, 't' },
        { "file", required_argument, NULL, 'f' },
        { "output", required_argument, NULL, 'o' },
        { "encrypt", no_argument, NULL, 'e' },
        { "help", no_argument, NULL, 'h' },

        /* long only, these letters are not in the short option string */
        { "original", required_argument, NULL, 'O' },
        { "encoded", required_argument, NULL, 'E' },
        { "map", required_argument, NULL, 'M' },
        { NULL, 0, NULL, 0 }
    };

    memset(options, 0, sizeof(*options));

    int option;

    while ((option = getopt_long(argc, argv, "c:t:f:o:eh", long_options, NULL)) != -1)
    {
        switch (option)
        {
            case 'c':
                options->carrier = optarg;
                break;

            case 't':
                options->text = optarg;
                break;

            case 'f':
                options->file = optarg;
                break;

            case 'o':
                options->output = optarg;
                break;

            case 'e':
                options->encrypt = 1;
                break;

            case 'O':
                options->original = optarg;
                break;

            case 'E':
                options->encoded = optarg;
                break;

            case 'M':
                options->map = optarg;
                break;

            case 'h':
                print_usage(stdout);
                exit(STEG_OK);

            default:
                // getopt has already printed what was wrong
                return 0;
        }
    }

    if (optind != argc)
    {
        fprintf(stderr, "steg: unexpected argument '%s'\n", argv[optind]);
        return 0;
    }

    return 1;
}

static int run_encode(const Options *options)
{
    if ((options->text == NULL) == (options->file == NULL))
    {
        fprintf(stderr, "steg: encode needs exactly one of --text or --file\n");
        return STEG_ERR_USAGE;
    }

    if (options->output == NULL)
    {
        fprintf(stderr, "steg: encode needs --output\n");
        return STEG_ERR_USAGE;
    }

    /*
     * refused outright, quietly hiding plaintext for someone who asked
     * for encryption would be worse than an error
     */
    if (options->encrypt)
    {
        fprintf(stderr, "steg: this build cannot encrypt, --encrypt only works with capacity\n");
        return STEG_ERR_USAGE;
    }

    uint8_t *carrier = NULL;
    size_t carrier_size = 0;
    uint8_t *secret = NULL;
    size_t secret_size = 0;
    uint8_t *result = NULL;
    size_t result_size = 0;
    int code = STEG_OK;

    StegStatus status = read_file(options->carrier, &carrier, &carrier_size);

    if (status != STEG_OK)
    {
        code = fail(options->carrier, status);
        goto cleanup;
    }

    const uint8_t *payload = NULL;
    size_t payload_size = 0;
    uint8_t payload_type = PAYLOAD_TEXT;
    const char *name = NULL;

    if (options->text != NULL)
    {
        payload = (const uint8_t *)options->text;
        payload_size = strlen(options->text);
    }
    else
    {
        status = read_file(options->file, &secret, &secret_size);

        if (status != STEG_OK)
        {
            code = fail(options->file, status);
            goto cleanup;
        }

        payload = secret;
        payload_size = secret_size;
        payload_type = PAYLOAD_FILE;

        /* only the name is stored, never the folders it came from */
        name = base_name(options->file);

        if (strlen(name) > FORMAT_MAX_NAME)
        {
            fprintf(stderr, "steg: the file name is longer than %d bytes\n", FORMAT_MAX_NAME);
            code = STEG_ERR_USAGE;
            goto cleanup;
        }
    }

    status = steg_encode(carrier, carrier_size, payload, payload_size, payload_type, name,
                         &result, &result_size);

    if (status != STEG_OK)
    {
        code = fail("encode", status);

        if (status == STEG_ERR_CAPACITY)
        {
            fprintf(stderr, "steg: steg capacity shows how many bytes this carrier holds\n");
        }

        goto cleanup;
    }

    status = write_file(options->output, result, result_size);

    if (status != STEG_OK)
    {
        code = fail(options->output, status);
        goto cleanup;
    }

    fprintf(stderr, "hid %zu bytes in %s\n", payload_size, options->output);

cleanup:
    free(result);
    free(secret);
    free(carrier);

    return code;
}

static int run_decode(const Options *options)
{
    if (options->text != NULL || options->file != NULL || options->encrypt)
    {
        fprintf(stderr, "steg: decode only takes --carrier and --output\n");
        return STEG_ERR_USAGE;
    }

    uint8_t *carrier = NULL;
    size_t carrier_size = 0;
    StegPayload payload;
    int code = STEG_OK;

    memset(&payload, 0, sizeof(payload));

    StegStatus status = read_file(options->carrier, &carrier, &carrier_size);

    if (status != STEG_OK)
    {
        code = fail(options->carrier, status);
        goto cleanup;
    }

    status = steg_decode(carrier, carrier_size, &payload);

    if (status == STEG_ERR_CRYPTO)
    {
        fprintf(stderr, "steg: this file is encrypted, rebuild with libsodium to decode it\n");
        code = (int)status;
        goto cleanup;
    }

    if (status != STEG_OK)
    {
        code = fail("decode", status);
        goto cleanup;
    }

    /* the user picked this path themselves, so it is used as given */
    if (options->output != NULL)
    {
        status = write_file(options->output, payload.data, payload.size);

        if (status != STEG_OK)
        {
            code = fail(options->output, status);
            goto cleanup;
        }

        fprintf(stderr, "wrote %zu bytes to %s\n", payload.size, options->output);
        goto cleanup;
    }

    if (payload.payload_type == PAYLOAD_TEXT)
    {
        /* flushed here so a full disk or closed pipe is reported, not lost */
        if ((payload.size > 0 && fwrite(payload.data, 1, payload.size, stdout) != payload.size) ||
            fflush(stdout) != 0)
        {
            code = fail("stdout", STEG_ERR_IO);
            goto cleanup;
        }

        // the newline goes to stderr so stdout holds exactly what was hidden
        fputc('\n', stderr);

        goto cleanup;
    }

    /*
     * the stored name came out of the image, and whoever made the image
     * picked it, so it is only used if it cannot point anywhere but a
     * new file in the current folder
     */
    if (!steg_name_is_safe(payload.name, payload.name_length))
    {
        fprintf(stderr, "steg: the stored file name is missing or unsafe, "
                        "use --output to choose where it goes\n");
        code = STEG_ERR_USAGE;
        goto cleanup;
    }

    status = write_new_file(payload.name, payload.data, payload.size);

    if (status != STEG_OK)
    {
        fprintf(stderr, "steg: could not create %s, it may already exist, "
                        "use --output to choose another name\n", payload.name);
        code = (int)status;
        goto cleanup;
    }

    fprintf(stderr, "wrote %zu bytes to %s\n", payload.size, payload.name);

cleanup:
    steg_free_payload(&payload);
    free(carrier);

    return code;
}

static int run_capacity(const Options *options)
{
    if (options->text != NULL || options->output != NULL)
    {
        fprintf(stderr, "steg: capacity only takes --carrier, --file and --encrypt\n");
        return STEG_ERR_USAGE;
    }

    /* only the length of the name matters here, the file is never opened */
    size_t name_length = 0;

    if (options->file != NULL)
    {
        name_length = strlen(base_name(options->file));
    }

    Image *image = NULL;

    StegStatus status = load_bmp(options->carrier, &image);

    if (status != STEG_OK)
    {
        return fail(options->carrier, status);
    }

    printf("%zu\n", steg_capacity(image, name_length, options->encrypt));

    free_image(image);

    if (fflush(stdout) != 0)
    {
        return fail("stdout", STEG_ERR_IO);
    }

    return STEG_OK;
}

/* prints part out of whole as a percentage with two decimals, no floats needed */
static void print_percent(size_t part, size_t whole)
{
    if (whole == 0)
    {
        printf("0.00%%");
        return;
    }

    size_t hundredths = part * 10000u / whole;

    printf("%zu.%02zu%%", hundredths / 100u, hundredths % 100u);
}

static int run_diff(const Options *options)
{
    if (options->original == NULL || options->encoded == NULL)
    {
        fprintf(stderr, "steg: diff needs --original and --encoded\n");
        return STEG_ERR_USAGE;
    }

    if (options->carrier != NULL || options->text != NULL || options->file != NULL ||
        options->output != NULL || options->encrypt)
    {
        fprintf(stderr, "steg: diff only takes --original, --encoded and --map\n");
        return STEG_ERR_USAGE;
    }

    Image *original = NULL;
    Image *encoded = NULL;
    Image *map = NULL;
    DiffStats stats;
    int code = STEG_OK;

    StegStatus status = load_bmp(options->original, &original);

    if (status != STEG_OK)
    {
        code = fail(options->original, status);
        goto cleanup;
    }

    status = load_bmp(options->encoded, &encoded);

    if (status != STEG_OK)
    {
        code = fail(options->encoded, status);
        goto cleanup;
    }

    status = steg_diff(original, encoded, &stats, options->map != NULL ? &map : NULL);

    if (status == STEG_ERR_FORMAT)
    {
        fprintf(stderr, "steg: the two images differ in size or header, "
                        "so one is not an encoded copy of the other\n");
        code = (int)status;
        goto cleanup;
    }

    if (status != STEG_OK)
    {
        code = fail("diff", status);
        goto cleanup;
    }

    if (stats.has_header)
    {
        printf("bits written      %zu\n", stats.bits_written);
    }
    else
    {
        printf("bits written      unknown, no steg header in the encoded image\n");
    }

    printf("bytes changed     %zu of %zu pixel bytes (", stats.bytes_changed, stats.pixel_bytes);
    print_percent(stats.bytes_changed, stats.pixel_bytes);
    printf(")\n");
    printf("max delta         %u\n", stats.max_delta);
    printf("padding touched   %zu\n", stats.padding_changed);
    printf("trailer changed   %zu\n", stats.trailer_changed);

    if (fflush(stdout) != 0)
    {
        code = fail("stdout", STEG_ERR_IO);
        goto cleanup;
    }

    if (map != NULL)
    {
        status = save_bmp(options->map, map);

        if (status != STEG_OK)
        {
            code = fail(options->map, status);
            goto cleanup;
        }

        fprintf(stderr, "wrote the change map to %s\n", options->map);
    }

cleanup:
    free_image(map);
    free_image(encoded);
    free_image(original);

    return code;
}

int main(int argc, char *argv[])
{
    if (argc < 2)
    {
        print_usage(stderr);
        return STEG_ERR_USAGE;
    }

    const char *command = argv[1];

    if (strcmp(command, "--help") == 0 || strcmp(command, "-h") == 0)
    {
        print_usage(stdout);
        return STEG_OK;
    }

    if (strcmp(command, "encode") != 0 && strcmp(command, "decode") != 0 &&
        strcmp(command, "capacity") != 0 && strcmp(command, "diff") != 0)
    {
        fprintf(stderr, "steg: unknown command '%s', run steg --help for usage\n", command);
        return STEG_ERR_USAGE;
    }

    Options options;

    if (!parse_options(argc - 1, &argv[1], &options))
    {
        fprintf(stderr, "steg: run steg --help for usage\n");
        return STEG_ERR_USAGE;
    }

    if (strcmp(command, "diff") == 0)
    {
        return run_diff(&options);
    }

    if (options.carrier == NULL)
    {
        fprintf(stderr, "steg: --carrier is required\n");
        return STEG_ERR_USAGE;
    }

    if (strcmp(command, "encode") == 0)
    {
        return run_encode(&options);
    }

    if (strcmp(command, "decode") == 0)
    {
        return run_decode(&options);
    }

    return run_capacity(&options);
}
