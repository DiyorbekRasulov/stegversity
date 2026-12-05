#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <termios.h>
#include <unistd.h>

#include "crypto.h"
#include "detect.h"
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
            "                [--encrypt [--password-stdin]] [--method replace|match]\n"
            "  steg decode   --carrier image.bmp [--output path] [--encrypt [--password-stdin]]\n"
            "  steg capacity --carrier image.bmp [--file secret] [--encrypt]\n"
            "  steg diff     --original image.bmp --encoded out.bmp [--map change.bmp]\n"
            "  steg detect   --carrier image.bmp [--json] [--scan scan.csv]\n"
            "  steg --help\n"
            "\n"
            "examples:\n"
            "  steg encode --carrier cat.bmp --file notes.pdf --output cat_secret.bmp\n"
            "  steg decode --carrier cat_secret.bmp\n"
            "  steg decode --carrier note.bmp --encrypt\n"
            "  steg encode --carrier cat.bmp --text \"meet at noon\" --output note.bmp --encrypt\n"
            "  steg encode --carrier cat.bmp --text \"meet at noon\" --output note.bmp --encrypt --method match\n"
            "  steg capacity --carrier cat.bmp --file notes.pdf\n"
            "  steg diff --original cat.bmp --encoded cat_secret.bmp --map change.bmp\n"
            "  steg detect --carrier unknown.bmp\n"
            "\n"
            "decode prints a hidden message to stdout, and saves a hidden file\n"
            "under its stored name in the current folder unless --output is given\n"
            "\n"
            "--encrypt asks for a password with echo turned off, --password-stdin\n"
            "reads it from the first line of stdin instead, for scripts\n"
            "\n"
            "--method match steps each changed byte up or down by one instead of\n"
            "setting its low bit, which chi-square and rs analysis cannot see the\n"
            "same way, decode reads both the same and needs no option for it\n"
            "\n"
            "an image encoded with --encrypt has no visible header, so decode has\n"
            "to be told to use a password, without --encrypt it reports no data\n"
            "\n"
            "carriers are 24 bit bmp or 8 bit png, the output keeps the carrier's\n"
            "format unless --output ends in .png or .bmp, then it is converted\n"
            "\n"
            "detect looks for signs of hidden data in any carrier, not just\n"
            "ones this tool made, and exits 8 when it finds some\n"
            "\n"
            "exit codes: 0 ok, 1 bad arguments, 2 file error, 3 not a supported\n"
            "format, 4 carrier too small, 5 encryption problem, 6 out of memory,\n"
            "7 damaged, 8 detect found signs of hidden data\n"
            "\n"
            "%s\n", crypto_available() ? "this build has encryption"
                                        : "this build has no encryption, install libsodium and rebuild");
}

/* prints one error line and hands the status back so callers can return it */
static int fail(const char *what, StegStatus status)
{
    fprintf(stderr, "steg: %s: %s\n", what, steg_status_string(status));

    return (int)status;
}

/*
 * "not a format this tool understands" is all a status can say, the
 * one case common enough to deserve more is a 16 bit png, which looks
 * like any other png to the person holding it
 */
static void explain_format_error(const char *path)
{
    uint8_t *bytes = NULL;
    size_t size = 0;

    if (path != NULL && read_file(path, &bytes, &size) == STEG_OK && png_is_sixteen_bit(bytes, size))
    {
        fprintf(stderr, "steg: %s has 16 bits per channel, only 8 bit pngs are supported, "
                        "convert it with: convert in.png -depth 8 out.png\n", path);
    }

    free(bytes);
}

/* whether path ends in extension, ignoring case, so out.PNG counts too */
static int has_extension(const char *path, const char *extension)
{
    size_t length = strlen(path);
    size_t wanted = strlen(extension);

    return length > wanted && strcasecmp(&path[length - wanted], extension) == 0;
}

/*
 * the output of encode keeps the carrier's format unless its name asks
 * for the other one, then the carrier is converted before anything is
 * hidden, so the bits land where the decoder of that format looks
 */
