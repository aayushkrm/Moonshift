APP      := Moonshift.app
BIN      := $(APP)/Contents/MacOS/Moonshift
UI       := $(APP)/Contents/MacOS/moonshift-ui
CLI      := $(APP)/Contents/MacOS/moonshift-cli
CC       := clang
ARCHS    ?=

# Signing: default is ad-hoc ("-"), which is fine for local builds but triggers
# Gatekeeper on other Macs. For distribution, pass a Developer ID identity:
#   make SIGN_ID="Developer ID Application: Your Name (TEAMID)" dist
SIGN_ID  ?= -
NOTARY_PROFILE ?=
VERSION  := $(shell /usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" Info.plist)
CODESIGN_FLAGS = --force --sign "$(SIGN_ID)" $(if $(filter -,$(SIGN_ID)),,--options runtime --timestamp)

# The small helpers run on older systems too.
HELPER_CFLAGS := -Os -ffunction-sections -fdata-sections -Wl,-dead_strip -mmacosx-version-min=11.0 -Wall -Wextra $(ARCHS)

# The raw menu bar app: SkyLight, CoreGraphics, QuartzCore, libobjc.
RAW_CFLAGS := -Os -ffunction-sections -fdata-sections -Wl,-dead_strip -mmacosx-version-min=26.0 -Wall -Wextra -fblocks $(ARCHS)
RAW_LIBS   := -framework CoreGraphics -framework CoreFoundation \
              -framework QuartzCore -F /System/Library/PrivateFrameworks -framework SkyLight -lobjc

all: $(APP)

$(UI): ui.c
	mkdir -p $(APP)/Contents/MacOS
	$(CC) $(HELPER_CFLAGS) ui.c -o $@
	strip $@

$(CLI): cli.m
	mkdir -p $(APP)/Contents/MacOS
	$(CC) $(HELPER_CFLAGS) cli.m -o $@ -lobjc
	strip $@

$(APP)/Contents/Info.plist: Info.plist
	mkdir -p $(APP)/Contents
	cp Info.plist $@

$(BIN): main.c layer.m
	mkdir -p $(APP)/Contents/MacOS
	$(CC) $(RAW_CFLAGS) main.c layer.m -o $@ $(RAW_LIBS)
	strip $@

$(APP)/Contents/Resources/menu-icon.png: menu-icon.png
	mkdir -p $(APP)/Contents/Resources
	cp menu-icon.png $@

$(APP)/Contents/Resources/AppIcon.icns: AppIcon.icns
	mkdir -p $(APP)/Contents/Resources
	cp AppIcon.icns $@

$(APP): $(BIN) $(UI) $(CLI) $(APP)/Contents/Info.plist $(APP)/Contents/Resources/menu-icon.png $(APP)/Contents/Resources/AppIcon.icns
	codesign $(CODESIGN_FLAGS) "$(UI)"
	codesign $(CODESIGN_FLAGS) "$(CLI)"
	codesign $(CODESIGN_FLAGS) "$(APP)"

# Optional fallback: the previous AppKit version (about 9-12 MB resident).
# Run "make clean && make appkit" to build it, and "make clean && make" to
# switch back to the raw version. It runs on macOS 11 or later.
appkit: main-appkit.m $(UI) $(CLI) $(APP)/Contents/Info.plist $(APP)/Contents/Resources/menu-icon.png $(APP)/Contents/Resources/AppIcon.icns
	mkdir -p $(APP)/Contents/MacOS
	$(CC) $(HELPER_CFLAGS) -fobjc-arc main-appkit.m -o $(BIN) -framework AppKit -framework Foundation
	strip $(BIN)
	/usr/libexec/PlistBuddy -c "Set :LSMinimumSystemVersion 11.0" $(APP)/Contents/Info.plist
	codesign $(CODESIGN_FLAGS) "$(UI)"
	codesign $(CODESIGN_FLAGS) "$(CLI)"
	codesign $(CODESIGN_FLAGS) "$(APP)"

# Build a drag-to-Applications disk image in dist/. The volume carries its own
# icon (AppIcon.icns as .VolumeIcon.icns with the custom-icon bit set).
dist: $(APP)
	rm -rf dist/stage dist/mnt dist/rw.dmg "dist/Moonshift-$(VERSION).dmg"
	mkdir -p dist/stage dist/mnt
	cp -R $(APP) dist/stage/
	ln -s /Applications dist/stage/Applications
	hdiutil create -volname "Moonshift" -srcfolder dist/stage -ov -format UDRW -fs HFS+ "dist/rw.dmg"
	hdiutil attach -nobrowse -noverify -readwrite -mountpoint "$(CURDIR)/dist/mnt" "dist/rw.dmg"
	cp AppIcon.icns dist/mnt/.VolumeIcon.icns
	SetFile -a C dist/mnt
	hdiutil detach dist/mnt
	hdiutil convert "dist/rw.dmg" -format UDZO -o "dist/Moonshift-$(VERSION).dmg"
	rm -rf dist/stage dist/mnt dist/rw.dmg
	@if [ "$(SIGN_ID)" != "-" ]; then codesign --force --timestamp --sign "$(SIGN_ID)" "dist/Moonshift-$(VERSION).dmg"; fi

# Sign, notarize, and staple the DMG. Requires a Developer ID SIGN_ID and a
# notarytool keychain profile (see README: Signing and notarization).
notarize: dist
	@test -n "$(NOTARY_PROFILE)" || { echo "Set NOTARY_PROFILE=<notarytool keychain profile>"; exit 1; }
	@test "$(SIGN_ID)" != "-" || { echo "Set SIGN_ID=<Developer ID Application identity>"; exit 1; }
	xcrun notarytool submit "dist/Moonshift-$(VERSION).dmg" --keychain-profile "$(NOTARY_PROFILE)" --wait
	xcrun stapler staple "dist/Moonshift-$(VERSION).dmg"
	xcrun stapler validate "dist/Moonshift-$(VERSION).dmg"
	spctl --assess --type open --context context:primary-signature -v "dist/Moonshift-$(VERSION).dmg"

clean:
	rm -rf $(APP)

.PHONY: all appkit clean dist notarize
