CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O1 -g0 -pthread
CPPFLAGS += -Iinclude -Ithird_party/chess -I../database/include
LDLIBS += -lsqlite3 -lcrypto -pthread
TARGET := server
OBJECTS := $(patsubst src/%.cpp,build/%.o,$(wildcard src/*.cpp)) build/database.o

.PHONY: all build clean
all: build
	./$(TARGET)
build: $(TARGET)
$(TARGET): $(OBJECTS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)
build/%.o: src/%.cpp
	@mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@
build/database.o: ../database/src/database.cpp
	@mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@
-include $(OBJECTS:.o=.d)
clean:
	rm -rf build $(TARGET) $(TARGET).exe
