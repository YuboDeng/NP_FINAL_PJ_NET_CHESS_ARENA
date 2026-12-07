CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -Iinclude -isystem ../server/third_party/chess
CORE := src/transport.cpp src/model.cpp src/chess_view.cpp src/controller.cpp
HEADERS := $(wildcard include/*.hpp)
.PHONY: all test clean
all: build/client_cli
build/client_cli: $(CORE) src/cli.cpp $(HEADERS)
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(CORE) src/cli.cpp -o $@
build/test_model: src/model.cpp src/chess_view.cpp tests/test_model.cpp $(HEADERS)
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) src/model.cpp src/chess_view.cpp tests/test_model.cpp -o $@
test: all build/test_model
	./build/test_model
	python3 tests/test_mock.py
clean:
	rm -rf build
