# BarterMoe server. Linux only.
#   make deps    fetch uWebSockets (once)
#   make         build build/bartermoe
#   make run     build and start on http://localhost:3000
#   make DEBUG=1 build with sanitizers, in build/debug

UWS_VERSION := v20.81.0
UWS := deps/uWebSockets
USOCKETS := $(UWS)/uSockets/src

CPPFLAGS := -isystem $(UWS)/src -isystem $(USOCKETS) -DLIBUS_NO_SSL -DUWS_NO_ZLIB -MMD -MP
WARNINGS := -Wall -Wextra

ifdef DEBUG
BUILD := build/debug
OPT := -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
else
BUILD := build
OPT := -O2
endif

CFLAGS := -std=c11 -D_GNU_SOURCE $(OPT)
CXXFLAGS := -std=c++20 $(OPT) $(WARNINGS)
LDFLAGS := $(OPT)

BIN := $(BUILD)/bartermoe

# uSockets sources only exist after "make deps".
USOCKETS_SRC := $(wildcard $(USOCKETS)/*.c $(USOCKETS)/eventing/*.c)
OBJ := $(BUILD)/main.o $(patsubst $(USOCKETS)/%.c,$(BUILD)/usockets/%.o,$(USOCKETS_SRC))

.PHONY: all run deps clean

all: $(BIN)

$(BIN): $(OBJ)
	$(CXX) $(LDFLAGS) $^ -o $@

$(BUILD)/main.o: server/main.cpp | $(UWS)
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/usockets/%.o: $(USOCKETS)/%.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(UWS):
	@echo "uWebSockets is missing: run 'make deps' first" && false

deps:
	git clone --depth 1 --branch $(UWS_VERSION) https://github.com/uNetworking/uWebSockets.git $(UWS)
	git -C $(UWS) submodule update --init --depth 1 uSockets

run: $(BIN)
	./$(BIN)

clean:
	rm -rf build

-include $(OBJ:.o=.d)
