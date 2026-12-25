# mini-regex - C11 regular expression engine
#
#   make            build ./mini-regex and ./libminiregex.a
#   make test       unit tests + differential tests against Python re
#   make test-san   the same under AddressSanitizer, UBSan and LSan
#   make bench      throughput and pathological-pattern benchmarks
#   make fuzz       larger randomized differential run
#   make clean      remove build outputs

CC ?= cc
AR ?= ar
PYTHON ?= python3 -u

OUT_DIR := build
OPT := -O2
SAN_FLAGS :=
ifeq ($(SAN),1)
OUT_DIR := build-san
OPT := -O1
SAN_FLAGS := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
endif

ifeq ($(OUT_DIR),build)
TARGET_BIN := mini-regex
TARGET_LIB := libminiregex.a
else
TARGET_BIN := $(OUT_DIR)/mini-regex
TARGET_LIB := $(OUT_DIR)/libminiregex.a
endif

# Keep absolute build paths out of the debug info: builds are reproducible
# regardless of the checkout location.
DEBUG_MAP := -fdebug-prefix-map=$(CURDIR)=. -ffile-prefix-map=$(CURDIR)=.
ALL_CFLAGS := -std=c11 $(OPT) -g -Wall -Wextra -Wpedantic $(SAN_FLAGS) \
              $(DEBUG_MAP) -Iinclude -Isrc $(CFLAGS)

OBJ_DIR := $(OUT_DIR)/obj
TEST_UNIT := $(OUT_DIR)/test_unit
PROBE := $(OUT_DIR)/rx_probe
LIB_OBJS := $(addprefix $(OBJ_DIR)/,miniregex.o parse.o compile.o vm.o)

.PHONY: all test test-san fuzz bench bench-run clean

all: $(TARGET_BIN) $(TARGET_LIB)

$(OBJ_DIR):
	mkdir -p $(OBJ_DIR)

$(OBJ_DIR)/%.o: src/%.c src/internal.h include/miniregex.h | $(OBJ_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(OBJ_DIR)/cli_main.o: cli/main.c include/miniregex.h | $(OBJ_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(OBJ_DIR)/test_unit.o: tests/test_unit.c include/miniregex.h | $(OBJ_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(OBJ_DIR)/rx_probe.o: tests/rx_probe.c include/miniregex.h | $(OBJ_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(OBJ_DIR)/bench.o: bench/bench.c include/miniregex.h | $(OBJ_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(TARGET_LIB): $(LIB_OBJS)
	$(AR) rcs $@ $^

$(TARGET_BIN): $(OBJ_DIR)/cli_main.o $(TARGET_LIB)
	$(CC) $(ALL_CFLAGS) $^ -o $@

$(TEST_UNIT): $(OBJ_DIR)/test_unit.o $(TARGET_LIB)
	$(CC) $(ALL_CFLAGS) $^ -o $@

$(PROBE): $(OBJ_DIR)/rx_probe.o $(TARGET_LIB)
	$(CC) $(ALL_CFLAGS) $^ -o $@

$(OUT_DIR)/bench: $(OBJ_DIR)/bench.o $(TARGET_LIB)
	$(CC) $(ALL_CFLAGS) $^ -o $@

test: all $(TEST_UNIT) $(PROBE)
	$(TEST_UNIT)
	RX_PROBE=$(PROBE) RX_BIN=$(TARGET_BIN) $(PYTHON) tests/difftest.py
	RX_BIN=$(TARGET_BIN) $(PYTHON) tests/test_cli.py

test-san:
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
	UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
	$(MAKE) SAN=1 test

fuzz: all $(PROBE)
	RX_PROBE=$(PROBE) RX_BIN=$(TARGET_BIN) $(PYTHON) tests/difftest.py \
		--cases 25000 --seed 424242

bench:
	$(MAKE) SAN=0 bench-run

bench-run: $(OUT_DIR)/bench $(TARGET_BIN)
	$(PYTHON) scripts/bench.py --bench $(OUT_DIR)/bench --rx-bin ./$(TARGET_BIN)

clean:
	rm -rf build build-san mini-regex libminiregex.a
