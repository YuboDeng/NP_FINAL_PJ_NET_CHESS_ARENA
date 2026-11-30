CXX := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -g

TARGET := server

SRCS := main.cpp application.cpp tcp_serv.cpp \
        session.cpp protocol.cpp room.cpp

HEADERS := application.hpp tcp_serv.hpp \
           session.hpp protocol.hpp room.hpp

.PHONY: all build clean

all: build
	./$(TARGET)

build: $(TARGET)

$(TARGET): $(SRCS) $(HEADERS)
	$(RM) $(TARGET) $(TARGET).exe
	$(CXX) $(CXXFLAGS) $(SRCS) -o $(TARGET)

clean:
	$(RM) $(TARGET) $(TARGET).exe