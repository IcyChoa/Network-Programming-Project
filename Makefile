CC      ?= gcc
CFLAGS  := -std=c11 -Wall -Wextra -O2 -g -pthread -D_POSIX_C_SOURCE=200809L -I. -MMD -MP
LDLIBS  := -pthread

BUILD   := build
BIN     := bin

COMMON  := common/protocol.c common/net.c common/othello.c
SERVER  := server/main.c server/lobby.c server/room.c server/ai.c
CLIENT  := client/main.c client/handler.c client/input.c client/ui.c
TESTS   := tests/test_main.c

obj = $(patsubst %.c,$(BUILD)/%.o,$(1))

.PHONY: all test clean

all: $(BIN)/server $(BIN)/client

$(BIN)/server: $(call obj,$(SERVER) $(COMMON))
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BIN)/client: $(call obj,$(CLIENT) $(COMMON))
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BIN)/test: $(call obj,$(TESTS) $(COMMON))
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

test: $(BIN)/test
	./$(BIN)/test

clean:
	rm -rf $(BUILD) $(BIN)

-include $(patsubst %.o,%.d,$(call obj,$(COMMON) $(SERVER) $(CLIENT) $(TESTS)))
