# make         baut fuer den Rechner, auf dem es laeuft (auch direkt auf ARM64 und macOS)
# make test    testet mit nachgebauten CLIs (braucht python3)
# make mac     baut aiquota-mac fuer Apple Silicon ab macOS 12 (nur auf dem Mac)
# make mac-app baut build/AIQuota.app fuer Apple Silicon ab macOS 12
# make test-app testet die macOS-App mit nachgebauten CLIs
# make arm64   baut aiquota-arm64 per Cross-Compiler (Paket gcc-aarch64-linux-gnu)
CFLAGS ?= -O2 -Wall -Wextra
CROSS  ?= aarch64-linux-gnu-

aiquota: aiquota.c
	$(CC) -std=gnu11 $(CFLAGS) -o $@ $< $(LDFLAGS)

mac: aiquota-mac
aiquota-mac: aiquota.c
	$(CC) -std=gnu11 $(CFLAGS) -arch arm64 -mmacosx-version-min=12.0 -o $@ $< $(LDFLAGS)

MAC_BUILD := build
MAC_APP := $(MAC_BUILD)/AIQuota.app
MAC_CONTENTS := $(MAC_APP)/Contents

mac-app: $(MAC_CONTENTS)/_CodeSignature/CodeResources

$(MAC_CONTENTS)/_CodeSignature/CodeResources: aiquota.c aiquota.conf macos/main.swift macos/Dashboard.swift macos/Quota.swift macos/Icon.swift macos/Info.plist Makefile
	mkdir -p "$(MAC_BUILD)" "$(MAC_CONTENTS)/MacOS" "$(MAC_CONTENTS)/Resources"
	xcrun clang -std=gnu11 $(CFLAGS) -arch arm64 -mmacosx-version-min=12.0 -o "$(MAC_CONTENTS)/MacOS/aiquota-engine" aiquota.c $(LDFLAGS)
	xcrun swiftc -O -target arm64-apple-macosx12.0 -o "$(MAC_CONTENTS)/MacOS/AIQuota" macos/main.swift macos/Dashboard.swift macos/Quota.swift
	xcrun swift macos/Icon.swift "$(MAC_BUILD)/AIQuota.iconset"
	/usr/bin/iconutil --convert icns --output "$(MAC_CONTENTS)/Resources/AIQuota.icns" "$(MAC_BUILD)/AIQuota.iconset"
	cp macos/Info.plist "$(MAC_CONTENTS)/Info.plist"
	cp aiquota.conf "$(MAC_CONTENTS)/Resources/aiquota.conf"
	/usr/bin/codesign --force --sign - "$(MAC_CONTENTS)/MacOS/aiquota-engine"
	/usr/bin/codesign --force --sign - "$(MAC_APP)"
	/usr/bin/codesign --verify --deep --strict "$(MAC_APP)"

test-app: mac-app
	python3 tests/app_test.py "$(MAC_APP)"

arm64: aiquota-arm64
aiquota-arm64: aiquota.c
	$(CROSS)gcc -std=gnu11 $(CFLAGS) -static -o $@ $< $(LDFLAGS)

clean:
	rm -f aiquota aiquota-arm64

test: aiquota
	tests/run.sh ./aiquota

.PHONY: mac mac-app test-app arm64 clean test
