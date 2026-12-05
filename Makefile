# every build uses the same warnings, the only thing that changes
# between release, debug, sanitize and coverage is MODE_FLAGS
#
#   make              release build, binary ends up in build/release/steg
#   make debug        no optimisation and full debug info, in build/debug
#   make sanitize     asan and ubsan build, then runs the tests with it
#   make coverage     coverage build, runs the tests, prints line coverage
#   make test         runs the criterion tests, then the cli checks in tests/cli_test.sh
#   make memcheck     runs the tests under valgrind
#   make fuzz         runs each libfuzzer harness for FUZZ_SECONDS, needs clang
#   make wasm         builds the web page into build/web, needs emcc from emsdk and node
#   make wasm-check   checks the wasm build gives byte identical images to the native one
#   make web-test     checks the page's size budget and drives it in chrome
#   make bench        times encode, decode and detect in memory, see docs/BENCHMARKS.md
#   make tidy         runs clang-tidy on src/ with the checks in .clang-tidy
#   make eval         measures steg detect on 300 div2k photos, writes docs/DETECTION.md
#                     needs network, imagemagick, python3 and matplotlib, takes minutes
#   make clean        removes build/ and the engine copied into web/public
#
# test can be pointed at another mode, for example make test BUILD_MODE=debug

CC = cc

WARNINGS = -std=c11 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror

# getopt_long is a gnu extension so plain c11 does not declare it
# -MMD -MP write a .d file next to each object so that editing a
# header rebuilds every .c file that includes it
CPPFLAGS = -D_GNU_SOURCE -MMD -MP

BUILD_MODE ?= release

ifeq ($(BUILD_MODE),release)
MODE_FLAGS = -O2
else ifeq ($(BUILD_MODE),debug)
MODE_FLAGS = -O0 -g
else ifeq ($(BUILD_MODE),sanitize)
# no recover means the first ubsan report fails the run instead of
# printing a line that scrolls past
MODE_FLAGS = -O1 -g -fno-omit-frame-pointer \
             -fsanitize=address,undefined -fno-sanitize-recover=all
else ifeq ($(BUILD_MODE),coverage)
MODE_FLAGS = -O0 -g --coverage
else
$(error unknown BUILD_MODE '$(BUILD_MODE)', use release, debug, sanitize or coverage)
endif

CFLAGS = $(WARNINGS) $(MODE_FLAGS)
LDFLAGS = $(MODE_FLAGS)

# encryption is only built in when pkg-config can find libsodium, make
# NO_SODIUM=1 builds without it even when it is there, which is how ci
# checks the build that has no encryption still works, run make clean
# when switching between the two since the objects share a folder
ifeq ($(NO_SODIUM),)
ifeq ($(shell pkg-config --exists libsodium 2>/dev/null && echo yes),yes)
SODIUM_CPPFLAGS = -DHAVE_SODIUM $(shell pkg-config --cflags libsodium)
CPPFLAGS += $(SODIUM_CPPFLAGS)
LIBS = $(shell pkg-config --libs libsodium)
endif
endif

# png carriers need libpng, unlike libsodium it is not optional, see check-libpng
PNG_CFLAGS = $(shell pkg-config --cflags libpng 2>/dev/null)
LIBS += $(shell pkg-config --libs libpng 2>/dev/null)

# detect.c needs log, exp, sqrt and lgamma from the c maths library
LIBS += -lm

# each mode gets its own folder so a sanitizer object never ends up
# linked into a release binary
OUT = build/$(BUILD_MODE)

