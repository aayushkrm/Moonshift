# Moonshift

**Night Shift strength in your menu bar. About 3 MB of RAM. 0.0% idle CPU. No AppKit, no Swift, no Carbon, no dependencies.**

![macOS 26+](https://img.shields.io/badge/macOS-26%2B-111111?logo=apple&logoColor=white)
![Idle footprint](https://img.shields.io/badge/idle%20footprint-3%20MB-2ea44f)
![Idle CPU](https://img.shields.io/badge/idle%20CPU-0.0%25-2ea44f)
![Runtime](https://img.shields.io/badge/AppKit%20%2F%20Swift%20%2F%20Carbon-none-4c6ef5)
![License](https://img.shields.io/badge/license-MIT-blue)

![Moonshift preview](docs/preview.png)

Moonshift adds the Night Shift slider macOS forgot to put in the menu bar. Click the moon icon, drag the slider, done. The round X quits.

It is an ultra-minimal native macOS menu bar app: a single C process that talks to CoreGraphics and SkyLight directly. There is no AppKit window, no SwiftUI view graph, no Electron, no timer, no polling, and no preferences file. It idles at **about 3 MB** of RAM and **0.0% CPU**, roughly a quarter of the memory of a conventional AppKit menu bar app.

## By the numbers

Measured on this Mac: macOS 27.3.1, Apple silicon, 1440×932 display. Footprint is Apple's `footprint` physical footprint.

| State | Footprint | Notes |
| --- | --- | --- |
| Idle | **2.98–3.0 MB** (2,976–3,008 KB) | 0.0% CPU, 0.02 s CPU time, 2 threads, no idle wakeups |
| Panel open | **3.70–3.74 MB** | capsule surface only while open |
| Panel after drags | **3.70 MB** | no growth from repeated commits |
| Panel closed | **3.04–3.20 MB** | returns near idle |

RSS is about 9–10 MB; the rest is shared clean pages that are not charged as footprint. A drag cycle adds only milliseconds of CPU: the parent process used about 0.08 s over repeated drags with event logging on. The helper child that commits Night Shift exits at once.

For comparison, on the same machine:

| Approach | Footprint |
| --- | --- |
| Bare AppKit process | 4.9 MB |
| AppKit + one `NSStatusItem` | 8.0 MB |
| Earlier AppKit build | 8.8–12 MB |
| AppKit `NSPopover` during open | 60–70 MB spikes |
| System-hosted `ControlWidget` extension | 8.5 MB resident |
| Raw app with Carbon event loop | 4.4–4.8 MB idle, 5.3–5.8 MB open |
| **Moonshift** | **~3.0 MB idle, ~3.7 MB open** |

Activity Monitor rounds and refreshes slowly. With the panel open, footprint normally reads 3.7–3.9 MB and can briefly read higher (up to ~4.8 MB) while Core Animation holds transient panel buffers; closing the panel returns it to ~3.2 MB. In a 4.8 MB open reading, live heap was 577 KB with zero leaks.

## Install

### Download

[**Download Moonshift-1.0.0.dmg**](https://github.com/aayushkrm/Moonshift/releases/download/v1.0.0/Moonshift-1.0.0.dmg) (2.0 MB). Open the DMG and drag **Moonshift** to Applications. The download includes the app icon and a DMG volume icon; the running app never loads them, so they add disk size only, not RAM.

The app is ad-hoc signed and not notarized. On first launch, right-click `Moonshift.app` and choose **Open** (or allow it in System Settings → Privacy & Security → **Open Anyway**).

### Build from source

Requirements: macOS 26 or later, and the Apple Command Line Tools (`clang` and `make`). No Xcode project or full Xcode install is needed.

```sh
git clone https://github.com/aayushkrm/Moonshift.git
cd Moonshift
make
open Moonshift.app
```

Move `Moonshift.app` to `/Applications` (and add it to Login Items if you want it at login). It has no Dock icon (`LSUIElement`).

### Compatibility

| Mac / macOS | Status |
| --- | --- |
| Apple silicon, macOS 27 | Tested (macOS 27.3.1, 1440×932). The prebuilt DMG is **arm64 only**. |
| Apple silicon, macOS 26 | Expected to work; the private SkyLight calls are verified on macOS 27 and were stable on macOS 26. Not tested on another Mac. |
| Apple silicon, macOS 11–25 | Use the AppKit fallback: `make clean && make appkit` (about 9–12 MB). |
| Intel, macOS 26 | The raw source cross-compiles cleanly for `x86_64` and universal (`make ARCHS="-arch arm64 -arch x86_64"`), but the prebuilt DMG is arm64-only and Intel runtime is not tested. Build on the Intel Mac with that command. |
| Intel, macOS 11–25 | AppKit fallback only: `make clean && make appkit ARCHS="-arch x86_64"`. |

The raw build needs macOS 26 or later for the SkyLight window, layer, and event-port APIs. The fallback AppKit build from `main-appkit.m` sets `LSMinimumSystemVersion` to 11.0 and about 9–12 MB resident; `make clean && make` switches back to the raw build. Official binaries are only tested on the Apple silicon Mac in this repo's measurements.

## Signing and notarization

The v1.0.0 DMG is **ad-hoc signed** because this build machine has no Developer ID certificate (`security find-identity -v -p codesigning` returns 0 identities). Ad-hoc builds run locally, but Gatekeeper warns when they are downloaded. A warning-free download needs an Apple Developer Program membership, a **Developer ID Application** certificate, and notarization. `make` has targets for this:

1. Install a Developer ID Application certificate in your login keychain and check it:

```sh
security find-identity -v -p codesigning
```

2. Build, sign (hardened runtime + secure timestamp), and package:

```sh
make clean
make SIGN_ID="Developer ID Application: Your Name (TEAMID)" dist
```

3. Store notarization credentials once. Use an app-specific password from [appleid.apple.com](https://appleid.apple.com):

```sh
xcrun notarytool store-credentials "MoonshiftNotary" \
  --apple-id "you@example.com" --team-id TEAMID --password "app-specific-password"
```

4. Notarize, staple the ticket, and verify:

```sh
make notarize SIGN_ID="Developer ID Application: Your Name (TEAMID)" NOTARY_PROFILE="MoonshiftNotary"
```

`make notarize` submits `dist/Moonshift-1.0.0.dmg` with `notarytool --wait`, staples the ticket, and runs `stapler validate` and `spctl`. Upload the result with:

```sh
gh release upload v1.0.0 dist/Moonshift-1.0.0.dmg --clobber
```

Without a Developer ID certificate you cannot remove the Gatekeeper warning for other users. The workarounds are: build from source (`make`; local builds are not quarantined), or right-click the downloaded app and choose **Open**, or clear the quarantine flag:

```sh
xattr -dr com.apple.quarantine /Applications/Moonshift.app
```

## Use

- Click the moon icon in the menu bar. A compact dark capsule opens under it with a slider and a round X button.
- Drag the slider. Night Shift changes once, on mouse-up, not during the drag. Slider 0 turns Night Shift off.
- Click the round X to quit. Click the moon icon again, or click anywhere outside the panel, to close it.
- The moon icon is fixed at `screen width - 500` (940 on a 1440-wide screen), immediately left of the status cluster at normal spacing. To pin it elsewhere, change the offset in `ChooseIconX` in `main.c` and rebuild. It does not move, and Moonshift writes no preferences.

Optional: grant Moonshift Accessibility permission (System Settings → Privacy & Security → Accessibility). Then Esc closes the panel, Return commits, and arrow keys step the value by 1. Clicking outside to close works without any permission through the SkyLight background event mask; without Accessibility, Moonshift creates no event tap at all.

## Under the hood

- **Windows without AppKit.** SkyLight creates both windows directly. The moon icon is a fixed 24×24 window at status level (25) with a 2× `CALayer` surface for alpha. The capsule is a 232×50 window at floating level (3) with a 2× layer surface for smooth rounded corners, its top hump, and the dark translucent fill. The panel window and its surface exist only while the panel is open. Window shadows are disabled and there is no background blur, so no halo appears outside the shape.
- **Icons are disk-only.** `AppIcon.icns` (crescent moon, slider, and capsule, rendered by the same design as the menu bar icon) gives `Moonshift.app` and the DMG volume an icon in Finder. `LSUIElement` apps never draw an app icon, and Moonshift never reads the file, so footprint stays at ~3.0 MB (DMG grows from 40 KB to 2.0 MB).
- **Direct drawing, no image copies.** CoreGraphics draws the capsule, hump, border, round X button, track, and knob as vectors. The 17 pt crescent moon matches the neighboring 13–17 pt status icons and is rasterized directly into the icon's RGBA buffer with a 4×4 supersample, so it creates no CoreGraphics path or clip cache. It is a solid template-style shape, white in Dark mode and black in Light mode, with no rim. `SLSGetAppearanceThemeLegacy()` picks the color at launch, and an `AppleInterfaceThemeChangedNotification` observer redraws it on live appearance changes without polling. The layer image shares the bitmap buffer through `CGImageCreate`; there is no second CGImage copy. No image masks, ImageIO, CoreText, or font caches are loaded. The panel has no labels.
- **Event port instead of Carbon.** Moonshift reads the SkyLight connection event port (`SLSGetEventPort`) through a `CFMachPort` source on `CFRunLoopRun` and drains it with `SLEventCreateNextEvent`. Two masks request left mouse down, up, and drag. There is no Carbon event dispatcher, no timer, and no polling. Because the app never becomes active, WindowServer sends clicks as background events; a click outside the panel closes it, with no permission and no event tap.
- **Tiny helper for Night Shift.** CoreBrightness never loads into the menu bar process. Opening the panel runs `moonshift-cli --get-percent` (under 10 ms). A slider commit spawns `moonshift-cli --set N` (20–30 ms child) with `posix_spawn`, so the parent page tables are not copied. `SIGCHLD` is ignored and the child is reaped immediately. `moonshift-cli` sits next to the app binary and is built by `make`.
- **Nothing wakes up when idle.** No timers, no run-loop timers, no polling thread, no preferences, no LaunchServices chatter. The second thread is a sleeping libdispatch worker; the main thread waits on the event port. `malloc_zone_pressure_relief` runs after each panel close.
- **Spaces.** The icon window is added to every user Space, so each desktop's menu bar contains the moon and it behaves as part of that desktop (tested on two desktops on this Mac). The panel itself joins a temporary sticky space while open, so it stays visible if you switch Space. Desktops created after launch get the icon after the next relaunch.

## Terminal tools

Two tiny helpers are built into the bundle.

Interactive terminal slider:

```sh
Moonshift.app/Contents/MacOS/moonshift-ui
```

Arrow keys or `+` / `-` adjust, Enter applies once and exits, `q` quits with no change.

One-shot setter and getter, no window:

```sh
BIN=Moonshift.app/Contents/MacOS/moonshift-cli
$BIN --get          # prints the strength percent, or "off"
$BIN --get-percent  # prints the strength percent always
$BIN --set 70       # sets strength to 70 percent
$BIN --set 0        # turns Night Shift off
$BIN --off
$BIN --on
```

## Limits

- Moonshift uses private SkyLight calls for windows, the layer surface, the event port, and event masks. A macOS update can break them. If that happens, run `make clean && make appkit` for the AppKit fallback.
- The bundled `moonshift-cli` must stay next to the `Moonshift` binary. If it is missing, the slider moves but Night Shift does not change.
- The moon icon is not a system status item. Control Center cannot reorder it, a new menu bar item can overlap it, and it has a fixed position. The slot sits immediately left of the status cluster at normal spacing (about x=940 on a 1440-wide screen). It does not reserve the live-activity area (about x=950–995 here), so a live-activity pill can overlap the moon when active; other items can still shift into it. The icon stays at that fixed slot: when another menu bar app quits, Moonshift does not shift into the freed space, and the gap changes only when neighboring items appear or disappear. The crescent is solid white in Dark mode and solid black in Light mode and redraws on system appearance changes, but it follows Light/Dark appearance, not the menu bar's adaptive wallpaper tint; on a background whose tint differs from that setting, it can differ from neighboring icons. During an appearance change it flips before the wallpaper and system icons finish their transition. In Mission Control the raw window stays visible at the top while real menu bar icons hide.
- Main display only; a hidden menu bar is not handled.
- Without Accessibility permission, keyboard keys (Esc, Return, arrows) are not captured. Clicking outside still closes the panel.
- One instance runs at a time. There is no Dock icon.
- The background event mask also wakes the process on left clicks in other apps (measured about 0.02 s CPU per 25 clicks with logging on). This is the cost of receiving clicks with no permissions; avoiding it needs Carbon (+1.7 MB) or Accessibility.

Set `MOONSHIFT_LOG=/tmp/moonshift.log` to log events when starting the binary directly.

## Rejected routes

- **AppKit `NSStatusItem`:** 8–12 MB; the status bar machinery is the main cost.
- **System-hosted `ControlWidget` (macOS 26+):** a hand-built WidgetKit extension can appear as a button in the Control Center gallery (with `_NSExtensionMain` as the entry point), but its extension process sits at about 8–8.6 MB footprint. Pressing a custom button also needs Xcode-generated AppIntents metadata plus matching intent code in the host app; without that, the press fails with `CHSErrorDomain Code=1107` (`Encountered action intent without linkAction`).
- **Full-screen dismiss overlay:** empty windows rendered opaque, non-retained backing was rejected by SkyLight, and a transparent overlay added about 5 MB.
- **Carbon event dispatcher:** worked without permissions, but `RunApplicationEventLoop` alone added about 1.7 MB.
- **In-process CoreBrightness:** retained about 350–400 KB after the first commit and grew to 4.0–4.4 MB; moved to the helper.
- **Background blur and window shadows:** blurred the transparent margins around the capsule and added halo artifacts; disabled.

## Credits

The idea and the `CBBlueLightClient` approach come from [night-shift-slider](https://github.com/fredericocurti/night-shift-slider) by Frederico Vilela Curti (MIT), which credits [@jenghis](https://github.com/jenghis). The `CBBlueLightStatus` layout follows [nightlight](https://github.com/smudge/nightlight) (MIT), a CLI that uses the same one-client, one-commit pattern and exits at once. The SkyLight window, surface, sticky-space, and event-port patterns were informed by [SketchyBar](https://github.com/FelixKratz/SketchyBar) and [JankyBorders](https://github.com/FelixKratz/JankyBorders) by Felix Kratz (GPL-3.0); Moonshift uses its own implementation. `CBBlueLightClient` and SkyLight are private Apple APIs, so a future macOS release can change or remove them.

## License

MIT. See [LICENSE](LICENSE).
