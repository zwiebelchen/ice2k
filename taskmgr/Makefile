.PHONY: clean uninstall install

CXX = g++

CXXFLAGS = -Wall -O2 -c --std=c++11
LDFLAGS = `fox-config --libs` -lctl32 -li2ktray -lX11 -lXRes

PREFIX=/usr/local

SOURCES = taskmgr.cpp
OBJECTS = taskmgr.o
ICONS = res/*.png
EXECUTABLE = taskmgr

CXXFLAGS += `fox-config --cflags`

all: $(EXECUTABLE)

$(OBJECTS): res/foxres.h taskmgr.cpp

# Symbole als C-Felder einbinden
res/foxres.h: $(ICONS)
	reswrap -d -p resico_ -o res/foxres.h $(ICONS)

taskmgr.o: taskmgr.cpp
	$(CXX) $(CXXFLAGS) taskmgr.cpp -o taskmgr.o

$(EXECUTABLE): $(OBJECTS)
	$(CXX) $(OBJECTS) -o $@ $(LDFLAGS)

clean:
	rm -f $(OBJECTS) $(EXECUTABLE) res/foxres.h

install: $(EXECUTABLE)
	cp $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE)
