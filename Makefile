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
	@grep -q "error: use of moved pointer \`p\`" $(OBJ_DIR)/move_err.txt
	@grep -q "note: value moved here" $(OBJ_DIR)/move_err.txt
	@echo "  use_after_move -> caught at compile time with move-site note!"
	@if ./$(TARGET) $(TEST_DIR)/bitwise_type_error.c --no-color -o $(OBJ_DIR)/bitwise_type_error 2> $(OBJ_DIR)/bitwise_err.txt; then \
		echo "FAIL: bitwise_type_error.c should have been rejected!"; exit 1; \
	fi
	@grep -q "error: cannot apply \`&\` to \`double\` and \`int\`" $(OBJ_DIR)/bitwise_err.txt
	@grep -q "error: cannot apply \`%=\` to \`double\` and \`int\`" $(OBJ_DIR)/bitwise_err.txt
	@echo "  bitwise_type_error -> non-integer operands rejected"
	@echo "=== All tests passed! ==="

clean:
	rm -rf $(OBJ_DIR) $(TARGET)

-include $(DEPS)
