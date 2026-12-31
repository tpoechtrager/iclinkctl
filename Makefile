CXX ?= g++
PKG_CONFIG ?= pkg-config
CROSS_COMPILE ?=
CPPFLAGS ?=
CXXFLAGS ?= -O2 -std=c++11 -Wall -Wextra -Wpedantic -Werror
LDFLAGS ?=

SRC_DIR = src
TEST_DIR = tests
BUILD_DIR = build
BIN_DIR = bin

COMMON_SOURCES = $(SRC_DIR)/protocol.cpp
CLIENT_SOURCES = $(SRC_DIR)/main.cpp $(SRC_DIR)/iclinkctl.cpp
TEST_SOURCE = $(TEST_DIR)/protocol_test.cpp

.PHONY: all test windows windows-gui windows-test clean

all: $(BIN_DIR)/iclinkctl

$(BUILD_DIR)/linux/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) \
		$(patsubst -I%,-isystem%,$(shell $(PKG_CONFIG) --cflags libusb-1.0)) \
		-c $< -o $@

$(BIN_DIR)/iclinkctl: $(addprefix $(BUILD_DIR)/linux/,$(COMMON_SOURCES:.cpp=.o)) \
		$(addprefix $(BUILD_DIR)/linux/,$(CLIENT_SOURCES:.cpp=.o))
	@mkdir -p $(@D)
	$(CXX) $(LDFLAGS) $^ $(shell $(PKG_CONFIG) --libs libusb-1.0) -o $@

$(BUILD_DIR)/linux/protocol_test: $(TEST_SOURCE) \
		$(BUILD_DIR)/linux/$(SRC_DIR)/protocol.o
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -I$(SRC_DIR) $(TEST_SOURCE) \
		$(BUILD_DIR)/linux/$(SRC_DIR)/protocol.o -o $@

test: $(BUILD_DIR)/linux/protocol_test
	$<

ifneq ($(LIBUSB_ROOT),)
LIBUSB_CPPFLAGS = -isystem $(LIBUSB_ROOT)/include
endif

# Also used by windows-test, which needs no libusb.
$(BUILD_DIR)/windows/%.o: %.cpp
	@mkdir -p $(@D)
	$(CROSS_COMPILE)g++ $(CPPFLAGS) $(CXXFLAGS) \
		$(LIBUSB_CPPFLAGS) -c $< -o $@

ifndef LIBUSB_ROOT
$(BIN_DIR)/iclinkctl.exe:
	$(error LIBUSB_ROOT is not set)
else
$(BIN_DIR)/iclinkctl.exe: \
		$(addprefix $(BUILD_DIR)/windows/,$(COMMON_SOURCES:.cpp=.o)) \
		$(addprefix $(BUILD_DIR)/windows/,$(CLIENT_SOURCES:.cpp=.o))
	@mkdir -p $(@D)
	$(CROSS_COMPILE)g++ $(LDFLAGS) -static -static-libgcc -static-libstdc++ $^ \
		$(LIBUSB_ROOT)/lib/libusb-1.0.a -lsetupapi -lcfgmgr32 \
		-lole32 -ladvapi32 -lws2_32 -lwinusb -luuid -o $@
endif

windows: CROSS_COMPILE = x86_64-w64-mingw32-
windows: $(BIN_DIR)/iclinkctl.exe

GUI_SOURCES = $(SRC_DIR)/gui_main.cpp $(SRC_DIR)/iclinkctl.cpp
RESOURCE = assets/iclinkctl.rc

$(BUILD_DIR)/windows/src/gui_main.o: $(SRC_DIR)/gui_main.cpp \
		$(SRC_DIR)/emergency.h $(SRC_DIR)/schedule.h \
		$(SRC_DIR)/iclinkctl.h $(SRC_DIR)/protocol.h
	@mkdir -p $(@D)
	$(CROSS_COMPILE)g++ $(CPPFLAGS) $(CXXFLAGS) -DUNICODE -D_UNICODE \
		-isystem $(LIBUSB_ROOT)/include -c $< -o $@

$(BIN_DIR)/iclinkctl-gui.exe: \
		$(addprefix $(BUILD_DIR)/windows/,$(COMMON_SOURCES:.cpp=.o)) \
		$(addprefix $(BUILD_DIR)/windows/,$(GUI_SOURCES:.cpp=.o)) \
		$(BUILD_DIR)/windows/iclinkctl.res
	@mkdir -p $(@D)
	$(CROSS_COMPILE)g++ $(LDFLAGS) -mwindows -static \
		-static-libgcc -static-libstdc++ $^ \
		$(LIBUSB_ROOT)/lib/libusb-1.0.a -lsetupapi -lcfgmgr32 \
		-lole32 -ladvapi32 -lws2_32 -lwinusb -luuid \
		-luser32 -lgdi32 -lgdiplus -ldwmapi -lshell32 -ladvapi32 \
		-lpowrprof -o $@

$(BUILD_DIR)/windows/iclinkctl.res: $(RESOURCE) assets/iclinkctl.ico
	@mkdir -p $(@D)
	$(CROSS_COMPILE)windres $< -O coff -o $@

windows-gui: CROSS_COMPILE = x86_64-w64-mingw32-
windows-gui: $(BIN_DIR)/iclinkctl-gui.exe

windows-test: CROSS_COMPILE = x86_64-w64-mingw32-
windows-test: $(BUILD_DIR)/windows/$(SRC_DIR)/protocol.o
	$(CROSS_COMPILE)g++ $(CPPFLAGS) $(CXXFLAGS) -I$(SRC_DIR) \
		$(TEST_SOURCE) $< -o $(BUILD_DIR)/windows/protocol_test.exe

clean:
	rm -rf $(BUILD_DIR)
