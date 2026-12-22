BUILD_DIR := build

.PHONY: all build test demo size clean

all: build

build:
	@cmake -S . -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=Release
	@cmake --build $(BUILD_DIR) -j$$(nproc)

test: build
	@ctest --test-dir $(BUILD_DIR) --output-on-failure

demo: build
	@mkdir -p $(BUILD_DIR)/out
	@./$(BUILD_DIR)/demo_multi_target $(BUILD_DIR)/out

size: build
	@echo "=== GraphicSpot Core Object Footprint (x86_64 -O2; RV32C/Thumb2 is ~25-35% smaller) ==="
	@size $(BUILD_DIR)/CMakeFiles/gsp.dir/src/*.o $(BUILD_DIR)/CMakeFiles/gsp.dir/src/targets/*.o

clean:
	@rm -rf $(BUILD_DIR)
