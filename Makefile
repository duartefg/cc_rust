CC       := gcc
CFLAGS   := -Wall -Wextra -std=c11 -g -O1 -fsanitize=address,undefined -Iinclude
DEPFLAGS := -MMD -MP

SRC_DIR  := src
OBJ_DIR  := build
TEST_DIR := tests
TARGET   := cc_rust

SRCS     := $(wildcard $(SRC_DIR)/*.c)
OBJS     := $(patsubst $(SRC_DIR)/%.c,$(OBJ_DIR)/%.o,$(SRCS))
DEPS     := $(OBJS:.o=.d)

.PHONY: all clean run test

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
	./$(TARGET) $(TEST_DIR)/test_prog.c -o $(OBJ_DIR)/test_prog
	@out=$$(./$(OBJ_DIR)/test_prog); \
	echo "  test_prog      -> $$out"; \
	[ "$$out" = "fib(10) = 55" ]
	./$(TARGET) $(TEST_DIR)/auto_drop_test.c -o $(OBJ_DIR)/auto_drop_test
	@out=$$(./$(OBJ_DIR)/auto_drop_test); \
	echo "  auto_drop_test -> $$out"; \
	[ "$$out" = "Result with auto-drop = 17" ]
	./$(TARGET) $(TEST_DIR)/features_test.c -o $(OBJ_DIR)/features_test
	@out=$$(./$(OBJ_DIR)/features_test); \
	echo "  features_test  -> $$out"; \
	[ "$$out" = "Array length = 6, Total = 235" ]
	./$(TARGET) $(TEST_DIR)/control_str_test.c -o $(OBJ_DIR)/control_str_test
	@out=$$(./$(OBJ_DIR)/control_str_test); \
	echo "  control_str_test -> $$out"; \
	[ "$$out" = "Vowels = 1, Digits = 4" ]
	./$(TARGET) $(TEST_DIR)/codegen_regress_test.c -o $(OBJ_DIR)/codegen_regress_test
	@out=$$(./$(OBJ_DIR)/codegen_regress_test); \
	echo "  codegen_regress_test -> $$out"; \
	[ "$$out" = "sc=3/2 copied=154 many=8721" ]
	./$(TARGET) $(TEST_DIR)/align_test.c -S -o $(OBJ_DIR)/align_test.s
	$(CC) -O0 $(OBJ_DIR)/align_test.s $(TEST_DIR)/align_check.c -o $(OBJ_DIR)/align_test
	@./$(OBJ_DIR)/align_test || { echo "FAIL: call-site %rsp not 16-byte aligned"; exit 1; }
	@echo "  align_test -> all call sites 16-byte aligned"
	./$(TARGET) $(TEST_DIR)/bitwise_test.c -o $(OBJ_DIR)/bitwise_test
	@out=$$(./$(OBJ_DIR)/bitwise_test); \
	echo "  bitwise_test -> $$out"; \
	[ "$$out" = "ops=1181 prec=16 r=2081312 s=13 m=240" ]
	@echo "=== Running Negative Compile-Time Safety Tests ==="
	@if ./$(TARGET) $(TEST_DIR)/use_after_move.c --no-color -o $(OBJ_DIR)/use_after_move 2> $(OBJ_DIR)/move_err.txt; then \
		echo "FAIL: use_after_move.c should have been rejected!"; exit 1; \
	fi
	@grep -q "error\[E0382\]: use of moved pointer \`p\`" $(OBJ_DIR)/move_err.txt
	@grep -q "note: value moved here" $(OBJ_DIR)/move_err.txt
	@echo "  use_after_move -> caught at compile time with move-site note!"
	@if ./$(TARGET) $(TEST_DIR)/bitwise_type_error.c --no-color -o $(OBJ_DIR)/bitwise_type_error 2> $(OBJ_DIR)/bitwise_err.txt; then \
		echo "FAIL: bitwise_type_error.c should have been rejected!"; exit 1; \
	fi
	@grep -q "error\[E0369\]: cannot apply \`&\` to \`double\` and \`int\`" $(OBJ_DIR)/bitwise_err.txt
	@grep -q "error\[E0368\]: cannot apply \`%=\` to \`double\` and \`int\`" $(OBJ_DIR)/bitwise_err.txt
	@echo "  bitwise_type_error -> non-integer operands rejected"
	@if ./$(TARGET) $(TEST_DIR)/missing_return.c --no-color -o $(OBJ_DIR)/missing_return 2> $(OBJ_DIR)/ret_err.txt; then \
		echo "FAIL: missing_return.c should have been rejected!"; exit 1; \
	fi
	@grep -q "error\[E0308\]: mismatched types" $(OBJ_DIR)/ret_err.txt
	@grep -q "control can reach the end of \`sign\`" $(OBJ_DIR)/ret_err.txt
	@! grep -q "first_even" $(OBJ_DIR)/ret_err.txt
	@echo "  missing_return -> E0308 on a path without \`return\`"
	@if ./$(TARGET) $(TEST_DIR)/const_panic.c --no-color -o $(OBJ_DIR)/const_panic 2> $(OBJ_DIR)/const_err.txt; then \
		echo "FAIL: const_panic.c should have been rejected!"; exit 1; \
	fi
	@grep -q "error: literal out of range for \`int\`" $(OBJ_DIR)/const_err.txt
	@grep -q "attempt to compute \`2147483647 + 1\`, which would overflow" $(OBJ_DIR)/const_err.txt
	@grep -q "attempt to divide by zero" $(OBJ_DIR)/const_err.txt
	@grep -q "index out of bounds: the length is 3 but the index is 5" $(OBJ_DIR)/const_err.txt
	@grep -q "attempt to shift left by \`40\`" $(OBJ_DIR)/const_err.txt
	@grep -q "aborting due to 5 previous errors" $(OBJ_DIR)/const_err.txt
	@echo "  const_panic -> deny-by-default overflow/panic lints"
	@echo "=== Running Lint Tests ==="
	./$(TARGET) $(TEST_DIR)/lint_warnings.c --no-color -o $(OBJ_DIR)/lint_warnings 2> $(OBJ_DIR)/lint_err.txt
	@grep -q "warning: unused variable: \`unused\`" $(OBJ_DIR)/lint_err.txt
	@grep -q "warning: variable \`scratch\` is assigned to, but never used" $(OBJ_DIR)/lint_err.txt
	@grep -q "warning: value assigned to \`r\` is never read" $(OBJ_DIR)/lint_err.txt
	@grep -q "warning: unreachable statement" $(OBJ_DIR)/lint_err.txt
	@grep -q "warning: function \`helper\` is never used" $(OBJ_DIR)/lint_err.txt
	@grep -q "warning: 5 warnings emitted" $(OBJ_DIR)/lint_err.txt
	@! grep -q "_ignored" $(OBJ_DIR)/lint_err.txt
	@[ "$$(./$(OBJ_DIR)/lint_warnings)" = "clamped=10" ]
	@echo "  lint_warnings -> 5 rustc-style warnings, binary still built"
	@if ./$(TARGET) $(TEST_DIR)/lint_warnings.c --no-color -D warnings -o $(OBJ_DIR)/lint_warnings 2> /dev/null; then \
		echo "FAIL: -D warnings should turn warnings into errors!"; exit 1; \
	fi
	@[ -z "$$(./$(TARGET) $(TEST_DIR)/lint_warnings.c --no-color -A warnings -o $(OBJ_DIR)/lint_warnings 2>&1)" ]
	@echo "  lint_levels -> \`-D warnings\` fails the build, \`-A warnings\` silences"
	@./$(TARGET) --explain E0382 | grep -q "use of moved pointer"
	@echo "  explain -> \`--explain E0382\` prints the long-form explanation"
	@echo "=== Running Runtime Panic Tests ==="
	@$(TEST_DIR)/check_panic.sh ./$(TARGET) $(OBJ_DIR) panic_overflow "attempt to add with overflow"
	@$(TEST_DIR)/check_panic.sh ./$(TARGET) $(OBJ_DIR) panic_bounds "index out of bounds: the len is 4 but the index is 4"
	@$(TEST_DIR)/check_panic.sh ./$(TARGET) $(OBJ_DIR) panic_div "attempt to divide by zero"
	./$(TARGET) $(TEST_DIR)/panic_overflow.c -C overflow-checks=off -o $(OBJ_DIR)/panic_overflow_off
	@[ "$$(./$(OBJ_DIR)/panic_overflow_off | tail -1)" = "boom=-2147483648" ]
	@echo "  overflow-checks=off -> wrapping arithmetic, no panic"
	@echo "=== All tests passed! ==="

clean:
	rm -rf $(OBJ_DIR) $(TARGET)

-include $(DEPS)
