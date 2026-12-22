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
	@echo "=== GraphicSpot v0.2 Library Object Footprint (host x86_64 -O2) ==="
	@size $(BUILD_DIR)/CMakeFiles/gsp_core.dir/src/core/*.o \
	      $(BUILD_DIR)/CMakeFiles/gsp_crc16.dir/src/wire/*.o \
	      $(BUILD_DIR)/CMakeFiles/gsp_wire_tx.dir/src/wire/*.o \
	      $(BUILD_DIR)/CMakeFiles/gsp_wire_rx.dir/src/wire/*.o \
	      $(BUILD_DIR)/CMakeFiles/gsp_sw.dir/src/sw/*.o

clean:
	@rm -rf $(BUILD_DIR)
