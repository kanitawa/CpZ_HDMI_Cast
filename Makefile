CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=c11
SDL2_CFLAGS := $(shell pkg-config --cflags sdl2)
SDL2_LIBS := $(shell pkg-config --libs sdl2)

TARGET := cpz-hdmi-cast
TUI_TARGET := cpz-hdmi-cast-tui
SRC := src/main.c
TUI_SRC := src/tui.c

VERSION ?= 0.1.0
PREFIX ?= /usr
BINDIR := $(PREFIX)/bin
SYSTEMD_USER_UNIT_DIR ?= $(PREFIX)/lib/systemd/user
APPLAUNCH_DIR ?= /usr/share/APPLaunch
DOC_DIR ?= $(PREFIX)/share/doc/cpz-hdmi-cast

.PHONY: all clean install uninstall deb

all: $(TARGET) $(TUI_TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(SDL2_CFLAGS) -o $@ $< $(SDL2_LIBS)

$(TUI_TARGET): $(TUI_SRC)
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET) $(TUI_TARGET) *.o

install: $(TARGET) $(TUI_TARGET)
	install -d -m 0755 $(DESTDIR)$(BINDIR)
	install -m 0755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)
	install -m 0755 $(TUI_TARGET) $(DESTDIR)$(BINDIR)/$(TUI_TARGET)
	install -m 0755 scripts/cpz-hdmi-cast-launch $(DESTDIR)$(BINDIR)/cpz-hdmi-cast-launch
	install -m 0755 scripts/cpz-hdmi-cast-toggle $(DESTDIR)$(BINDIR)/cpz-hdmi-cast-toggle
	install -d -m 0755 $(DESTDIR)$(SYSTEMD_USER_UNIT_DIR)
	sed 's|^ExecStart=.*|ExecStart=$(BINDIR)/cpz-hdmi-cast-launch|' systemd/cpz-hdmi-cast.service \
		> $(DESTDIR)$(SYSTEMD_USER_UNIT_DIR)/cpz-hdmi-cast.service
	chmod 0644 $(DESTDIR)$(SYSTEMD_USER_UNIT_DIR)/cpz-hdmi-cast.service
	install -d -m 0755 $(DESTDIR)$(APPLAUNCH_DIR)/applications
	sed 's|^Exec=.*|Exec=$(BINDIR)/cpz-hdmi-cast-tui|' desktop/cpz-hdmi-cast.desktop \
		> $(DESTDIR)$(APPLAUNCH_DIR)/applications/cpz-hdmi-cast.desktop
	chmod 0644 $(DESTDIR)$(APPLAUNCH_DIR)/applications/cpz-hdmi-cast.desktop
	install -d -m 0755 $(DESTDIR)$(APPLAUNCH_DIR)/share/images
	install -m 0644 assets/hdmi_cast_100.png $(DESTDIR)$(APPLAUNCH_DIR)/share/images/hdmi_cast_100.png
	install -d -m 0755 $(DESTDIR)$(DOC_DIR)
	install -m 0644 LICENSE $(DESTDIR)$(DOC_DIR)/copyright

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET) \
	      $(DESTDIR)$(BINDIR)/$(TUI_TARGET) \
	      $(DESTDIR)$(BINDIR)/cpz-hdmi-cast-launch \
	      $(DESTDIR)$(BINDIR)/cpz-hdmi-cast-toggle \
	      $(DESTDIR)$(SYSTEMD_USER_UNIT_DIR)/cpz-hdmi-cast.service \
	      $(DESTDIR)$(APPLAUNCH_DIR)/applications/cpz-hdmi-cast.desktop \
	      $(DESTDIR)$(APPLAUNCH_DIR)/share/images/hdmi_cast_100.png \
	      $(DESTDIR)$(DOC_DIR)/copyright
	rmdir --ignore-fail-on-non-empty $(DESTDIR)$(DOC_DIR) 2>/dev/null || true

deb:
	VERSION=$(VERSION) sh packaging/build-deb.sh
