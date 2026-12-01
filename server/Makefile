CXX := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -g
CPPFLAGS := -Iinclude -Ithird_party/chess

TARGET := server

SRC_DIR := src
INC_DIR := include

SRCS := $(wildcard $(SRC_DIR)/*.cpp)
HEADERS := $(wildcard $(INC_DIR)/*.hpp) \
           third_party/chess/chess.hpp

.PHONY: all build clean

all: build
	./$(TARGET)

build: $(TARGET)

$(TARGET): $(SRCS) $(HEADERS)
	$(RM) $(TARGET) $(TARGET).exe
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(SRCS) -o $(TARGET)

clean:
	$(RM) $(TARGET) $(TARGET).exe