# SPDX-License-Identifier: BSD-2-Clause-Patent
# OpenMultiBoot C11 Reference Library, CLI & Conformance Makefile

CC       ?= cc
AR       ?= ar
PYTHON3  ?= python3

CFLAGS_COMMON := -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude
CFLAGS_SAN    ?= -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
LDFLAGS_SAN   ?= -fsanitize=address,undefined

BUILD_DIR := build
LIB       := $(BUILD_DIR)/libopenmultiboot.a
CLI       := $(BUILD_DIR)/multibootctl
TEST_C    := $(BUILD_DIR)/test_core_c11
CORE_OBJ  := $(BUILD_DIR)/omb_core.o
FREE_OBJ  := $(BUILD_DIR)/omb_core_freestanding.o

.PHONY: all lib cli test-c test-freestanding test-py test clean

all: lib cli

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(CORE_OBJ): src/core/omb_core.c include/openmultiboot/*.h | $(BUILD_DIR)
	$(CC) $(CFLAGS_COMMON) -O2 -c $< -o $@

lib: $(LIB)
$(LIB): $(CORE_OBJ)
	$(AR) rcs $@ $<

cli: $(CLI)
$(CLI): src/multibootctl/multibootctl.c $(LIB) include/openmultiboot/*.h | $(BUILD_DIR)
	$(CC) $(CFLAGS_COMMON) -O2 $< $(LIB) -o $@

$(TEST_C): tests/c/test_core_c11.c src/core/omb_core.c include/openmultiboot/*.h | $(BUILD_DIR)
	$(CC) $(CFLAGS_COMMON) $(CFLAGS_SAN) tests/c/test_core_c11.c src/core/omb_core.c $(LDFLAGS_SAN) -o $@

test-c: $(TEST_C)
	./$(TEST_C)

test-freestanding: src/core/omb_core.c include/openmultiboot/*.h | $(BUILD_DIR)
	$(CC) $(CFLAGS_COMMON) -ffreestanding -O2 -c $< -o $(FREE_OBJ)
	@UNDEF=$$(nm -u $(FREE_OBJ) | grep -v '^$$' || true); \
	if [ -n "$$UNDEF" ]; then echo "ERROR: freestanding object has undefined symbols: $$UNDEF" >&2; exit 1; fi
	@echo "Freestanding C11 compilation & zero-libc symbol check: PASS"

test-py: all $(TEST_C)
	$(PYTHON3) -m unittest discover -s tests -v

test: test-freestanding test-c test-py

clean:
	rm -rf $(BUILD_DIR)
