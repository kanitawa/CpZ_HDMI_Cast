CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=c11
SDL2_CFLAGS := $(shell pkg-config --cflags sdl2)
SDL2_LIBS := $(shell pkg-config --libs sdl2)

TARGET := cpz-hdmi-cast
TUI_TARGET := cpz-hdmi-cast-tui
SRC := src/main.c
TUI_SRC := src/tui.c

PREFIX ?= /usr/local
BINDIR := $(PREFIX)/bin
SYSTEMD_USER_DIR ?= $(HOME)/.config/systemd/user
APPLAUNCH_DIR ?= /usr/share/APPLaunch

.PHONY: all clean install-core install-user-service install-applaunch uninstall-core uninstall-user-service uninstall-applaunch

all: $(TARGET) $(TUI_TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(SDL2_CFLAGS) -o $@ $< $(SDL2_LIBS)

$(TUI_TARGET): $(TUI_SRC)
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET) $(TUI_TARGET) *.o

install-core: $(TARGET) $(TUI_TARGET)
	install -d -m 0755 $(DESTDIR)$(BINDIR)
	install -m 0755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)
	install -m 0755 $(TUI_TARGET) $(DESTDIR)$(BINDIR)/$(TUI_TARGET)
	install -m 0755 scripts/cpz-hdmi-cast-launch $(DESTDIR)$(BINDIR)/cpz-hdmi-cast-launch

install-user-service:
	install -d -m 0755 $(SYSTEMD_USER_DIR)
	install -m 0644 systemd/cpz-hdmi-cast.service $(SYSTEMD_USER_DIR)/cpz-hdmi-cast.service

install-applaunch:
	install -d -m 0755 $(DESTDIR)$(BINDIR)
	install -m 0755 scripts/cpz-hdmi-cast-toggle $(DESTDIR)$(BINDIR)/cpz-hdmi-cast-toggle
	install -d -m 0755 $(DESTDIR)$(APPLAUNCH_DIR)/applications
	install -m 0644 desktop/cpz-hdmi-cast.desktop $(DESTDIR)$(APPLAUNCH_DIR)/applications/cpz-hdmi-cast.desktop
	install -d -m 0755 $(DESTDIR)$(APPLAUNCH_DIR)/share/images
	install -m 0644 assets/hdmi_cast_100.png $(DESTDIR)$(APPLAUNCH_DIR)/share/images/hdmi_cast_100.png

uninstall-core:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET) \
	      $(DESTDIR)$(BINDIR)/$(TUI_TARGET) \
	      $(DESTDIR)$(BINDIR)/cpz-hdmi-cast-launch

uninstall-user-service:
	rm -f $(SYSTEMD_USER_DIR)/cpz-hdmi-cast.service

uninstall-applaunch:
	rm -f $(DESTDIR)$(BINDIR)/cpz-hdmi-cast-toggle \
	      $(DESTDIR)$(APPLAUNCH_DIR)/applications/cpz-hdmi-cast.desktop \
	      $(DESTDIR)$(APPLAUNCH_DIR)/share/images/hdmi_cast_100.png
