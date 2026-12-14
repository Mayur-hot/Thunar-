CXX ?= g++
STRIP ?= strip
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
APPDIR ?= $(PREFIX)/share/applications

PKGS := thunarx-3 gtk+-3.0 gio-2.0 gmodule-2.0
PKG_CFLAGS := $(shell pkg-config --cflags $(PKGS))
PKG_LIBS := $(shell pkg-config --libs $(PKGS))
THUNARX_EXTDIR := $(shell pkg-config --variable=extensionsdir thunarx-3 2>/dev/null)

TARGET := thunar_cpp_1.06
DEBUG_TARGET := thunar_cpp_debug
SRC := $(wildcard *.cpp)
OBJ := $(SRC:.cpp=.o)
DEP := $(OBJ:.o=.d)

BASE_CXXFLAGS := -Wall -Wextra -std=c++17 -pthread -MMD -MP \
	$(if $(THUNARX_EXTDIR),-DTHUNARX_EXTENSIONS_DIR=\"$(THUNARX_EXTDIR)\",) \
	$(PKG_CFLAGS)

CXXFLAGS ?= -O2
override CXXFLAGS += $(BASE_CXXFLAGS) -flto=auto -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables
override LDFLAGS += -flto=auto -pthread -Wl,--gc-sections $(PKG_LIBS)

.PHONY: all debug install uninstall clean

all: $(TARGET)

$(TARGET): $(OBJ)
	$(CXX) $(OBJ) -o $@ $(LDFLAGS)
	$(STRIP) --strip-unneeded $@

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

debug:
	$(CXX) -O1 -g -fno-omit-frame-pointer $(filter-out -MMD -MP,$(BASE_CXXFLAGS)) \
		-fsanitize=address,undefined -fno-sanitize-recover=all \
		$(SRC) -fsanitize=address,undefined -pthread $(PKG_LIBS) -o $(DEBUG_TARGET)

install: $(TARGET)
	install -Dm755 $(TARGET) $(DESTDIR)$(BINDIR)/thunar-cpp
	ln -sf thunar-cpp $(DESTDIR)$(BINDIR)/$(TARGET)
	install -d $(DESTDIR)$(APPDIR)
	printf '[Desktop Entry]\nVersion=1.0\nType=Application\nName=Thunar++\nGenericName=File Manager\nComment=Fast C++17 / GTK3 File Manager for XFCE4\nExec=%s/thunar-cpp %%U\nIcon=system-file-manager\nTerminal=false\nStartupNotify=true\nCategories=XFCE;GTK;System;Core;FileTools;FileManager;\nMimeType=inode/directory;\n' "$(BINDIR)" > $(DESTDIR)$(APPDIR)/thunar-cpp.desktop

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/thunar-cpp $(DESTDIR)$(BINDIR)/$(TARGET) $(DESTDIR)$(APPDIR)/thunar-cpp.desktop

clean:
	rm -f $(TARGET) $(DEBUG_TARGET) $(OBJ) $(DEP)

-include $(DEP)
