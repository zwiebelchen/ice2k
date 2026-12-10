.PHONY: all clean install uninstall

PREFIX=/usr/local

all:

clean:

install:
	mkdir -p $(PREFIX)/bin $(PREFIX)/share/ice2k
	cp cmd $(PREFIX)/bin/cmd
	sed -i 's#PUTPREFIXHERE#'"$(PREFIX)"'#' $(PREFIX)/bin/cmd
	chmod 755 $(PREFIX)/bin/cmd
	cp cmdrc $(PREFIX)/share/ice2k/cmdrc
	chmod 644 $(PREFIX)/share/ice2k/cmdrc

uninstall:
	rm -f $(PREFIX)/bin/cmd $(PREFIX)/share/ice2k/cmdrc
