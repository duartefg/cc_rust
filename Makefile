CC       := gcc
CFLAGS   := -Wall -Wextra -std=c11 -g -O1 -fsanitize=address,undefined -Iinclude
DEPFLAGS := -MMD -MP

SRC_DIR := src
OBJ_DIR := build
TARGET  := cc_rust

SRCS    := $(wildcard $(SRC_DIR)/*.c)
OBJS    := $(patsubst $(SRC_DIR)/%.c,$(OBJ_DIR)/%.o,$(SRCS))
DEPS    := $(OBJS:.o=.d)

.PHONY: all clean run

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) $(OBJS) -o $@

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

$(OBJ_DIR):
	mkdir -p $(OBJ_DIR)

run: $(TARGET)
	./$(TARGET) --help

clean:
	rm -rf $(OBJ_DIR) $(TARGET)

-include $(DEPS)
