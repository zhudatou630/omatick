BINARY := omatick
INSTALL_BIN := $(HOME)/.local/bin/$(BINARY)
ICON_DIR := $(HOME)/.local/share/icons/hicolor/scalable/apps
APP_DIR := $(HOME)/.local/share/applications
DESKTOP_FILE := $(APP_DIR)/$(BINARY).desktop

.PHONY: build install uninstall clean

build:
	go build -trimpath -ldflags="-s -w" -o $(BINARY) ./cmd/omatick

install: build
	mkdir -p $(HOME)/.local/bin $(ICON_DIR) $(APP_DIR)
	install -m 0755 $(BINARY) $(INSTALL_BIN)
	install -m 0644 assets/omatick.svg $(ICON_DIR)/omatick.svg
	printf '%s\n' \
		'[Desktop Entry]' \
		'Version=1.0' \
		'Type=Application' \
		'Name=Omatick' \
		'GenericName=轻量级本地看盘终端' \
		'Comment=Omarchy 原生风格本地行情看盘桌面应用 (Go + Lightweight Charts)' \
		'Exec=$(INSTALL_BIN)' \
		'TryExec=$(INSTALL_BIN)' \
		'Icon=omatick' \
		'Terminal=false' \
		'Categories=Office;Finance;' \
		'Keywords=stock;market;tdx;ashare;kline;股票;A股;看盘;行情;' \
		'StartupNotify=true' \
		'StartupWMClass=omatick' \
		> $(DESKTOP_FILE)
	@gtk-update-icon-cache $(HOME)/.local/share/icons/hicolor >/dev/null 2>&1 || true
	@update-desktop-database $(APP_DIR) >/dev/null 2>&1 || true

uninstall:
	rm -f $(INSTALL_BIN) $(ICON_DIR)/omatick.svg $(DESKTOP_FILE)
	@gtk-update-icon-cache $(HOME)/.local/share/icons/hicolor >/dev/null 2>&1 || true
	@update-desktop-database $(APP_DIR) >/dev/null 2>&1 || true

clean:
	rm -f $(BINARY)
