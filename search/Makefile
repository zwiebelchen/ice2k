.PHONY: clean uninstall install

C++ = g++

CPPFLAGS = -Wall -c -O2 --std=c++17
LDFLAGS = `fox-config --libs` -lctl32 -li2kbrand -lX11

PREFIX=/usr/local

SOURCES = search.cpp people.cpp
OBJECTS = search.o people.o
ICONS = res/*.png
EXECUTABLE = i2ksearch

CPPFLAGS += `fox-config --cflags`

all: $(EXECUTABLE)

search.o: res/foxres.h common.h
people.o: common.h

# Symbole als Ressourcen einbinden
res/foxres.h: $(ICONS)
	reswrap -d -p resico_ -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(C++) $(OBJECTS) -o $@ $(LDFLAGS)

clean:
	rm -f res/foxres.h $(OBJECTS) $(EXECUTABLE)

install: $(EXECUTABLE)
	install -D -m 755 $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE)
