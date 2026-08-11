HAL_DIR   := /Library/Audio/Plug-Ins/HAL
APP_DIR   := /Applications
AGENT     := $(HOME)/Library/LaunchAgents/dev.grattafiori.frontpaird.plist
BUILD     := build

DRIVER    := $(BUILD)/frontpair.driver
APP       := $(BUILD)/frontpaird.app

CFLAGS := -O2 -Wall -Wextra -Wno-unused-parameter -fmodules
LDLIBS := -framework CoreAudio -framework CoreFoundation

.PHONY: all driver helper tests install install-helper uninstall check clean

all: driver helper

# ---- driver (HAL loopback plug-in) ----
driver: $(DRIVER)

$(DRIVER): driver/frontpair.c driver/Info.plist
	@mkdir -p $(DRIVER)/Contents/MacOS
	clang $(CFLAGS) -bundle -o $(DRIVER)/Contents/MacOS/frontpair driver/frontpair.c $(LDLIBS)
	cp driver/Info.plist $(DRIVER)/Contents/Info.plist
	codesign --force --sign - $(DRIVER)

install: $(DRIVER)
	sudo rm -rf $(HAL_DIR)/frontpair.driver
	sudo cp -R $(DRIVER) $(HAL_DIR)/frontpair.driver
	sudo chown -R root:wheel $(HAL_DIR)/frontpair.driver
	sudo killall coreaudiod

# ---- helper (capture -> frontpair bridge, holds the mic grant) ----
helper: $(APP)

$(APP): helper/frontpaird.c helper/Info.plist
	@mkdir -p $(APP)/Contents/MacOS
	clang $(CFLAGS) -o $(APP)/Contents/MacOS/frontpaird helper/frontpaird.c $(LDLIBS)
	cp helper/Info.plist $(APP)/Contents/Info.plist
	codesign --force --sign - $(APP)

# Installs the app and a LaunchAgent so it starts at login. Launch once from Finder first
# (open $(APP_DIR)/frontpaird.app) to trigger the one-time microphone prompt.
install-helper: $(APP)
	rm -rf $(APP_DIR)/frontpaird.app
	cp -R $(APP) $(APP_DIR)/frontpaird.app
	cp helper/dev.grattafiori.frontpaird.plist $(AGENT)
	launchctl unload $(AGENT) 2>/dev/null || true
	launchctl load $(AGENT)

# ---- verification tools ----
tests: $(BUILD)/loopcheck $(BUILD)/readcheck

$(BUILD)/loopcheck: tests/loopcheck.c
	@mkdir -p $(BUILD)
	clang $(CFLAGS) -o $@ $< $(LDLIBS)

$(BUILD)/readcheck: tests/readcheck.c
	@mkdir -p $(BUILD)
	clang $(CFLAGS) -o $@ $< $(LDLIBS)

check:
	@system_profiler SPAudioDataType | grep -A4 -i frontpair || echo "frontpair: not present"

uninstall:
	sudo rm -rf $(HAL_DIR)/frontpair.driver
	launchctl unload $(AGENT) 2>/dev/null || true
	rm -f $(AGENT)
	rm -rf $(APP_DIR)/frontpaird.app
	sudo killall coreaudiod

clean:
	rm -rf $(BUILD)
