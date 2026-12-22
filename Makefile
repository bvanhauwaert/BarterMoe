# BarterMoe server. Linux only.
#   make deps    fetch uWebSockets (once)
#   make         build build/bartermoe
#   make run     build and start on http://localhost:3000
#   make install copy the program and web/ to /opt/bartermoe (use sudo)
#   make test    build and run all tests
#   make bot     artificial player; KIND=farm and NAME=x are optional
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
CXXFLAGS := -std=c++20 -pthread $(OPT) $(WARNINGS)
LDFLAGS := -pthread $(OPT)
LDLIBS := -lsqlite3 -lsodium -lgmpxx -lgmp

BIN := $(BUILD)/bartermoe
PREFIX = /opt/bartermoe

# uSockets sources only exist after "make deps".
USOCKETS_SRC := $(wildcard $(USOCKETS)/*.c $(USOCKETS)/eventing/*.c)
GAME_OBJ := $(BUILD)/game.o $(BUILD)/db.o $(BUILD)/auth.o $(BUILD)/backup.o
OBJ := $(BUILD)/main.o $(GAME_OBJ) $(patsubst $(USOCKETS)/%.c,$(BUILD)/usockets/%.o,$(USOCKETS_SRC))
TEST_BIN := $(BUILD)/test_accounts

.PHONY: all install run bot test deps clean

all: $(BIN)

$(BIN): $(OBJ)
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(TEST_BIN): tests/test_accounts.cpp $(GAME_OBJ)
	$(CXX) $(CXXFLAGS) -MMD -MP $(filter %.cpp %.o,$^) $(LDLIBS) -o $@

test: $(BIN) $(TEST_BIN)
	./$(TEST_BIN)
	sh tests/http_test.sh $(BIN)

$(BUILD)/%.o: server/%.cpp | $(UWS)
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

# An artificial player, against an already running server. Set empty here so
# that environment variables do not count: WSL sets NAME to the computer's name.
KIND =
NAME =

bot:
	bash tools/bot.sh "$(KIND)" "$(NAME)"

run: $(BIN)
	./$(BIN)

# The server reads web/ when it starts, so the two always go together.
install: $(BIN)
	install -d $(DESTDIR)$(PREFIX)/web
	install -m 755 $(BIN) $(DESTDIR)$(PREFIX)/
	install -m 644 web/* $(DESTDIR)$(PREFIX)/web/

clean:
	rm -rf build

-include $(OBJ:.o=.d) $(TEST_BIN).d
