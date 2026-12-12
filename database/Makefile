CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Wpedantic -O2
CPPFLAGS += -Iinclude
LDLIBS += -lsqlite3 -lcrypto

.PHONY: all test clean
all: build/test_database
build/test_database: src/database.cpp include/database.hpp tests/test_database.cpp
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) src/database.cpp tests/test_database.cpp -o $@ $(LDLIBS)
test: all
	./build/test_database
clean:
	rm -rf build