static StegStatus convert_for_output(const char *output, uint8_t **carrier, size_t *carrier_size)
{
    Image *image = NULL;
    Image *converted = NULL;
    uint8_t *bytes = NULL;
    size_t size = 0;

    StegStatus status = image_parse(*carrier, *carrier_size, &image);

    // a carrier that does not parse is left for steg_encode to report
    if (status != STEG_OK)
    {
        return STEG_OK;
    }

    ImageFormat wanted = image->format;

    if (has_extension(output, ".png"))
    {
        wanted = IMAGE_PNG;
    }
    else if (has_extension(output, ".bmp"))
    {
        wanted = IMAGE_BMP;
    }

    if (wanted != image->format)
    {
        status = image_convert(image, wanted, &converted);

        if (status == STEG_OK)
        {
            status = image_serialize(converted, &bytes, &size);
        }

        if (status == STEG_OK)
        {
            free(*carrier);
            *carrier = bytes;
            *carrier_size = size;
        }
    }

    free_image(converted);
    free_image(image);

    return status;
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
    int password_stdin;

    // only used by encode, null means replace
    const char *method;

    // only used by diff
    const char *original;
    const char *encoded;
    const char *map;

    // only used by detect
    int json;
    const char *scan;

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
        { "password-stdin", no_argument, NULL, 'P' },
        { "json", no_argument, NULL, 'J' },
        { "scan", required_argument, NULL, 'S' },
        { "method", required_argument, NULL, 'm' },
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

            case 'P':
                options->password_stdin = 1;
                break;

            case 'J':
                options->json = 1;
                break;

            case 'S':
                options->scan = optarg;
                break;

            case 'm':
                options->method = optarg;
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

// long enough for any passphrase a person would type
#define PASSWORD_MAX 1024

/* reads one line into out without the newline, refusing empty or too long */
static int read_line(FILE *in, char *out, size_t size)
{
    if (fgets(out, (int)size, in) == NULL)
    {
        return 0;
    }

    size_t length = strlen(out);

    // no newline and not at the end means the line did not fit
    if (length > 0 && out[length - 1] != '\n' && !feof(in))
    {
        return 0;
    }

    while (length > 0 && (out[length - 1] == '\n' || out[length - 1] == '\r'))
    {
        out[--length] = '\0';
    }

    return length > 0;
}

/*
 * the password never comes from argv, anything on the command line
 * shows up for every user in ps and ends up in shell history
 *
 * on a terminal echo is switched off while it is typed, a script
 * passes --password-stdin and sends it on the first line instead
 */
static StegStatus read_password(int from_stdin, const char *prompt, char *out, size_t size)
{
    if (from_stdin)
    {
        if (!read_line(stdin, out, size))
        {
            fprintf(stderr, "steg: the first line of stdin has to be a password of 1 to %d characters\n",
                    PASSWORD_MAX - 2);
            return STEG_ERR_USAGE;
        }

        return STEG_OK;
    }

    if (!isatty(STDIN_FILENO))
    {
        fprintf(stderr, "steg: no terminal to ask for a password, use --password-stdin\n");
        return STEG_ERR_USAGE;
    }

    struct termios normal;

    if (tcgetattr(STDIN_FILENO, &normal) != 0)
    {
        return STEG_ERR_IO;
    }

    struct termios quiet = normal;
    quiet.c_lflag &= ~(tcflag_t)ECHO;

    fprintf(stderr, "%s", prompt);
    fflush(stderr);

    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet) != 0)
    {
        return STEG_ERR_IO;
    }

    int ok = read_line(stdin, out, size);

    // echo goes back on whatever happened, or the terminal stays silent
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &normal);
    fputc('\n', stderr);

    if (!ok)
    {
        fprintf(stderr, "steg: no password entered\n");
        return STEG_ERR_USAGE;
    }

    return STEG_OK;
}

