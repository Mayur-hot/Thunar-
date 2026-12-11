CXX ?= g++
PKGS := thunarx-3 gtk+-3.0 gio-2.0 gmodule-2.0
CXXFLAGS ?= -O2
override CXXFLAGS += -Wall -Wextra -std=c++17 -pthread $(shell pkg-config --cflags $(PKGS))
override LDFLAGS += -pthread $(shell pkg-config --libs $(PKGS))

TARGET := thunar_cpp
SRC := $(wildcard *.cpp)
OBJ := $(SRC:.cpp=.o)
HEADERS := $(wildcard *.hpp)

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJ)
	$(CXX) $(OBJ) -o $@ $(LDFLAGS)

%.o: %.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJ)
