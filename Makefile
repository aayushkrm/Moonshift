APP      := Moonshift.app
BIN      := $(APP)/Contents/MacOS/Moonshift
UI       := $(APP)/Contents/MacOS/moonshift-ui
CLI      := $(APP)/Contents/MacOS/moonshift-cli
CC       := clang
ARCHS    ?=

# The small helpers run on older systems too.
HELPER_CFLAGS := -Os -ffunction-sections -fdata-sections -Wl,-dead_strip -mmacosx-version-min=11.0 -Wall -Wextra $(ARCHS)

# The raw menu bar app: SkyLight, CoreGraphics, QuartzCore, libobjc.
RAW_CFLAGS := -Os -ffunction-sections -fdata-sections -Wl,-dead_strip -mmacosx-version-min=26.0 -Wall -Wextra $(ARCHS)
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

$(APP): $(BIN) $(UI) $(CLI) $(APP)/Contents/Info.plist $(APP)/Contents/Resources/menu-icon.png
	codesign --force --sign - $(APP)

# Optional fallback: the previous AppKit version (about 9-12 MB resident).
# Run "make clean && make appkit" to build it, and "make clean && make" to
# switch back to the raw version.
appkit: main-appkit.m $(UI) $(CLI) $(APP)/Contents/Info.plist $(APP)/Contents/Resources/menu-icon.png
	mkdir -p $(APP)/Contents/MacOS
	$(CC) $(HELPER_CFLAGS) -fobjc-arc main-appkit.m -o $(BIN) -framework AppKit -framework Foundation
	strip $(BIN)
	codesign --force --sign - $(APP)

clean:
	rm -rf $(APP)

.PHONY: all appkit clean
