CXX ?= g++
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
PKGS := thunarx-3 gtk+-3.0 gio-2.0 gmodule-2.0
THUNARX_EXTDIR := $(shell pkg-config --variable=extensionsdir thunarx-3 2>/dev/null)
CXXFLAGS ?= -O2
override CXXFLAGS += -Wall -Wextra -std=c++17 -pthread -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables $(if $(THUNARX_EXTDIR),-DTHUNARX_EXTENSIONS_DIR=\"$(THUNARX_EXTDIR)\",) $(shell pkg-config --cflags $(PKGS))
override LDFLAGS += -pthread -Wl,--gc-sections $(shell pkg-config --libs $(PKGS))

TARGET := thunar_cpp
SRC := $(filter-out tests_unit.cpp,$(wildcard *.cpp))
OBJ := $(SRC:.cpp=.o)
HEADERS := $(wildcard *.hpp)

.PHONY: all clean install uninstall smoke test

all: $(TARGET)

$(TARGET): $(OBJ)
	$(CXX) $(OBJ) -o $@ $(LDFLAGS)
	$(STRIP) --strip-unneeded $@

%.o: %.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -c $< -o $@

install: $(TARGET)
	install -Dm755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)

smoke: $(TARGET)
	./$(TARGET) --version | grep -q '^Thunar++ '
	./$(TARGET) --help | grep -q -- '--new-window'
	./$(TARGET) --definitely-unknown-flag 2>/dev/null; test $$? -eq 2
	@if command -v xvfb-run >/dev/null 2>&1; then \
		timeout 2s xvfb-run -a ./$(TARGET) -n /tmp; \
		rc=$$?; test $$rc -eq 0 -o $$rc -eq 124; \
	else \
		echo "[SKIP] xvfb-run not installed"; \
	fi

test: tests_unit.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) tests_unit.cpp -o tests_unit $(LDFLAGS)
	./tests_unit
clean:
	rm -f $(TARGET) $(OBJ) tests_unit
