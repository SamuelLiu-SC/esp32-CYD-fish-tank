# ==============================================================================
# ESP32 CYD ARDUINO-CLI MAKEFILE
# ==============================================================================

# --- Project Configuration ---
SKETCH_DIR     := .
BOARD_PROFILE  := esp32:esp32:jczn_2432s028r
PORT           := /dev/ttyUSB1
BAUD_RATE      := 115200
PARTITION      := huge_app
IP_ADDRESS     := 192.168.1.139
PORT_OTA       := 3232
BIN_FILE       := build/fishTank_ai_rtos_fontsize_weather_AclockTouch_OTA_telnet.ino.bin

# --- Formatting Flags ---
FQBN_FLAGS     := --fqbn $(BOARD_PROFILE) --board-options "PartitionScheme=$(PARTITION)"
UPLOAD_FLAGS   := -p $(PORT) --config upload.speed=$(BAUD_RATE)
#ESPOTSA_FLAGS    := ~/.arduino15/packages/esp32/hardware/esp32/3.2.0/tools/espota.py
ESPOTSA_FLAGS    := ~/.arduino15/packages/esp32/hardware/esp32/3.3.12/tools/espota.py

# --- Default Goal ---
.DEFAULT_GOAL  := help

.PHONY: all compile upload clean monitor help

all: compile ota ## Compile and upload the sketch to the target board

compile: ## Compile the sketch using the Huge APP partition configuration
	@echo "🛠️  Compiling sketch with $(PARTITION) scheme..."
	arduino-cli compile $(FQBN_FLAGS) $(SKETCH_DIR) --log --output-dir build --build-property "build.f_cpu=240000000L" \
--build-property "build.flash_mode=qio" \
--build-property "build.flash_size=16MB" \
--build-property "build.psram_type=opi" \
--build-property "build.partition=huge_app" \
--build-property "build.defines=-DBOARD_HAS_PSRAM"

upload: ## Upload the compiled binary over serial interface
	@echo "🚀 Flashing target on $(PORT) at $(BAUD_RATE) baud..."
	arduino-cli upload $(FQBN_FLAGS) $(UPLOAD_FLAGS) $(SKETCH_DIR)

ota: ## Upload the compiled binary over ota 
	@echo "🚀 Flashing target on ota..."
	python $(ESPOTSA_FLAGS) -i $(IP_ADDRESS) -p $(PORT_OTA) -f $(BIN_FILE)


clean: ## Clean compilation cache and build artifacts
	@echo "🧹 Cleaning project build artifacts..."
	arduino-cli cache clean
	rm -rf build/

monitor: ## Open a serial monitor session to view board outputs
	@echo "📺 Opening serial monitor..."
	arduino-cli monitor -p $(PORT) --config baudrate=$(BAUD_RATE)

help: ## Show this help message
	@echo "📋 Available commands:"
	@grep -E '^[a-zA-Z_-]+:.*?## .*$$' $(MAKEFILE_LIST) | sort | awk 'BEGIN {FS = ":.*?## "}; {printf "  \033[36m%-12s\033[0m %s\n", $$1, $$2}'
