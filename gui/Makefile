CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O1 -g0 -pthread
PKG_CONFIG ?= pkg-config
QMAKE ?= qmake6
CPPFLAGS += -Iinclude -I../client/include -I../server/third_party/chess -DQT_NO_KEYWORDS

# Qt 6.2 on Ubuntu 22.04 includes headers and qmake6 but no Qt6Widgets.pc.
# Select one Qt installation for both Widgets and Test. Cleaning needs no Qt.
ifneq ($(MAKECMDGOALS),clean)
ifneq ($(shell $(PKG_CONFIG) --exists Qt6Widgets Qt6Test 2>/dev/null && echo yes),)
QT_SOURCE := pkg-config
QT_VERSION := $(shell $(PKG_CONFIG) --modversion Qt6Widgets)
QT_CFLAGS := $(shell $(PKG_CONFIG) --cflags Qt6Widgets)
QT_LIBS := $(shell $(PKG_CONFIG) --libs Qt6Widgets)
TEST_CFLAGS := $(shell $(PKG_CONFIG) --cflags Qt6Test)
TEST_LIBS := $(shell $(PKG_CONFIG) --libs Qt6Test)
else
QT_SOURCE := $(QMAKE)
QT_VERSION := $(shell "$(QMAKE)" -query QT_VERSION 2>/dev/null)
ifeq ($(filter 6.%,$(QT_VERSION)),)
$(error Qt 6 development files not found. On Ubuntu run sudo apt install qt6-base-dev qmake6 pkg-config, or set QMAKE=/path/to/qt6/bin/qmake)
endif
QT_HEADERS := $(shell "$(QMAKE)" -query QT_INSTALL_HEADERS)
QT_LIBDIR := $(shell "$(QMAKE)" -query QT_INSTALL_LIBS)
ifeq ($(shell test -f "$(QT_HEADERS)/QtWidgets/QWidget" && test -f "$(QT_HEADERS)/QtTest/QTest" && echo yes),)
$(error Missing Qt headers under $(QT_HEADERS). On Ubuntu install qt6-base-dev and check QMAKE)
endif
QT_CFLAGS := -I"$(QT_HEADERS)" -I"$(QT_HEADERS)/QtCore" -I"$(QT_HEADERS)/QtGui" -I"$(QT_HEADERS)/QtWidgets" \
             -DQT_WIDGETS_LIB -DQT_GUI_LIB -DQT_CORE_LIB
QT_LIBS := -L"$(QT_LIBDIR)" -lQt6Widgets -lQt6Gui -lQt6Core
TEST_CFLAGS := -I"$(QT_HEADERS)/QtTest" -DQT_TESTLIB_LIB
TEST_LIBS := -L"$(QT_LIBDIR)" -lQt6Test
endif
endif

COMMON := build/arena_client.o build/chess_util.o build/client_state.o build/net_client.o build/board.o build/window.o
.PHONY: all test qt-info clean
all: build/arena
qt-info:
	@echo "Qt $(QT_VERSION) via $(QT_SOURCE)"
build/arena: build/main.o $(COMMON)
	$(CXX) $(LDFLAGS) $^ -o $@ $(QT_LIBS) $(LDLIBS) -pthread
build/%.o: src/%.cpp Makefile
	@mkdir -p build
	$(CXX) $(CPPFLAGS) $(QT_CFLAGS) $(CXXFLAGS) -fPIC -MMD -MP -c $< -o $@
build/%.o: ../client/src/%.cpp Makefile
	@mkdir -p build
	$(CXX) $(CPPFLAGS) $(QT_CFLAGS) $(CXXFLAGS) -fPIC -MMD -MP -c $< -o $@
build/test_gui: tests/test_gui.cpp $(COMMON)
	$(CXX) $(CPPFLAGS) $(QT_CFLAGS) $(TEST_CFLAGS) $(CXXFLAGS) -fPIC $(LDFLAGS) $^ -o $@ $(TEST_LIBS) $(QT_LIBS) $(LDLIBS) -pthread
test: build/test_gui
	QT_QPA_PLATFORM=offscreen ./build/test_gui
-include $(wildcard build/*.d)
clean:
	rm -rf build
