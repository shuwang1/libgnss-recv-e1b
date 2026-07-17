# libgnss-recv-e1b — Galileo E1-B software receiver (C port of gnss-rcv)
#
# Builds:
#   - vendored deps as static archives (libgnss-codes, libgnss-coding, pffft)
#   - the receiver library    build/libgnssrecv.a
#   - the CLI application      build/gnss-recv
#
# Layout: src/ (library), apps/ (executables), inc/ (public headers),
# lib/ (vendored code + git submodules).

CC      ?= gcc
CFLAGS  ?= -Wall -Wextra -O2 -g
CSTD     = -std=gnu11
DEPFLAGS = -MMD -MP
LDLIBS   = -lm

BUILD    = build

# --- vendored dependency source trees --------------------------------------
CODES_DIR  = lib/libgnss-codes
CODING_DIR = lib/libgnss-coding
PFFFT_DIR  = lib/pffft

CODES_SRCS  = $(shell find $(CODES_DIR)/src -name '*.c')
CODING_SRCS = $(wildcard $(CODING_DIR)/src/*.c)

INCLUDES = -Iinc -Isrc \
           -I$(CODES_DIR)/inc \
           -I$(CODING_DIR)/inc \
           -I$(PFFFT_DIR)

# --- receiver library + app -------------------------------------------------
RECV_SRCS = $(wildcard src/*.c)
RECV_OBJS = $(RECV_SRCS:src/%.c=$(BUILD)/recv/%.o)

CODES_OBJS  = $(CODES_SRCS:$(CODES_DIR)/%.c=$(BUILD)/codes/%.o)
CODING_OBJS = $(CODING_SRCS:$(CODING_DIR)/%.c=$(BUILD)/coding/%.o)
PFFFT_OBJ   = $(BUILD)/pffft/pffft.o

LIBRECV   = $(BUILD)/libgnssrecv.a
LIBCODES  = $(BUILD)/libgnss-codes.a
LIBCODING = $(BUILD)/libgnss-coding.a

APP_SRCS = $(wildcard apps/*.c)
APPS     = $(APP_SRCS:apps/%.c=$(BUILD)/%)

.PHONY: all clean deps app test
all: $(APPS)

# Build + run the hermetic tests (no recording needed).
test: $(BUILD)/gr_selftest $(BUILD)/gr_inavtest $(BUILD)/gr_synthtest $(BUILD)/gr_e2etest
	@echo "=== gr_selftest ==="  && $(BUILD)/gr_selftest  2>/dev/null
	@echo "=== gr_inavtest ==="  && $(BUILD)/gr_inavtest  2>/dev/null
	@echo "=== gr_synthtest ===" && $(BUILD)/gr_synthtest 2>/dev/null | grep -E '==|PASS|FAIL'
	@echo "=== gr_e2etest ==="   && $(BUILD)/gr_e2etest   2>/dev/null | grep -E '==|PASS|FAIL'

# --- link the app(s) --------------------------------------------------------
$(BUILD)/%: apps/%.c $(LIBRECV) $(LIBCODES) $(LIBCODING) $(PFFFT_OBJ)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CSTD) $(INCLUDES) $< $(LIBRECV) $(LIBCODES) $(LIBCODING) $(PFFFT_OBJ) $(LDLIBS) -o $@

# --- receiver static library ------------------------------------------------
$(LIBRECV): $(RECV_OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

$(BUILD)/recv/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CSTD) $(DEPFLAGS) $(INCLUDES) -c $< -o $@

-include $(RECV_OBJS:.o=.d)

# --- vendored dep archives --------------------------------------------------
$(LIBCODES): $(CODES_OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

$(BUILD)/codes/%.o: $(CODES_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) -O2 -fPIC -I$(CODES_DIR)/inc -c $< -o $@

$(LIBCODING): $(CODING_OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

$(BUILD)/coding/%.o: $(CODING_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) -O2 -fPIC -I$(CODING_DIR)/inc -c $< -o $@

$(PFFFT_OBJ): $(PFFFT_DIR)/pffft.c
	@mkdir -p $(dir $@)
	$(CC) -O2 -fPIC -c $< -o $@

clean:
	rm -rf $(BUILD)
