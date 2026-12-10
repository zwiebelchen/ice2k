.PHONY: clean uninstall install

C++ = g++

CPPFLAGS = -Wall -c -O2 --std=c++17
LDFLAGS = `fox-config --libs` -lX11 -lXext

PREFIX=/usr/local

SOURCES = i2kdesk.cpp
OBJECTS = i2kdesk.o
EXECUTABLE = i2kdesk

CPPFLAGS += `fox-config --cflags`

all: $(EXECUTABLE)

$(EXECUTABLE): $(OBJECTS)
	$(C++) $(OBJECTS) -o $@ $(LDFLAGS)

clean:
	rm -f $(OBJECTS) $(EXECUTABLE)

install: $(EXECUTABLE)
	mkdir -p $(PREFIX)/bin
	cp $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE)
