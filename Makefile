# SPDX-License-Identifier: BSD-2-Clause-Patent
# OpenMultiBoot C11 Reference Library, CLI & Conformance Makefile

CC       ?= cc
AR       ?= ar
LD       ?= ld
PYTHON3  ?= python3

CFLAGS_COMMON := -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude
CFLAGS_SAN    ?= -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
LDFLAGS_SAN   ?= -fsanitize=address,undefined

BUILD_DIR := build
LIB       := $(BUILD_DIR)/libopenmultiboot.a
CLI       := $(BUILD_DIR)/multibootctl
TEST_C    := $(BUILD_DIR)/test_core_c11
TEST_PICKER := $(BUILD_DIR)/test_picker_c11
CORE_OBJ  := $(BUILD_DIR)/omb_core.o
FREE_OBJ  := $(BUILD_DIR)/omb_core_freestanding.o
PICKER_SRC := edk2/OpenMultiBootPkg/Library/OpenMultiBootPickerLib/OpenMultiBootPickerLib.c
PICKER_FREE_OBJ := $(BUILD_DIR)/picker_freestanding.o
LINK_CHECK_OBJ  := $(BUILD_DIR)/picker_linkcheck.o

.PHONY: all lib cli test-c test-picker test-freestanding test-py test clean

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

# The picker .c resolves all its #include paths relative to itself, so the
# extra -I flags below are belt-and-braces, not strictly required (verified).
$(TEST_PICKER): tests/c/test_picker_c11.c $(PICKER_SRC) src/core/omb_core.c include/openmultiboot/*.h | $(BUILD_DIR)
	$(CC) $(CFLAGS_COMMON) $(CFLAGS_SAN) -Iinclude -Iedk2/OpenMultiBootPkg/Library/OpenMultiBootPickerLib \
		tests/c/test_picker_c11.c $(PICKER_SRC) src/core/omb_core.c $(LDFLAGS_SAN) -o $@

test-picker: $(TEST_PICKER)
	./$(TEST_PICKER)

# Picker freestanding check: -fno-stack-protector is required because the
# macOS toolchain injects ___stack_chk_fail/___stack_chk_guard into objects
# with ≥8-byte stack buffers (the 64-byte raw control block); the picker .c
# itself remains zero-libc (verified via the partial link below).
test-freestanding: src/core/omb_core.c $(PICKER_SRC) include/openmultiboot/*.h | $(BUILD_DIR)
	$(CC) $(CFLAGS_COMMON) -ffreestanding -O2 -c $< -o $(FREE_OBJ)
	@UNDEF=$$(nm -u $(FREE_OBJ) | grep -v '^$$' || true); \
	if [ -n "$$UNDEF" ]; then echo "ERROR: freestanding object has undefined symbols: $$UNDEF" >&2; exit 1; fi
	@echo "Freestanding C11 compilation & zero-libc symbol check: PASS"
	$(CC) $(CFLAGS_COMMON) -ffreestanding -O2 -fno-stack-protector -c $(PICKER_SRC) -o $(PICKER_FREE_OBJ)
	$(LD) -r $(FREE_OBJ) $(PICKER_FREE_OBJ) -o $(LINK_CHECK_OBJ)
	@UNDEF=$$(nm -u $(LINK_CHECK_OBJ) | grep -v '^$$' || true); \
	if [ -n "$$UNDEF" ]; then echo "ERROR: freestanding picker object has undefined symbols: $$UNDEF" >&2; exit 1; fi
	@echo "Freestanding picker C11 compilation & zero-libc symbol check: PASS"

test-py: all $(TEST_C)
	$(PYTHON3) -m unittest discover -s tests -v

test: test-freestanding test-c test-picker test-py

clean:
	rm -rf $(BUILD_DIR)