/* asks twice on a terminal, a typo here would lock the data away for good */
static StegStatus read_new_password(int from_stdin, char *out, size_t size)
{
    StegStatus status = read_password(from_stdin, "password: ", out, size);

    if (status != STEG_OK || from_stdin)
    {
        return status;
    }

    char again[PASSWORD_MAX];

    status = read_password(0, "same password again: ", again, sizeof(again));

    if (status == STEG_OK && strcmp(out, again) != 0)
    {
        fprintf(stderr, "steg: the passwords do not match\n");
        status = STEG_ERR_USAGE;
    }

    crypto_wipe(again, sizeof(again));

    return status;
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
    if (options->encrypt && !crypto_available())
    {
        fprintf(stderr, "steg: this build cannot encrypt, install libsodium and rebuild\n");
        return STEG_ERR_USAGE;
    }

    if (options->password_stdin && !options->encrypt)
    {
        fprintf(stderr, "steg: --password-stdin only goes with --encrypt\n");
        return STEG_ERR_USAGE;
    }

    int match = 0;

    if (options->method != NULL)
    {
        if (strcmp(options->method, "match") == 0)
        {
            match = 1;
        }
        else if (strcmp(options->method, "replace") != 0)
        {
            fprintf(stderr, "steg: --method is replace or match, not '%s'\n", options->method);
            return STEG_ERR_USAGE;
        }
    }

    if (match && !crypto_available())
    {
        fprintf(stderr, "steg: this build cannot use --method match, install libsodium and rebuild\n");
        return STEG_ERR_USAGE;
    }

    uint8_t *carrier = NULL;
    size_t carrier_size = 0;
    uint8_t *secret = NULL;
    size_t secret_size = 0;
    uint8_t *result = NULL;
    size_t result_size = 0;
    int code = STEG_OK;
    char password[PASSWORD_MAX];

    // zeroed so cleanup can always wipe it, even if it was never read
    memset(password, 0, sizeof(password));

    StegStatus status = read_file(options->carrier, &carrier, &carrier_size);

    if (status == STEG_OK)
    {
        status = convert_for_output(options->output, &carrier, &carrier_size);
    }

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

    if (options->encrypt)
    {
        status = read_new_password(options->password_stdin, password, sizeof(password));

        if (status != STEG_OK)
        {
            code = (int)status;
            goto cleanup;
        }
    }

    if (match)
    {
        status = steg_encode_matched(carrier, carrier_size, payload, payload_size, payload_type,
                                     name, options->encrypt ? password : NULL,
                                     &result, &result_size);
    }
    else if (options->encrypt)
    {
        status = steg_encode_encrypted(carrier, carrier_size, payload, payload_size,
                                       payload_type, name, password, &result, &result_size);
    }
    else
    {
        status = steg_encode(carrier, carrier_size, payload, payload_size, payload_type, name,
                             &result, &result_size);
    }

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

    fprintf(stderr, "hid %zu bytes in %s%s\n", payload_size, options->output,
            options->encrypt ? ", encrypted" : "");

cleanup:
    crypto_wipe(password, sizeof(password));
    free(result);
    free(secret);
    free(carrier);

    return code;
}