SRCS = $(wildcard src/*.c)
OBJS = $(SRCS:src/%.c=$(OUT)/%.o)

# the tests link everything except main because criterion brings its own
LIB_OBJS = $(filter-out $(OUT)/main.o,$(OBJS))

# the fuzz harnesses have no main of their own and only build with clang
TEST_SRCS = $(filter-out tests/fuzz_%.c,$(wildcard tests/*.c))
TEST_OBJS = $(TEST_SRCS:tests/%.c=$(OUT)/tests/%.o)

BIN = $(OUT)/steg
TEST_BIN = $(OUT)/test_steg

# small helper the cli test script uses to make carrier images
TOOL = $(OUT)/make_bmp
TOOL_OBJS = $(OUT)/tests/tools/make_bmp.o $(OUT)/tests/bmp_helper.o

# only used by the test targets, so a plain make still works on a
# machine without criterion installed
CRITERION_CFLAGS = $(shell pkg-config --cflags criterion 2>/dev/null)
CRITERION_LIBS = $(shell pkg-config --libs criterion 2>/dev/null)

.PHONY: all debug sanitize coverage test memcheck fuzz wasm wasm-check web-test bench tidy clean check-criterion check-emcc check-libpng eval

all: $(BIN)

debug:
	$(MAKE) BUILD_MODE=debug all

sanitize:
	$(MAKE) BUILD_MODE=sanitize all test

# the cli script runs the coverage build of steg too, so main.c counts
# old counts are cleared first so a second run does not add onto the first
coverage:
	rm -f build/coverage/*.gcda build/coverage/tests/*.gcda
	$(MAKE) BUILD_MODE=coverage test
	@echo
	@gcov -n -o build/coverage $(SRCS) | awk -f tests/coverage.awk

# the unit tests first, then the real binary run the way a user would
test: $(TEST_BIN) $(BIN) $(TOOL)
	./$(TEST_BIN)
	sh tests/cli_test.sh $(BIN) $(TOOL)

# criterion runs each test in a child process, valgrind has to
# follow the children or it only ever sees the runner
#
# criterion also throws away the exit code valgrind gives a child,
# so instead every process writes its own log and any log without
# a clean error summary fails the target
memcheck:
	@command -v valgrind >/dev/null || { \
	    echo "error: valgrind is not installed, on ubuntu run: sudo apt install valgrind" >&2; \
	    exit 1; }
	$(MAKE) BUILD_MODE=debug build/debug/test_steg build/debug/steg build/debug/make_bmp
	rm -f build/debug/valgrind.*
	valgrind --leak-check=full --errors-for-leak-kinds=definite \
	    --trace-children=yes --log-file=build/debug/valgrind.%p \
	    ./build/debug/test_steg
	@if grep -L "ERROR SUMMARY: 0 errors" build/debug/valgrind.* | grep -q . ; then \
	    echo "valgrind found problems, see these logs:" >&2; \
	    grep -L "ERROR SUMMARY: 0 errors" build/debug/valgrind.* >&2; \
	    exit 1; fi
	@echo "valgrind: no errors and no definite leaks in any test process"
	RUN="valgrind -q --leak-check=full --errors-for-leak-kinds=definite --error-exitcode=99" \
	    sh tests/cli_test.sh build/debug/steg build/debug/make_bmp

# the fuzzers are built in one step straight from the sources, with
# their own flags, so they never mix with the gcc objects of the other
# modes, make fuzz runs each harness for FUZZ_SECONDS, one after the
# other, each with its own corpus so neither inherits the other's inputs
FUZZ_SECONDS ?= 60
FUZZ_FLAGS = -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
FUZZ_HARNESSES = decode detect keyed png
FUZZ_BINS = $(FUZZ_HARNESSES:%=build/fuzz/fuzz_%)

fuzz: $(FUZZ_BINS) build/release/steg
	# photo.bmp is left out, at 196 kb it would make libfuzzer try inputs
	# that large and run far fewer of them, the small fixtures reach the
	# same code
	for harness in $(FUZZ_HARNESSES); do \
	    mkdir -p build/fuzz/corpus_$$harness && \
	    cp tests/fixtures/normal.bmp tests/fixtures/top_down.bmp tests/fixtures/v5_icc.bmp \
	        build/fuzz/corpus_$$harness/ && \
	    ./build/release/steg encode --carrier tests/fixtures/normal.bmp \
	        --text "a seed with something hidden in it" \
	        --output build/fuzz/corpus_$$harness/encoded.bmp || exit 1; \
	done
	# the png harness starts from pngs instead, a bmp seed would only
	# ever be refused at the signature
	rm -f build/fuzz/corpus_png/*.bmp
	cp tests/fixtures/rgb.png tests/fixtures/rgba.png tests/fixtures/palette.png \
	    tests/fixtures/gray16.png build/fuzz/corpus_png/
	./build/release/steg encode --carrier tests/fixtures/rgba.png \
	    --text "a seed with something hidden in it" \
	    --output build/fuzz/corpus_png/encoded.png
	./build/fuzz/fuzz_decode -max_total_time=$(FUZZ_SECONDS) -print_final_stats=1 \
	    -artifact_prefix=build/fuzz/ build/fuzz/corpus_decode
	./build/fuzz/fuzz_detect -max_total_time=$(FUZZ_SECONDS) -print_final_stats=1 \
	    -artifact_prefix=build/fuzz/detect- build/fuzz/corpus_detect
	./build/fuzz/fuzz_keyed -max_total_time=$(FUZZ_SECONDS) -print_final_stats=1 \
	    -artifact_prefix=build/fuzz/keyed- build/fuzz/corpus_keyed
	./build/fuzz/fuzz_png -max_total_time=$(FUZZ_SECONDS) -print_final_stats=1 \
	    -artifact_prefix=build/fuzz/png- build/fuzz/corpus_png

build/fuzz/fuzz_%: $(filter-out src/main.c,$(SRCS)) tests/fuzz_%.c
	@command -v clang >/dev/null || { \
	    echo "error: make fuzz needs clang, on ubuntu run: sudo apt install clang libclang-rt-18-dev" >&2; \
	    exit 1; }
	@mkdir -p $(dir $@)
	clang -D_GNU_SOURCE $(SODIUM_CPPFLAGS) $(PNG_CFLAGS) $(WARNINGS) $(FUZZ_FLAGS) -Isrc -o $@ $^ $(LIBS)

# not part of make test, it downloads about 3.5 gb the first time and
# runs steg encode and detect about 6300 times, COVERS can point the
# download somewhere with more room
COVERS ?= build/eval/covers

eval: $(BIN)
	sh eval/fetch_covers.sh $(COVERS)
	python3 eval/run_eval.py --steg $(BIN) --covers $(COVERS)

# the web page links the same sources as the cli, minus main.c, plus
# web/wasm_api.c, which is the only thing javascript calls, and
# web/exports.txt lists the functions javascript is allowed to see,
# emscripten ships its own libpng and zlib, USE_LIBPNG fetches and
# builds them the first time and is needed on compile and link both
#
# the engine goes into web/public/engine, where vite serves it in
# development and copies it into build/web on a build, it is an es
# module so the page can load it after first paint with import()
WASM_OUT = build/web
ENGINE = web/public/engine/steg.js
WASM_PNG = -sUSE_LIBPNG=1
WASM_FLAGS = -O2 $(WASM_PNG) -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createSteg \
             -sALLOW_MEMORY_GROWTH=1 -sENVIRONMENT=web,node -sEXPORTED_FUNCTIONS=@web/exports.txt \
             -sEXPORTED_RUNTIME_METHODS=HEAPU8,UTF8ToString,stringToUTF8,lengthBytesUTF8
WASM_SRCS = $(filter-out src/main.c,$(SRCS)) web/wasm_api.c
WASM_OBJS = $(patsubst %.c,build/wasm/%.o,$(notdir $(WASM_SRCS)))
WEB_SRCS = $(wildcard web/src/*.ts web/src/*.css) web/index.html web/vite.config.ts web/tsconfig.json

# npm ci only reruns when the lock file changes
wasm: $(WASM_OUT)/index.html

$(WASM_OUT)/index.html: $(ENGINE) $(WEB_SRCS) web/node_modules/.package-lock.json
	cd web && npm run build

web/node_modules/.package-lock.json: web/package-lock.json
	cd web && npm ci

check-emcc:
	@command -v emcc >/dev/null || { \
	    echo "error: make wasm needs emcc, install emsdk and run: source emsdk/emsdk_env.sh" >&2; \
	    exit 1; }

# -Werror is on for every c file, the link step is left without it
# because emcc reports its own tool version notices as warnings
$(ENGINE): $(WASM_OBJS) web/exports.txt
	@mkdir -p $(dir $@)
	emcc $(WASM_FLAGS) -o $@ $(WASM_OBJS)

build/wasm/%.o: src/%.c | check-emcc
	@mkdir -p $(dir $@)
	emcc -D_GNU_SOURCE $(WASM_PNG) $(WARNINGS) -O2 -c $< -o $@

build/wasm/%.o: web/%.c | check-emcc
	@mkdir -p $(dir $@)
	emcc -D_GNU_SOURCE $(WARNINGS) -O2 -Isrc -c $< -o $@

wasm-check: $(ENGINE) build/release/steg build/release/make_bmp
	sh tests/wasm_check.sh build/release/steg build/release/make_bmp $(ENGINE)

# the browser tests drive the built page in chrome, CHROME can point
# at a chrome or chromium binary when it is not in the usual place
web-test: wasm build/release/steg
	cd web && npm run size && npm test

check-libpng:
	@pkg-config --exists libpng || { \
	    echo "error: pkg-config cannot find libpng" >&2; \
	    echo "  ubuntu or debian: sudo apt install libpng-dev pkg-config" >&2; \
	    echo "  macos: brew install libpng pkg-config" >&2; \
	    exit 1; }

check-criterion:
	@pkg-config --exists criterion || { \
	    echo "error: pkg-config cannot find criterion" >&2; \
	    echo "  ubuntu or debian: sudo apt install libcriterion-dev pkg-config" >&2; \
	    echo "  macos: brew install criterion pkg-config" >&2; \
	    exit 1; }

$(BIN): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(TEST_BIN): $(LIB_OBJS) $(TEST_OBJS) | check-criterion
	$(CC) $(LDFLAGS) -o $@ $(LIB_OBJS) $(TEST_OBJS) $(CRITERION_LIBS) $(LIBS)

$(TOOL): $(TOOL_OBJS) $(LIB_OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(OUT)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

# the only file that includes png.h
$(OUT)/pngfile.o: src/pngfile.c | check-libpng
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(PNG_CFLAGS) $(CFLAGS) -c $< -o $@

# static analysis with the checks in .clang-tidy, any finding fails
tidy:
	@command -v clang-tidy >/dev/null || { \
	    echo "error: make tidy needs clang-tidy, on ubuntu run: sudo apt install clang-tidy" >&2; \
	    exit 1; }
	clang-tidy --quiet $(SRCS) -- -D_GNU_SOURCE $(SODIUM_CPPFLAGS) $(PNG_CFLAGS) -std=c11

# always the release build, a benchmark of a debug or sanitizer build
# would measure the instrumentation
bench:
	$(MAKE) BUILD_MODE=release build/release/bench
	./build/release/bench $(BENCH_RUNS)

$(OUT)/bench: $(OUT)/benchobj/bench.o $(LIB_OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

$(OUT)/benchobj/%.o: bench/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Isrc -c $< -o $@

$(OUT)/tests/tools/%.o: tests/tools/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Isrc -Itests -c $< -o $@

$(OUT)/tests/%.o: tests/%.c | check-criterion
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Isrc $(CRITERION_CFLAGS) $(PNG_CFLAGS) -c $< -o $@

clean:
	rm -rf build web/public/engine

-include $(OBJS:.o=.d) $(TEST_OBJS:.o=.d) $(TOOL_OBJS:.o=.d) $(OUT)/benchobj/bench.d
