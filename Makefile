CXX ?= g++
STRIP ?= strip
PKGS := thunarx-3 gtk+-3.0 gio-2.0 gmodule-2.0
THUNARX_EXTDIR := $(shell pkg-config --variable=extensionsdir thunarx-3 2>/dev/null)
CXXFLAGS ?= -O2
override CXXFLAGS += -Wall -Wextra -std=c++17 -flto -pthread -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables $(if $(THUNARX_EXTDIR),-DTHUNARX_EXTENSIONS_DIR=\"$(THUNARX_EXTDIR)\",) $(shell pkg-config --cflags $(PKGS))
override LDFLAGS += -flto -pthread -Wl,--gc-sections $(shell pkg-config --libs $(PKGS))

TARGET := thunar_cpp_1.05
SRC := $(wildcard *.cpp)
OBJ := $(SRC:.cpp=.o)
HEADERS := $(wildcard *.hpp)

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJ)
	$(CXX) $(OBJ) -o $@ $(LDFLAGS)
	$(STRIP) --strip-unneeded $@

%.o: %.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJ)
