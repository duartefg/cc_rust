CC       := gcc
CFLAGS   := -std=c11 -pedantic-errors -Wall -Wextra -Wvla -g -O1 -fsanitize=address,undefined -pthread -Iinclude
DEPFLAGS := -MMD -MP

SRC_DIR  := src
OBJ_DIR  := build
TEST_DIR := tests
TARGET   := cc_rust

SRCS     := $(wildcard $(SRC_DIR)/*.c)
OBJS     := $(patsubst $(SRC_DIR)/%.c,$(OBJ_DIR)/%.o,$(SRCS))
DEPS     := $(OBJS:.o=.d)

.PHONY: all clean run test difftest fuzz self self-test self-check

# The compiler that `make test` checks: the one built here, unless given, as `make self-test`
# gives the self-hosted one. The test scripts read it from the environment.
CC_RUST ?= ./$(TARGET)
export CC_RUST

# Differential testing against gcc: `make test` runs a fixed seed range so CI is
# reproducible; `make fuzz` explores new seeds (override with SEED=... N=...).
FUZZ_CI_SEEDS := 40
ABI_CI_SEEDS  := 20
SEED ?= $(shell date +%s)
N    ?= 200

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) $(OBJS) -o $@

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

$(OBJ_DIR):
	mkdir -p $(OBJ_DIR)

run: $(TARGET)
	./$(TARGET) --help

test: $(TARGET) | $(OBJ_DIR)
	@echo "=== Running Positive Codegen & Execution Tests ==="
	$(CC_RUST) $(TEST_DIR)/test_prog.c -o $(OBJ_DIR)/test_prog
	@out=$$(./$(OBJ_DIR)/test_prog); \
	echo "  test_prog      -> $$out"; \
	[ "$$out" = "fib(10) = 55" ]
	$(CC_RUST) $(TEST_DIR)/auto_drop_test.c -o $(OBJ_DIR)/auto_drop_test
	@out=$$(./$(OBJ_DIR)/auto_drop_test); \
	echo "  auto_drop_test -> $$out"; \
	[ "$$out" = "Result with auto-drop = 17" ]
	$(CC_RUST) $(TEST_DIR)/features_test.c -o $(OBJ_DIR)/features_test
	@out=$$(./$(OBJ_DIR)/features_test); \
	echo "  features_test  -> $$out"; \
	[ "$$out" = "Array length = 6, Total = 235" ]
	$(CC_RUST) $(TEST_DIR)/control_str_test.c -o $(OBJ_DIR)/control_str_test
	@out=$$(./$(OBJ_DIR)/control_str_test); \
	echo "  control_str_test -> $$out"; \
	[ "$$out" = "Vowels = 1, Digits = 4" ]
	$(CC_RUST) $(TEST_DIR)/codegen_regress_test.c -o $(OBJ_DIR)/codegen_regress_test
	@out=$$(./$(OBJ_DIR)/codegen_regress_test); \
	echo "  codegen_regress_test -> $$out"; \
	[ "$$out" = "sc=3/2 copied=154 many=8721" ]
	$(CC_RUST) $(TEST_DIR)/align_test.c -S -o $(OBJ_DIR)/align_test.s
	$(CC) -O0 $(OBJ_DIR)/align_test.s $(TEST_DIR)/align_check.c -o $(OBJ_DIR)/align_test
	@./$(OBJ_DIR)/align_test || { echo "FAIL: call-site %rsp not 16-byte aligned"; exit 1; }
	@echo "  align_test -> all call sites 16-byte aligned"
	$(CC_RUST) $(TEST_DIR)/bitwise_test.c -o $(OBJ_DIR)/bitwise_test
	@out=$$(./$(OBJ_DIR)/bitwise_test); \
	echo "  bitwise_test -> $$out"; \
	[ "$$out" = "ops=1181 prec=16 r=2081312 s=13 m=240" ]
	$(CC_RUST) $(TEST_DIR)/float_test.c -o $(OBJ_DIR)/float_test
	@./$(OBJ_DIR)/float_test > $(OBJ_DIR)/float_out.txt
	@printf '%s\n' \
		'arith 3.75 -0.75 1.125' \
		'mixed 2.5 3.5 7.75' \
		'float 0.3 2.5 1.6' \
		'cmp 21 2 0' \
		'unary -1.5 1 1101' \
		'conv -11 65 -2' \
		'compound 4 3.375 3.25' \
		'calls 2.75 1155 0.05' \
		'struct 7 4 7' \
		'loop 2.083333 1 1' > $(OBJ_DIR)/float_expected.txt
	@diff $(OBJ_DIR)/float_out.txt $(OBJ_DIR)/float_expected.txt || { echo "FAIL: float_test output differs"; exit 1; }
	@echo "  float_test     -> SSE arithmetic, NaN compares, conversions match gcc"
	$(CC_RUST) $(TEST_DIR)/float_abi.c -S -o $(OBJ_DIR)/float_abi.s
	$(CC) -O0 $(OBJ_DIR)/float_abi.s $(TEST_DIR)/float_abi_check.c -o $(OBJ_DIR)/float_abi
	@./$(OBJ_DIR)/float_abi || { echo "FAIL: float/double ABI mismatch with gcc"; exit 1; }
	@echo "  float_abi      -> xmm and variadic args/returns interoperate with gcc both ways"
	$(CC_RUST) $(TEST_DIR)/variadic_test.c -o $(OBJ_DIR)/variadic_test
	@./$(OBJ_DIR)/variadic_test > $(OBJ_DIR)/variadic_out.txt
	@diff $(OBJ_DIR)/variadic_out.txt $(TEST_DIR)/variadic_test.expected || { echo "FAIL: variadic_test output differs"; exit 1; }
	@echo "  variadic_test  -> printf/vprintf calls and va_start/va_arg/va_copy match gcc"
	@echo "=== Running Negative Compile-Time Safety Tests ==="
	@if $(CC_RUST) $(TEST_DIR)/use_after_move.c --no-color -o $(OBJ_DIR)/use_after_move 2> $(OBJ_DIR)/move_err.txt; then \
		echo "FAIL: use_after_move.c should have been rejected!"; exit 1; \
	fi
	@grep -q "error: use of moved pointer \`p\`" $(OBJ_DIR)/move_err.txt
	@grep -q "note: value moved here" $(OBJ_DIR)/move_err.txt
	@echo "  use_after_move -> caught at compile time with move-site note!"
	@if $(CC_RUST) $(TEST_DIR)/bitwise_type_error.c --no-color -o $(OBJ_DIR)/bitwise_type_error 2> $(OBJ_DIR)/bitwise_err.txt; then \
		echo "FAIL: bitwise_type_error.c should have been rejected!"; exit 1; \
	fi
	@grep -q "error: cannot apply \`&\` to \`double\` and \`int\`" $(OBJ_DIR)/bitwise_err.txt
	@grep -q "error: cannot apply \`%=\` to \`double\` and \`int\`" $(OBJ_DIR)/bitwise_err.txt
	@echo "  bitwise_type_error -> non-integer operands rejected"
	@# Each tests/reject/*.c must fail with exactly its `// expect-error:` lines (plus any `// expect-note:`).
	@# A test is checked together with the files its `// also-compile:` lines name, next to it.
	@for f in $(TEST_DIR)/reject/*.c; do \
		err=$(OBJ_DIR)/reject_err.txt; \
		also=$$(sed -n "s|^// also-compile: |$$(dirname $$f)/|p" $$f); \
		if timeout 10 $(CC_RUST) $$f $$also --no-color -o $(OBJ_DIR)/reject_bin 2> $$err; then \
			echo "FAIL: $$f should have been rejected"; exit 1; \
		fi; \
		want=$$(grep -c '^// expect-error: ' $$f); \
		got=$$(grep -c '^error: ' $$err); got=$$((got - 1)); \
		if [ "$$want" -ne "$$got" ]; then \
			echo "FAIL: $$f: expected $$want error(s), got $$got:"; cat $$err; exit 1; \
		fi; \
		sed -n 's,^// expect-\(error\|note\): \(.*\),\1: \2,p' $$f | while IFS= read -r line; do \
			grep -qxF "$$line" $$err || { echo "FAIL: $$f: missing \"$$line\":"; cat $$err; exit 1; }; \
		done || exit 1; \
		echo "  reject/$$(basename $$f) -> $$(sed -n 's|^// expect-error: ||p' $$f | head -1)"; \
	done
	@echo "=== Running Safety Checker Acceptance Tests (no false positives) ==="
	@# Each tests/accept/*.c must compile cleanly and exit with its `// expect-exit:` status
	@for f in $(TEST_DIR)/accept/*.c; do \
		name=$$(basename $$f .c); \
		also=$$(sed -n "s|^// also-compile: |$$(dirname $$f)/|p" $$f); \
		$(CC_RUST) $$f $$also --no-color -o $(OBJ_DIR)/accept_$$name || { echo "FAIL: $$f was rejected"; exit 1; }; \
		want=$$(sed -n 's|^// expect-exit: ||p' $$f); \
		./$(OBJ_DIR)/accept_$$name; got=$$?; \
		if [ "$$want" != "$$got" ]; then echo "FAIL: $$f exited $$got, expected $$want"; exit 1; fi; \
		echo "  accept/$$name.c -> exit $$got"; \
	done
	@# With --no-safety a program is plain C: nothing is checked, and no free() is inserted
	@if $(CC_RUST) $(TEST_DIR)/no_safety.c --no-color -o $(OBJ_DIR)/no_safety 2> /dev/null; then \
		echo "FAIL: no_safety.c should have been rejected without --no-safety"; exit 1; \
	fi
	$(CC_RUST) $(TEST_DIR)/no_safety.c --no-safety -o $(OBJ_DIR)/no_safety
	@./$(OBJ_DIR)/no_safety || { echo "FAIL: --no-safety changed what the program does"; exit 1; }
	@echo "  no_safety      -> --no-safety inserts no free()"
	@echo "=== Running Size Limit Tests (no silently dropped code) ==="
	@python3 $(TEST_DIR)/limits.py $(CC_RUST) $(OBJ_DIR)/limits
	@$(MAKE) --no-print-directory self-check
	@$(MAKE) --no-print-directory difftest
	@echo "=== All tests passed! ==="

difftest: $(TARGET)
	@echo "=== Running Differential Tests vs gcc ==="
	@$(TEST_DIR)/difftest.sh $(TEST_DIR)/diff/*.c $(TEST_DIR)/float_test.c $(TEST_DIR)/variadic_test.c
	@# Programs using the system headers, read by our preprocessor; then the same
	@# programs preprocessed by gcc, which takes the headers' GCC-only paths
	@WORK=$(OBJ_DIR)/headers/direct $(TEST_DIR)/difftest.sh $(TEST_DIR)/headers/*.c
	@$(TEST_DIR)/headers.sh $(TEST_DIR)/headers/hello.c
	@# Macro expansion, token for token against `gcc -E`
	@$(TEST_DIR)/pp.sh $(TEST_DIR)/pp/*.c
	@$(TEST_DIR)/fuzz/fuzz.sh 1 $(FUZZ_CI_SEEDS)
	@# Initializer lists: designators, left-out braces, overridden members
	@GEN=init_gen.py WORK=$(OBJ_DIR)/fuzz_init $(TEST_DIR)/fuzz/fuzz.sh 1 $(FUZZ_CI_SEEDS)
	@# The free() calls we insert must not break valid programs
	@$(TEST_DIR)/fuzz/own.sh 1 $(FUZZ_CI_SEEDS)
	@# Bit-fields: layout, reading, writing and initializers
	@GEN=bits_gen.py WORK=$(OBJ_DIR)/fuzz_bits $(TEST_DIR)/fuzz/fuzz.sh 1 $(FUZZ_CI_SEEDS)
	@# Structs by value, between code compiled by cc_rust and by gcc
	@$(TEST_DIR)/fuzz/abi.sh 1 $(ABI_CI_SEEDS)

fuzz: $(TARGET)
	@$(TEST_DIR)/fuzz/fuzz.sh $(SEED) $(N)
	@GEN=init_gen.py WORK=$(OBJ_DIR)/fuzz_init $(TEST_DIR)/fuzz/fuzz.sh $(SEED) $(N)
	@GEN=bits_gen.py WORK=$(OBJ_DIR)/fuzz_bits $(TEST_DIR)/fuzz/fuzz.sh $(SEED) $(N)
	@$(TEST_DIR)/fuzz/own.sh $(SEED) $(N)
	@$(TEST_DIR)/fuzz/abi.sh $(SEED) $(N)

# Self-hosting. Stage 1 is the compiler gcc builds (`cc_rust`); stage 2 is the compiler
# stage 1 builds from the same source, and stage 3 the one stage 2 builds. cc_rust writes
# assembly, which gcc assembles and links, as cc_rust's own driver does. Stage 2 and 3 must
# be the same, assembly file for assembly file: a compiler built by gcc and one built by
# cc_rust compile cc_rust alike.
SELF_DIR := $(OBJ_DIR)/self
HDRS     := $(wildcard include/*.h)
STAGE2   := $(SELF_DIR)/stage2/cc_rust
STAGE3   := $(SELF_DIR)/stage3/cc_rust

# Each stage compiles all the files in one run, with the safety checks, which need them
# together: the compiler it builds has the `free()` calls and drop flags they insert. The
# assembly goes to the stage's directory, one `.s` per file.
$(SELF_DIR)/stage2/sources.stamp: $(SRCS) $(HDRS) $(TARGET)
	@mkdir -p $(@D)
	cd $(@D) && $(abspath $(TARGET)) $(abspath $(SRCS)) -I$(abspath include) --no-color -S
	@touch $@

$(SELF_DIR)/stage3/sources.stamp: $(SRCS) $(HDRS) $(STAGE2)
	@mkdir -p $(@D)
	cd $(@D) && $(abspath $(STAGE2)) $(abspath $(SRCS)) -I$(abspath include) --no-color -S
	@touch $@

$(STAGE2): $(SELF_DIR)/stage2/sources.stamp
	$(CC) $(patsubst $(SRC_DIR)/%.c,$(SELF_DIR)/stage2/%.s,$(SRCS)) -pthread -lm -o $@

$(STAGE3): $(SELF_DIR)/stage3/sources.stamp
	$(CC) $(patsubst $(SRC_DIR)/%.c,$(SELF_DIR)/stage3/%.s,$(SRCS)) -pthread -lm -o $@

self: $(STAGE3)
	@for f in $(SELF_DIR)/stage2/*.s; do \
		cmp -s $$f $(SELF_DIR)/stage3/$$(basename $$f) || { echo "FAIL: stage 2 and stage 3 differ in $$(basename $$f)"; exit 1; }; \
	done
	@echo "=== Self-hosted: stage 2 and stage 3 are identical ($(STAGE2)) ==="

# cc_rust's own source passes its safety checks, its files checked together
self-check: $(TARGET)
	@echo "=== Checking cc_rust's own source ==="
	@$(CC_RUST) $(SRCS) -Iinclude --no-color --check
	@echo "  src/*.c -> passes every check"

# The whole test suite, run with the compiler that cc_rust built
self-test: self
	@$(MAKE) --no-print-directory test CC_RUST=$(STAGE2)

clean:
	rm -rf $(OBJ_DIR) $(TARGET)

-include $(DEPS)
