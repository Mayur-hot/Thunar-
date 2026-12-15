ifeq ($(origin CXX),default)
CXX := $(if $(shell command -v ccache 2>/dev/null),ccache g++,g++)
endif
STRIP ?= strip
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
APPDIR ?= $(PREFIX)/share/applications

ifeq ($(filter -j%,$(MAKEFLAGS)),)
MAKEFLAGS += -j$(shell nproc 2>/dev/null || echo 4)
endif

FAST_LD := $(if $(shell command -v mold 2>/dev/null),-fuse-ld=mold,$(if $(shell command -v lld 2>/dev/null),-fuse-ld=lld,))

PKGS := thunarx-3 gtk+-3.0 gio-2.0 gmodule-2.0
PKG_CFLAGS := $(shell pkg-config --cflags $(PKGS))
PKG_LIBS := $(shell pkg-config --libs $(PKGS))
THUNARX_EXTDIR := $(shell pkg-config --variable=extensionsdir thunarx-3 2>/dev/null)

TARGET := thunar_cpp_1.0.10
DEBUG_TARGET := thunar_cpp_debug
SRC := $(wildcard *.cpp)
OBJ := $(SRC:.cpp=.o)

BASE_CXXFLAGS := -Wall -Wextra -std=c++17 -pipe -pthread \
	$(if $(THUNARX_EXTDIR),-DTHUNARX_EXTENSIONS_DIR=\"$(THUNARX_EXTDIR)\",) \
	$(PKG_CFLAGS)

CXXFLAGS ?= -O2
override CXXFLAGS += $(BASE_CXXFLAGS) -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables
override LDFLAGS += $(FAST_LD) -pthread -Wl,--gc-sections,--as-needed,-O1 $(PKG_LIBS)

.PHONY: all release debug install uninstall clean

all: $(TARGET)

release:
	$(MAKE) clean
	$(MAKE) CXXFLAGS="-Os -flto=auto" LDFLAGS="-flto=auto" $(TARGET)

$(TARGET): $(OBJ)
	$(CXX) $(OBJ) -o $@ $(LDFLAGS)
	$(STRIP) --strip-unneeded $@

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

debug:
	$(CXX) -O1 -g -pipe -fno-omit-frame-pointer $(BASE_CXXFLAGS) \
		-fsanitize=address,undefined -fno-sanitize-recover=all \
		$(SRC) -fsanitize=address,undefined $(FAST_LD) -pthread $(PKG_LIBS) -o $(DEBUG_TARGET)

install: $(TARGET)
	install -Dm755 $(TARGET) $(DESTDIR)$(BINDIR)/thunar-cpp
	ln -sf thunar-cpp $(DESTDIR)$(BINDIR)/$(TARGET)
	install -d $(DESTDIR)$(APPDIR)
	printf '[Desktop Entry]\nVersion=1.0\nType=Application\nName=Thunar++\nGenericName=File Manager\nComment=Fast C++17 / GTK3 File Manager for XFCE4\nExec=%s/thunar-cpp %%U\nIcon=system-file-manager\nTerminal=false\nStartupNotify=true\nCategories=XFCE;GTK;System;Core;FileTools;FileManager;\nMimeType=inode/directory;\n' "$(BINDIR)" > $(DESTDIR)$(APPDIR)/thunar-cpp.desktop

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/thunar-cpp $(DESTDIR)$(BINDIR)/$(TARGET) $(DESTDIR)$(APPDIR)/thunar-cpp.desktop

clean:
	rm -f $(TARGET) $(DEBUG_TARGET) $(OBJ)
