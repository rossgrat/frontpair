DRIVER    := frontpair.driver
BINARY    := frontpair
HAL_DIR   := /Library/Audio/Plug-Ins/HAL
BUILD     := build
BUNDLE    := $(BUILD)/$(DRIVER)

IDENTITY := \
	-DkDriver_Name='"frontpair"' \
	-DkPlugIn_BundleID='"dev.grattafiori.frontpair"' \
	-DkPlugIn_Icon='""' \
	-DkHas_Driver_Name_Format=false \
	-DkDevice_Name='"frontpair"' \
	-DkManufacturer_Name='"grattafiori.dev"'

CFLAGS := -O2 -Wall -Wextra -Wno-unused-parameter -fmodules $(IDENTITY)
LDLIBS := -framework CoreAudio -framework CoreFoundation -framework Accelerate

.PHONY: all install uninstall clean check

all: $(BUNDLE)

SOURCES := driver/frontpair.c driver/probe.c

$(BUNDLE): $(SOURCES) driver/probe.h driver/Info.plist
	@mkdir -p $(BUNDLE)/Contents/MacOS
	clang $(CFLAGS) -bundle -o $(BUNDLE)/Contents/MacOS/$(BINARY) $(SOURCES) $(LDLIBS)
	cp driver/Info.plist $(BUNDLE)/Contents/Info.plist
	codesign --force --sign - $(BUNDLE)

install: $(BUNDLE)
	sudo rm -rf $(HAL_DIR)/$(DRIVER)
	sudo cp -R $(BUNDLE) $(HAL_DIR)/$(DRIVER)
	sudo chown -R root:wheel $(HAL_DIR)/$(DRIVER)
	sudo killall coreaudiod

uninstall:
	sudo rm -rf $(HAL_DIR)/$(DRIVER)
	sudo killall coreaudiod

check:
	@system_profiler SPAudioDataType | grep -A4 -i frontpair || echo "frontpair: not present"

logs:
	@log show --last 3m --predicate 'eventMessage CONTAINS "frontpair_probe"' --style compact || true

clean:
	rm -rf $(BUILD)
