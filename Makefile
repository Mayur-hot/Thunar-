CXX = g++
CXXFLAGS = -std=c++17 -O2 -Wall -pthread $(shell pkg-config --cflags thunarx-3)
LDFLAGS = $(shell pkg-config --libs thunarx-3 gmodule-2.0) -ldl

TARGET = thunar_cpp
SRC = main.cpp

all: $(TARGET)

$(TARGET): $(SRC) metadata.hpp xfce_integration.hpp thunarx_host.hpp uca_and_plugins_ui.hpp bulk_rename.hpp file_transfer.hpp bookmarks_and_openwith.hpp recursive_search.hpp
	$(CXX) $(CXXFLAGS) $(SRC) -o $(TARGET) $(LDFLAGS)

clean:
	rm -f $(TARGET)
