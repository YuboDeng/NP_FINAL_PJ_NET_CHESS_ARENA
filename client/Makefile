CXX      ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -g -O1
CPPFLAGS += -Iinclude -I../server/third_party/chess

LIB_SRC  := src/net_client.cpp src/client_state.cpp src/chess_util.cpp src/engine.cpp src/app.cpp
LIB_OBJ  := $(LIB_SRC:src/%.cpp=obj/%.o)
TESTS    := obj/test_state obj/test_engine obj/test_net
SFML_LIBS := -lsfml-graphics -lsfml-window -lsfml-system
# SFML from apt (libsfml-dev), or a copy extracted without sudo into ~/.local/sfml/root
SFML_ROOT ?= $(if $(wildcard /usr/include/SFML),,$(wildcard $(HOME)/.local/sfml/root/usr))
ifneq ($(SFML_ROOT),)
GUI_CPPFLAGS := -isystem $(SFML_ROOT)/include
SFML_LIBS := -L$(SFML_ROOT)/lib/x86_64-linux-gnu -Wl,-rpath,$(SFML_ROOT)/lib/x86_64-linux-gnu $(SFML_LIBS)
endif

.PHONY: all build gui test clean

all: build
build: client
gui: client_gui

client: obj/main.o $(LIB_OBJ)
	$(CXX) $(CXXFLAGS) $^ -o $@

# Graphical client (needs: sudo apt install libsfml-dev)
client_gui: obj/gui.o $(LIB_OBJ)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(SFML_LIBS)

obj/gui.o: src/gui.cpp $(wildcard include/*.hpp) | obj
	$(CXX) $(CPPFLAGS) $(GUI_CPPFLAGS) $(CXXFLAGS) -c $< -o $@

obj/%.o: src/%.cpp $(wildcard include/*.hpp) | obj
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

obj/test_%: tests/test_%.cpp $(LIB_OBJ) | obj
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LIB_OBJ) -o $@

obj:
	mkdir -p obj

# Offline tests: no server needed (test_engine needs stockfish installed).
test: $(TESTS)
	./obj/test_state
	./obj/test_net
	./obj/test_engine

clean:
	rm -rf obj client client_gui
