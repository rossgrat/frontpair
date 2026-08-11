VERSION   := 0.1.2

HAL_DIR   := /Library/Audio/Plug-Ins/HAL
APP_DIR   := /Applications
AGENT_DIR := /Library/LaunchAgents
AGENT     := dev.grattafiori.frontpaird.plist
BUILD     := build

DRIVER    := $(BUILD)/frontpair.driver
APP       := $(BUILD)/frontpaird.app
PKG       := $(BUILD)/frontpair-$(VERSION).pkg

# Depend on the executables, never the .driver/.app directories: a directory's mtime does not
# change when a file inside it is rewritten, so bundle-directory prerequisites go stale silently.
DRIVER_BIN := $(DRIVER)/Contents/MacOS/frontpair
APP_BIN    := $(APP)/Contents/MacOS/frontpaird

CFLAGS := -O2 -Wall -Wextra -Wno-unused-parameter -fmodules
LDLIBS := -framework CoreAudio -framework CoreFoundation

.PHONY: all driver helper tests pkg install install-pkg uninstall check clean

all: driver helper

# ---- driver (HAL loopback plug-in) ----
driver: $(DRIVER_BIN)

$(DRIVER_BIN): driver/frontpair.c driver/Info.plist
	@mkdir -p $(DRIVER)/Contents/MacOS
	clang $(CFLAGS) -bundle -o $(DRIVER)/Contents/MacOS/frontpair driver/frontpair.c $(LDLIBS)
	cp driver/Info.plist $(DRIVER)/Contents/Info.plist
	@plutil -replace CFBundleShortVersionString -string $(VERSION) $(DRIVER)/Contents/Info.plist
	@plutil -replace CFBundleVersion -string $(VERSION) $(DRIVER)/Contents/Info.plist
	codesign --force --sign - $(DRIVER)

# Driver only, for iterating. A full install is `make install-pkg`.
install: $(DRIVER_BIN)
	sudo rm -rf $(HAL_DIR)/frontpair.driver
	sudo cp -R $(DRIVER) $(HAL_DIR)/frontpair.driver
	sudo chown -R root:wheel $(HAL_DIR)/frontpair.driver
	sudo killall coreaudiod

# ---- helper (capture -> frontpair bridge, holds the mic grant) ----
helper: $(APP_BIN)

$(APP_BIN): helper/frontpaird.c helper/Info.plist
	@mkdir -p $(APP)/Contents/MacOS
	clang $(CFLAGS) -o $(APP)/Contents/MacOS/frontpaird helper/frontpaird.c $(LDLIBS)
	cp helper/Info.plist $(APP)/Contents/Info.plist
	@plutil -replace CFBundleShortVersionString -string $(VERSION) $(APP)/Contents/Info.plist
	@plutil -replace CFBundleVersion -string $(VERSION) $(APP)/Contents/Info.plist
	codesign --force --sign - $(APP)

# ---- installer package (driver + helper + login agent) ----
pkg: $(PKG)

$(PKG): $(DRIVER_BIN) $(APP_BIN) packaging/postinstall packaging/$(AGENT)
	rm -rf $(BUILD)/pkgroot $(BUILD)/pkgscripts
	mkdir -p $(BUILD)/pkgroot$(HAL_DIR) $(BUILD)/pkgroot$(APP_DIR) $(BUILD)/pkgroot$(AGENT_DIR) $(BUILD)/pkgscripts
	cp -R $(DRIVER) $(BUILD)/pkgroot$(HAL_DIR)/frontpair.driver
	cp -R $(APP) $(BUILD)/pkgroot$(APP_DIR)/frontpaird.app
	cp packaging/$(AGENT) $(BUILD)/pkgroot$(AGENT_DIR)/$(AGENT)
	cp packaging/postinstall $(BUILD)/pkgscripts/postinstall
	chmod +x $(BUILD)/pkgscripts/postinstall
	# Bundles default to relocatable, which makes the installer redirect them onto any existing
	# copy Spotlight knows about instead of the intended path. Pin them.
	pkgbuild --analyze --root $(BUILD)/pkgroot $(BUILD)/components.plist
	@i=0; while /usr/libexec/PlistBuddy -c "Print :$$i:RootRelativeBundlePath" $(BUILD)/components.plist >/dev/null 2>&1; do \
		plutil -replace $$i.BundleIsRelocatable -bool NO $(BUILD)/components.plist; i=$$((i+1)); done; \
		echo "pinned $$i bundle component(s)"
	pkgbuild --root $(BUILD)/pkgroot --scripts $(BUILD)/pkgscripts \
		--component-plist $(BUILD)/components.plist \
		--identifier dev.grattafiori.frontpair --version $(VERSION) \
		--install-location / $(PKG)

install-pkg: $(PKG)
	sudo installer -pkg $(PKG) -target /

# ---- verification tools ----
tests: $(BUILD)/loopcheck $(BUILD)/readcheck $(BUILD)/indexcheck
	@$(BUILD)/indexcheck

$(BUILD)/indexcheck: tests/indexcheck.c helper/frontpaird.c
	@mkdir -p $(BUILD)
	clang $(CFLAGS) -o $@ $< $(LDLIBS)

$(BUILD)/loopcheck: tests/loopcheck.c
	@mkdir -p $(BUILD)
	clang $(CFLAGS) -o $@ $< $(LDLIBS)

$(BUILD)/readcheck: tests/readcheck.c
	@mkdir -p $(BUILD)
	clang $(CFLAGS) -o $@ $< $(LDLIBS)

check:
	@system_profiler SPAudioDataType | grep -A4 -i frontpair || echo "frontpair: not present"

uninstall:
	-launchctl bootout gui/$$(id -u)/dev.grattafiori.frontpaird 2>/dev/null
	sudo rm -f $(AGENT_DIR)/$(AGENT)
	sudo rm -rf $(APP_DIR)/frontpaird.app
	sudo rm -rf $(HAL_DIR)/frontpair.driver
	sudo pkgutil --forget dev.grattafiori.frontpair 2>/dev/null || true
	sudo killall coreaudiod

clean:
	rm -rf $(BUILD)
