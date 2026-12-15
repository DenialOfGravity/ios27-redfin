CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
LDFLAGS ?=
LDLIBS  ?= -lcrypto

OUT_DIR ?= $(HOME)/redfin27-build/tools
TARGET  := $(OUT_DIR)/pacstrip

.PHONY: all clean test

all: $(TARGET)

$(TARGET): pacstrip.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS) $(LDLIBS)

test: $(TARGET)
	PACSTRIP=$(TARGET) python3 test_pacstrip.py

clean:
	rm -f $(TARGET)
