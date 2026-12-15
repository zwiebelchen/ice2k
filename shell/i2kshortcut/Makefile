.PHONY: clean uninstall install

C++ = g++

CPPFLAGS = -Wall -c -O2 --std=c++17
LDFLAGS = `fox-config --libs` -lctl32 -lX11

PREFIX=/usr/local

SOURCES = i2kshortcut.cpp
OBJECTS = i2kshortcut.o
EXECUTABLE = i2kshortcut

CPPFLAGS += `fox-config --cflags`

all: $(EXECUTABLE)

$(EXECUTABLE): $(OBJECTS)
	$(C++) $(OBJECTS) -o $@ $(LDFLAGS)

clean:
	rm -f $(OBJECTS) $(EXECUTABLE)

install: $(EXECUTABLE)
	install -D -m 755 $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE)