static int run_decode(const Options *options)
{
    if (options->text != NULL || options->file != NULL)
    {
        fprintf(stderr, "steg: decode only takes --carrier, --output, --encrypt and --password-stdin\n");
        return STEG_ERR_USAGE;
    }

    if ((options->encrypt || options->password_stdin) && !crypto_available())
    {
        fprintf(stderr, "steg: this build cannot decrypt, install libsodium and rebuild\n");
        return STEG_ERR_CRYPTO;
    }

    uint8_t *carrier = NULL;
    size_t carrier_size = 0;
    StegPayload payload;
    int code = STEG_OK;
    char password[PASSWORD_MAX];

    memset(&payload, 0, sizeof(payload));
    memset(password, 0, sizeof(password));

    StegStatus status = read_file(options->carrier, &carrier, &carrier_size);

    if (status != STEG_OK)
    {
        code = fail(options->carrier, status);
        goto cleanup;
    }

    /*
     * with --encrypt or --password-stdin the password comes first, since
     * a keyed image gives no sign it needs one, without either it tries
     * a plain decode and only asks if it finds a version 1 encrypted header
     */
    if (options->encrypt || options->password_stdin)
    {
        status = read_password(options->password_stdin, options->password_stdin ? "" : "password: ",
                               password, sizeof(password));

        if (status != STEG_OK)
        {
            code = (int)status;
            goto cleanup;
        }

        status = steg_decode_encrypted(carrier, carrier_size, password, &payload);
    }
    else
    {
        status = steg_decode(carrier, carrier_size, &payload);

        if (status == STEG_ERR_CRYPTO && crypto_available())
        {
            status = read_password(0, "password: ", password, sizeof(password));

            if (status != STEG_OK)
            {
                code = (int)status;
                goto cleanup;
            }

            status = steg_decode_encrypted(carrier, carrier_size, password, &payload);
        }
    }

    if (status == STEG_ERR_CRYPTO)
    {
        if (crypto_available())
        {
            // one message for all three, telling them apart would say whether data is there
            fprintf(stderr, "steg: wrong password, damaged data, or nothing hidden\n");
        }
        else
        {
            fprintf(stderr, "steg: this file is encrypted, rebuild with libsodium to decode it\n");
        }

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
    crypto_wipe(password, sizeof(password));
    steg_free_payload(&payload);
    free(carrier);

    return code;
}

static int run_capacity(const Options *options)
{
    if (options->text != NULL || options->output != NULL || options->password_stdin)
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

    StegStatus status = load_image(options->carrier, &image);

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
        options->output != NULL || options->encrypt || options->password_stdin ||
        options->json || options->scan != NULL)
    {
        fprintf(stderr, "steg: diff only takes --original, --encoded and --map\n");
        return STEG_ERR_USAGE;
    }

    Image *original = NULL;
    Image *encoded = NULL;
    Image *map = NULL;
    DiffStats stats;
    int code = STEG_OK;

    StegStatus status = load_image(options->original, &original);

    if (status != STEG_OK)
    {
        code = fail(options->original, status);
        goto cleanup;
    }

    status = load_image(options->encoded, &encoded);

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
        status = save_image(options->map, map);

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

static const char *CHANNEL_NAMES[3] = { "blue", "green", "red" };

static const char *reason_name(DetectReason reason)
{
    switch (reason)
    {
        case DETECT_BY_SIGNATURE:
            return "signature";

        case DETECT_BY_CHI:
            return "chi-square";

        case DETECT_BY_SCAN:
            return "scan";

        case DETECT_BY_RS:
            return "rs";

        default:
            return "none";
    }
}

static void print_detect_text(const DetectReport *report, DetectReason reason)
{
    printf("samples           %zu pixel bytes\n", report->samples);

    if (report->signature.header_valid)
    {
        printf("signature         a valid steg header, %zu hidden bytes\n",
               report->signature.hidden_bytes);
    }
    else if (report->signature.has_magic)
    {
        printf("signature         STEG magic but the header does not parse\n");
    }
    else
    {
        printf("signature         none\n");
    }

    if (report->chi.p < 0.0)
    {
        printf("chi-square        not enough data\n");
    }
    else
    {
        printf("chi-square        p %.4f over %u value pairs\n", report->chi.p, report->chi.pairs);
    }

    printf("prefix scan       looks embedded for the first %.0f%% of samples, about %zu bytes\n",
           report->scan_fraction * 100.0, report->scan_bytes);

    printf("rs rate          ");

    for (int channel = 0; channel < 3; channel++)
    {
        if (report->rs[channel].valid)
        {
            printf(" %s %.3f", CHANNEL_NAMES[channel], report->rs[channel].rate);
        }
        else
        {
            printf(" %s none", CHANNEL_NAMES[channel]);
        }
    }

    if (report->rs_combined.valid)
    {
        printf(", combined %.3f\n", report->rs_combined.rate);
    }
    else
    {
        printf(", combined none\n");
    }

    switch (reason)
    {
        case DETECT_BY_SIGNATURE:
            printf("verdict           evidence of hidden data, a steg header is in the low bits\n");
            break;

        case DETECT_BY_CHI:
            printf("verdict           evidence of hidden data, chi-square p is at least %.2f\n",
                   DETECT_CHI_THRESHOLD);
            break;

        case DETECT_BY_SCAN:
            printf("verdict           evidence of hidden data, the prefix scan runs past %.0f%%\n",
                   DETECT_SCAN_FRACTION_THRESHOLD * 100.0);
            break;

        case DETECT_BY_RS:
            printf("verdict           evidence of hidden data, rs rate is above %.2f\n",
                   DETECT_RS_THRESHOLD);
            break;

        default:
            printf("verdict           no evidence, chi-square p under %.2f, scan within %.0f%%, "
                   "rs rate at most %.2f\n",
                   DETECT_CHI_THRESHOLD, DETECT_SCAN_FRACTION_THRESHOLD * 100.0, DETECT_RS_THRESHOLD);
            break;
    }
}

/* a number, or null when the test had nothing to say */
static void print_json_rate(const char *name, const DetectRs *rs, const char *after)
{
    if (rs->valid)
    {
        printf("    \"%s\": %.6f%s\n", name, rs->rate, after);
    }
    else
    {
        printf("    \"%s\": null%s\n", name, after);
    }
}

static void print_detect_json(const DetectReport *report, DetectReason reason)
{
    printf("{\n");
    printf("  \"samples\": %zu,\n", report->samples);
    printf("  \"signature\": { \"magic\": %s, \"header_valid\": %s, \"hidden_bytes\": %zu },\n",
           report->signature.has_magic ? "true" : "false",
           report->signature.header_valid ? "true" : "false",
           report->signature.hidden_bytes);

    if (report->chi.p < 0.0)
    {
        printf("  \"chi\": { \"p\": null, \"statistic\": %.6f, \"pairs\": %u },\n",
               report->chi.statistic, report->chi.pairs);
    }
    else
    {
        printf("  \"chi\": { \"p\": %.6f, \"statistic\": %.6f, \"pairs\": %u },\n",
               report->chi.p, report->chi.statistic, report->chi.pairs);
    }

    printf("  \"scan\": { \"fraction\": %.6f, \"bytes\": %zu },\n",
           report->scan_fraction, report->scan_bytes);
    printf("  \"rs\": {\n");
    print_json_rate("blue", &report->rs[0], ",");
    print_json_rate("green", &report->rs[1], ",");
    print_json_rate("red", &report->rs[2], ",");
    print_json_rate("combined", &report->rs_combined, "");
    printf("  },\n");
    printf("  \"verdict\": \"%s\",\n", reason == DETECT_NONE ? "clean" : "evidence");
    printf("  \"reason\": \"%s\"\n", reason_name(reason));
    printf("}\n");
}

/* one line per scan step, for plotting */
static StegStatus write_scan(const char *path, const double *scan_p, size_t samples)
{
    FILE *out = fopen(path, "w");

    if (out == NULL)
    {
        return STEG_ERR_IO;
    }

    int ok = fprintf(out, "step,fraction,samples,p\n") > 0;

    for (size_t step = 1; ok && step <= DETECT_SCAN_STEPS; step++)
    {
        /* the same prefix length detect_chi_scan used */
        size_t end = samples / DETECT_SCAN_STEPS * step + samples % DETECT_SCAN_STEPS * step / DETECT_SCAN_STEPS;

        if (scan_p[step - 1] < 0.0)
        {
            ok = fprintf(out, "%zu,%.4f,%zu,\n", step, (double)step / DETECT_SCAN_STEPS, end) > 0;
        }
        else
        {
            ok = fprintf(out, "%zu,%.4f,%zu,%.6f\n", step, (double)step / DETECT_SCAN_STEPS, end,
                         scan_p[step - 1]) > 0;
        }
    }

    if (fclose(out) != 0)
    {
        ok = 0;
    }

    return ok ? STEG_OK : STEG_ERR_IO;
}

static int run_detect(const Options *options)
{
    if (options->carrier == NULL)
    {
        fprintf(stderr, "steg: detect needs --carrier\n");
        return STEG_ERR_USAGE;
    }

    if (options->text != NULL || options->file != NULL || options->output != NULL ||
        options->encrypt || options->password_stdin || options->original != NULL ||
        options->encoded != NULL || options->map != NULL)
    {
        fprintf(stderr, "steg: detect only takes --carrier, --json and --scan\n");
        return STEG_ERR_USAGE;
    }

    Image *image = NULL;
    DetectReport report;
    double scan_p[DETECT_SCAN_STEPS];

    StegStatus status = load_image(options->carrier, &image);

    if (status != STEG_OK)
    {
        return fail(options->carrier, status);
    }

    status = steg_detect(image, &report, scan_p);

    free_image(image);

    if (status != STEG_OK)
    {
        return fail("detect", status);
    }

    if (options->scan != NULL)
    {
        status = write_scan(options->scan, scan_p, report.samples);

        if (status != STEG_OK)
        {
            return fail(options->scan, status);
        }
    }

    DetectReason reason = detect_verdict(&report);

    if (options->json)
    {
        print_detect_json(&report, reason);
    }
    else
    {
        print_detect_text(&report, reason);
    }

    if (fflush(stdout) != 0)
    {
        return fail("stdout", STEG_ERR_IO);
    }

    return reason == DETECT_NONE ? STEG_OK : STEG_EVIDENCE;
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
        strcmp(command, "capacity") != 0 && strcmp(command, "diff") != 0 &&
        strcmp(command, "detect") != 0)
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

    // decode reads parity whichever way it was written, so only encode has a use for it
    if (options.method != NULL && strcmp(command, "encode") != 0)
    {
        fprintf(stderr, "steg: --method only goes with encode\n");
        return STEG_ERR_USAGE;
    }

    int code = STEG_OK;

    if (strcmp(command, "diff") == 0)
    {
        code = run_diff(&options);
    }
    else if (options.carrier == NULL)
    {
        fprintf(stderr, "steg: --carrier is required\n");
        return STEG_ERR_USAGE;
    }
    else if (strcmp(command, "detect") == 0)
    {
        code = run_detect(&options);
    }
    else if (options.json || options.scan != NULL)
    {
        fprintf(stderr, "steg: --json and --scan only go with detect\n");
        return STEG_ERR_USAGE;
    }
    else if (strcmp(command, "encode") == 0)
    {
        code = run_encode(&options);
    }
    else if (strcmp(command, "decode") == 0)
    {
        code = run_decode(&options);
    }
    else
    {
        code = run_capacity(&options);
    }

    if (code == STEG_ERR_FORMAT)
    {
        explain_format_error(options.carrier);
        explain_format_error(options.original);
        explain_format_error(options.encoded);
    }

    return code;
}
