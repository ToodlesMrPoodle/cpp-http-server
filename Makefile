BUILD_DIR  := build
DEBUG_DIR  := build-debug
PORT       ?= 8080
# Apple clang's ASan/TSan runtimes hang or crash on recent macOS, so default to UBSan.
# On Linux try: make test-debug SANITIZE=address,undefined   (or SANITIZE=thread)
SANITIZE   ?= undefined

.PHONY: all build debug run test test-debug bench clean

all: build

build:
	cmake -S . -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=Release
	cmake --build $(BUILD_DIR) -j

debug:
	rm -rf $(DEBUG_DIR)
	cmake -S . -B $(DEBUG_DIR) -DCMAKE_BUILD_TYPE=Debug -DSANITIZE=$(SANITIZE)
	cmake --build $(DEBUG_DIR) -j

run: build
	./$(BUILD_DIR)/http_server -p $(PORT) -r ./www

test: build
	./tests/smoke_test.sh ./$(BUILD_DIR)/http_server

test-debug: debug
	./tests/smoke_test.sh ./$(DEBUG_DIR)/http_server

bench: build
	./scripts/bench.sh ./$(BUILD_DIR)/http_server

clean:
	rm -rf $(BUILD_DIR) $(DEBUG_DIR)
